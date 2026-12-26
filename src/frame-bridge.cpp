// SPDX-License-Identifier: GPL-2.0-or-later
#include "frame-bridge.hpp"

#include <cstdio>

using Microsoft::WRL::ComPtr;

namespace {

constexpr DWORD kShutdownTimeoutMs = 200;
constexpr auto kStallTimeout = std::chrono::seconds(3); // copies take about a millisecond
constexpr uint64_t kDeviceLost = UINT64_MAX; // value of every fence after a device was removed

#define RETURN_IF_FAILED(expression)                 \
	do {                                         \
		const HRESULT result = (expression); \
		if (FAILED(result))                  \
			return result;               \
	} while (0)

struct Handle {
	HANDLE value = nullptr;
	~Handle()
	{
		if (value)
			CloseHandle(value);
	}
};

std::string describe(const char *what, HRESULT hr)
{
	char text[128];
	std::snprintf(text, sizeof(text), "%s: 0x%08lX", what, static_cast<unsigned long>(hr));
	return text;
}

constexpr uint64_t alignUp(uint64_t value, uint64_t alignment)
{
	return (value + alignment - 1) / alignment * alignment;
}

HRESULT createQueue(ID3D12Device *device, D3D12_COMMAND_LIST_TYPE type, ComPtr<ID3D12CommandQueue> &queue)
{
	D3D12_COMMAND_QUEUE_DESC desc{};
	desc.Type = type;
	desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH; // short copies that a busy game must not hold up
	return device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue));
}

D3D12_RESOURCE_BARRIER transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
	D3D12_RESOURCE_BARRIER barrier{};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Transition.pResource = resource;
	barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	barrier.Transition.StateBefore = before;
	barrier.Transition.StateAfter = after;
	return barrier;
}

void execute(ID3D12CommandQueue *queue, ID3D12GraphicsCommandList *list)
{
	ID3D12CommandList *const lists[] = {list};
	queue->ExecuteCommandLists(1, lists);
}

} // namespace

FrameBridge::Ptr FrameBridge::open(uint32_t sharedHandle, ID3D11Device *target, Error &error)
{
	ComPtr<IDXGIDevice> dxgiDevice;
	ComPtr<IDXGIAdapter> targetAdapter;
	ComPtr<IDXGIFactory4> factory;
	DXGI_ADAPTER_DESC targetDesc{};
	HRESULT hr = target->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
	if (SUCCEEDED(hr))
		hr = dxgiDevice->GetAdapter(&targetAdapter);
	if (SUCCEEDED(hr))
		hr = targetAdapter->GetDesc(&targetDesc);
	if (SUCCEEDED(hr))
		hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
	Ptr bridge(new FrameBridge);
	if (SUCCEEDED(hr))
		hr = D3D12CreateDevice(targetAdapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&bridge->targetDevice));
	if (FAILED(hr)) {
		error.text = describe("Preparing the target GPU failed", hr);
		return nullptr;
	}

	// Only the GPU that created the texture can open it.
	hr = DXGI_ERROR_NOT_FOUND;
	ComPtr<IDXGIAdapter1> adapter;
	for (UINT i = 0; factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
		DXGI_ADAPTER_DESC1 desc{};
		if (FAILED(adapter->GetDesc1(&desc)) || (desc.AdapterLuid.LowPart == targetDesc.AdapterLuid.LowPart &&
							 desc.AdapterLuid.HighPart == targetDesc.AdapterLuid.HighPart))
			continue;
		ComPtr<ID3D12Device> device;
		if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))))
			continue;
		hr = device->OpenSharedHandle(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(sharedHandle)),
					      IID_PPV_ARGS(&bridge->shared));
		if (SUCCEEDED(hr)) {
			bridge->gameDevice = device;
			break;
		}
	}
	if (FAILED(hr)) {
		error.text = describe("No GPU can open the game's texture", hr);
		error.gone = true;
		return nullptr;
	}

	hr = bridge->create(target);
	if (FAILED(hr)) {
		error.text = describe("Setting up the copy between the GPUs failed", hr);
		return nullptr;
	}
	return bridge;
}

HRESULT FrameBridge::create(ID3D11Device *target)
{
	sourceDesc = shared->GetDesc();
	if (sourceDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || sourceDesc.SampleDesc.Count != 1 ||
	    sourceDesc.DepthOrArraySize != 1 || sourceDesc.MipLevels != 1)
		return E_INVALIDARG;
	gameDevice->GetCopyableFootprints(&sourceDesc, 0, 1, 0, &footprint, nullptr, nullptr, &frameBytes);

	RETURN_IF_FAILED(createQueue(gameDevice.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT, takeQueue));
	RETURN_IF_FAILED(createQueue(gameDevice.Get(), D3D12_COMMAND_LIST_TYPE_COPY, sendQueue));
	RETURN_IF_FAILED(createQueue(targetDevice.Get(), D3D12_COMMAND_LIST_TYPE_COPY, receiveQueue));

	RETURN_IF_FAILED(gameDevice->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&takenFence)));
	RETURN_IF_FAILED(gameDevice->CreateFence(0, D3D12_FENCE_FLAG_SHARED | D3D12_FENCE_FLAG_SHARED_CROSS_ADAPTER,
						 IID_PPV_ARGS(&sentFence)));
	Handle fenceHandle;
	RETURN_IF_FAILED(gameDevice->CreateSharedHandle(sentFence.Get(), nullptr, GENERIC_ALL, nullptr,
							&fenceHandle.value));
	RETURN_IF_FAILED(targetDevice->OpenSharedHandle(fenceHandle.value, IID_PPV_ARGS(&sentFenceOnTarget)));
	RETURN_IF_FAILED(targetDevice->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&arrivedFence)));

	ComPtr<ID3D11DeviceContext> immediate;
	ComPtr<ID3D11Device5> device5;
	target->GetImmediateContext(&immediate);
	RETURN_IF_FAILED(immediate.As(&context));
	RETURN_IF_FAILED(target->QueryInterface(IID_PPV_ARGS(&device5)));
	RETURN_IF_FAILED(device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&readFence)));

	const uint64_t slotBytes = alignUp(frameBytes, D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
	ComPtr<ID3D12Heap> sendHeap, receiveHeap;
	RETURN_IF_FAILED(createSharedHeap(slotBytes * kSlots, sendHeap, receiveHeap));
	for (size_t i = 0; i < kSlots; ++i)
		RETURN_IF_FAILED(createSlot(target, sendHeap.Get(), receiveHeap.Get(), slotBytes * i, slots[i]));
	lastProgress = std::chrono::steady_clock::now();
	return S_OK;
}

// Microsoft asks for heaps shared between GPUs to allow all resources, but older
// GPUs (resource heap tier 1) only support heaps for one kind.
HRESULT FrameBridge::createSharedHeap(uint64_t bytes, ComPtr<ID3D12Heap> &sendHeap, ComPtr<ID3D12Heap> &receiveHeap)
{
	HRESULT hr = E_FAIL;
	for (const D3D12_HEAP_FLAGS kind :
	     {D3D12_HEAP_FLAG_ALLOW_ALL_BUFFERS_AND_TEXTURES, D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS}) {
		D3D12_HEAP_DESC desc{};
		desc.SizeInBytes = bytes;
		desc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
		desc.Flags = D3D12_HEAP_FLAG_SHARED | D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER | kind;
		Handle handle;
		hr = gameDevice->CreateHeap(&desc, IID_PPV_ARGS(sendHeap.ReleaseAndGetAddressOf()));
		if (SUCCEEDED(hr))
			hr = gameDevice->CreateSharedHandle(sendHeap.Get(), nullptr, GENERIC_ALL, nullptr,
							    &handle.value);
		if (SUCCEEDED(hr))
			hr = targetDevice->OpenSharedHandle(handle.value,
							    IID_PPV_ARGS(receiveHeap.ReleaseAndGetAddressOf()));
		if (SUCCEEDED(hr))
			break;
	}
	return hr;
}

HRESULT FrameBridge::createSlot(ID3D11Device *target, ID3D12Heap *sendHeap, ID3D12Heap *receiveHeap, uint64_t offset,
				Slot &slot)
{
	D3D12_HEAP_PROPERTIES local{};
	local.Type = D3D12_HEAP_TYPE_DEFAULT;
	D3D12_RESOURCE_DESC snapshotDesc = sourceDesc;
	snapshotDesc.Flags = D3D12_RESOURCE_FLAG_NONE;
	snapshotDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
	snapshotDesc.Alignment = 0;
	RETURN_IF_FAILED(gameDevice->CreateCommittedResource(&local, D3D12_HEAP_FLAG_NONE, &snapshotDesc,
							     D3D12_RESOURCE_STATE_COMMON, nullptr,
							     IID_PPV_ARGS(&slot.snapshot)));

	// A plain buffer: textures in shared memory are optional for drivers.
	D3D12_RESOURCE_DESC bufferDesc{};
	bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	bufferDesc.Width = frameBytes;
	bufferDesc.Height = 1;
	bufferDesc.DepthOrArraySize = 1;
	bufferDesc.MipLevels = 1;
	bufferDesc.SampleDesc.Count = 1;
	bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	bufferDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER;
	RETURN_IF_FAILED(gameDevice->CreatePlacedResource(sendHeap, offset, &bufferDesc, D3D12_RESOURCE_STATE_COMMON,
							  nullptr, IID_PPV_ARGS(&slot.sent)));
	RETURN_IF_FAILED(targetDevice->CreatePlacedResource(receiveHeap, offset, &bufferDesc,
							    D3D12_RESOURCE_STATE_COMMON, nullptr,
							    IID_PPV_ARGS(&slot.received)));

	D3D11_TEXTURE2D_DESC readableDesc{};
	readableDesc.Width = static_cast<UINT>(sourceDesc.Width);
	readableDesc.Height = sourceDesc.Height;
	readableDesc.MipLevels = 1;
	readableDesc.ArraySize = 1;
	readableDesc.Format = sourceDesc.Format;
	readableDesc.SampleDesc.Count = 1;
	readableDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	readableDesc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
	RETURN_IF_FAILED(target->CreateTexture2D(&readableDesc, nullptr, &slot.readable));
	ComPtr<IDXGIResource1> dxgiResource;
	RETURN_IF_FAILED(slot.readable.As(&dxgiResource));
	Handle textureHandle;
	RETURN_IF_FAILED(dxgiResource->CreateSharedHandle(nullptr,
							  DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
							  nullptr, &textureHandle.value));
	RETURN_IF_FAILED(targetDevice->OpenSharedHandle(textureHandle.value, IID_PPV_ARGS(&slot.arrived)));
	return record(slot);
}

// The commands never change, so they are recorded once and submitted again and again.
HRESULT FrameBridge::record(Slot &slot)
{
	const auto begin = [](ID3D12Device *device, D3D12_COMMAND_LIST_TYPE type, Commands &commands) {
		RETURN_IF_FAILED(device->CreateCommandAllocator(type, IID_PPV_ARGS(&commands.allocator)));
		return device->CreateCommandList(0, type, commands.allocator.Get(), nullptr,
						 IID_PPV_ARGS(&commands.list));
	};
	const auto texture = [](ID3D12Resource *resource) {
		D3D12_TEXTURE_COPY_LOCATION location{};
		location.pResource = resource;
		location.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		return location;
	};
	const auto buffer = [this](ID3D12Resource *resource) {
		D3D12_TEXTURE_COPY_LOCATION location{};
		location.pResource = resource;
		location.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		location.PlacedFootprint = footprint;
		return location;
	};

	// Reading the texture straight through the slow connection between the GPUs
	// would often catch the game writing its next frame. The snapshot takes a
	// fraction of a millisecond, on the queue type the game itself uses.
	RETURN_IF_FAILED(begin(gameDevice.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT, slot.take));
	const D3D12_RESOURCE_BARRIER before[] = {
		transition(shared.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE),
		transition(slot.snapshot.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST)};
	const D3D12_RESOURCE_BARRIER after[] = {
		transition(shared.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON),
		transition(slot.snapshot.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON)};
	slot.take.list->ResourceBarrier(2, before);
	slot.take.list->CopyResource(slot.snapshot.Get(), shared.Get());
	slot.take.list->ResourceBarrier(2, after);
	RETURN_IF_FAILED(slot.take.list->Close());

	// Resources in the common state are promoted for copies by themselves.
	RETURN_IF_FAILED(begin(gameDevice.Get(), D3D12_COMMAND_LIST_TYPE_COPY, slot.send));
	const auto snapshot = texture(slot.snapshot.Get());
	const auto sent = buffer(slot.sent.Get());
	slot.send.list->CopyTextureRegion(&sent, 0, 0, 0, &snapshot, nullptr);
	RETURN_IF_FAILED(slot.send.list->Close());

	RETURN_IF_FAILED(begin(targetDevice.Get(), D3D12_COMMAND_LIST_TYPE_COPY, slot.receive));
	const auto received = buffer(slot.received.Get());
	const auto arrived = texture(slot.arrived.Get());
	slot.receive.list->CopyTextureRegion(&arrived, 0, 0, 0, &received, nullptr);
	return slot.receive.list->Close();
}

HRESULT FrameBridge::startCopy(Slot &slot)
{
	const uint64_t frame = lastStarted + 1;
	execute(takeQueue.Get(), slot.take.list.Get());
	RETURN_IF_FAILED(takeQueue->Signal(takenFence.Get(), frame));

	RETURN_IF_FAILED(sendQueue->Wait(takenFence.Get(), frame));
	execute(sendQueue.Get(), slot.send.list.Get());
	RETURN_IF_FAILED(sendQueue->Signal(sentFence.Get(), frame));

	RETURN_IF_FAILED(receiveQueue->Wait(sentFenceOnTarget.Get(), frame));
	execute(receiveQueue.Get(), slot.receive.list.Get());
	RETURN_IF_FAILED(receiveQueue->Signal(arrivedFence.Get(), frame));

	slot.frame = frame;
	lastStarted = frame;
	return S_OK;
}

FrameBridge::Result FrameBridge::update(ID3D11Texture2D *output)
{
	const uint64_t arrived = arrivedFence->GetCompletedValue();
	if (failed || arrived == kDeviceLost || sentFence->GetCompletedValue() == kDeviceLost) {
		failed = true;
		return Result::Failed;
	}

	const auto now = std::chrono::steady_clock::now();
	if (arrived != lastArrived || arrived == lastStarted) {
		lastArrived = arrived;
		lastProgress = now;
	} else if (now - lastProgress > kStallTimeout) {
		failed = true;
		return Result::Failed;
	}

	Result result = Result::NoNewFrame;
	Slot *newest = nullptr;
	for (Slot &slot : slots) {
		if (slot.frame > lastShown && slot.frame <= arrived && (!newest || slot.frame > newest->frame))
			newest = &slot;
	}
	if (newest) {
		context->CopyResource(output, newest->readable.Get());
		newest->readMark = ++lastRead;
		if (FAILED(context->Signal(readFence.Get(), lastRead))) {
			failed = true;
			return Result::Failed;
		}
		lastShown = newest->frame;
		result = Result::NewFrame;
	}

	// All slots busy means a GPU is behind; the next call tries again.
	const uint64_t read = readFence->GetCompletedValue();
	for (Slot &slot : slots) {
		if (slot.frame > arrived || slot.readMark > read || &slot == newest)
			continue;
		if (FAILED(startCopy(slot))) {
			failed = true;
			return Result::Failed;
		}
		break;
	}
	return result;
}

// A lost device counts as finished: its fences jump to the highest value.
bool FrameBridge::finish(DWORD timeoutMs)
{
	if (lastStarted == 0 || arrivedFence->GetCompletedValue() >= lastStarted)
		return true;
	Handle event;
	event.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	return event.value && SUCCEEDED(arrivedFence->SetEventOnCompletion(lastStarted, event.value)) &&
	       WaitForSingleObject(event.value, timeoutMs) == WAIT_OBJECT_0;
}

void FrameBridge::Deleter::operator()(FrameBridge *bridge) const
{
	if (bridge->finish(kShutdownTimeoutMs))
		delete bridge;
}
