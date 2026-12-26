// SPDX-License-Identifier: GPL-2.0-or-later
#include "fast-capture.hpp"

#include "frame-bridge.hpp"
#include "log.hpp"

#include <obs-module.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;

namespace {

// A game that just closed or changed its resolution fails once. OBS tries again
// every few seconds, so more in a row mean it does not work on this PC.
constexpr int kFailuresBeforeFallback = 3;
constexpr auto kReopenDelay = std::chrono::seconds(1);
constexpr auto kReopenDelayAfterFallback = std::chrono::seconds(10);

constexpr const wchar_t *kCaptureModule = L"win-capture.dll";
constexpr const char *kObsModule = "obs.dll";

using OpenShared = gs_texture_t *(*)(uint32_t);
using Destroy = void (*)(gs_texture_t *);

// One function pointer in the import table of the capture plugin.
class ImportPatch {
public:
	bool apply(HMODULE module, const char *function, void *replacement)
	{
		slot = find(module, function);
		if (!slot)
			return false;
		original = *slot;
		return write(replacement);
	}
	void restore()
	{
		if (slot)
			write(original);
		slot = nullptr;
	}

private:
	static void **find(HMODULE module, const char *function)
	{
		auto *const base = reinterpret_cast<BYTE *>(module);
		const auto *const dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
		const auto *const nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
		const IMAGE_DATA_DIRECTORY &directory =
			nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
		if (!directory.VirtualAddress)
			return nullptr;
		for (auto *entry = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + directory.VirtualAddress);
		     entry->Name; ++entry) {
			if (_stricmp(reinterpret_cast<const char *>(base + entry->Name), kObsModule) != 0 ||
			    !entry->OriginalFirstThunk)
				continue;
			auto *name = reinterpret_cast<const IMAGE_THUNK_DATA *>(base + entry->OriginalFirstThunk);
			auto *address = reinterpret_cast<IMAGE_THUNK_DATA *>(base + entry->FirstThunk);
			for (; name->u1.AddressOfData; ++name, ++address) {
				if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal))
					continue;
				const auto *const import =
					reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base + name->u1.AddressOfData);
				if (std::strcmp(import->Name, function) == 0)
					return reinterpret_cast<void **>(&address->u1.Function);
			}
		}
		return nullptr;
	}

	bool write(void *value)
	{
		DWORD protection = 0;
		if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &protection))
			return false;
		InterlockedExchangePointer(slot, value);
		VirtualProtect(slot, sizeof(*slot), protection, &protection);
		return true;
	}

	void **slot = nullptr;
	void *original = nullptr;
};

ImportPatch openPatch;
ImportPatch destroyPatch;
std::function<void()> failureCallback;

struct Capture {
	uint32_t handle = 0;
	FrameBridge::Ptr bridge; // null after a failure, until it could be opened again
	int failures = 0;
	Clock::time_point retry;
};

// Always locked after entering the graphics context.
std::mutex capturesMutex;
std::map<gs_texture_t *, Capture> captures;
std::atomic<bool> enabled = false;
int openFailures = 0; // in a row, graphics context only

// Creating the first Direct3D 12 device of a GPU takes long enough to drop
// frames. Windows reuses a device for as long as somebody holds it.
std::thread warmUp;
std::mutex warmMutex;
std::vector<ComPtr<ID3D12Device>> warmDevices;

// After a driver crash Windows makes no new device while somebody holds the old one.
void dropLostDevices()
{
	std::lock_guard lock(warmMutex);
	std::erase_if(warmDevices, [](const auto &device) { return FAILED(device->GetDeviceRemovedReason()); });
}

void prepareDevices()
{
	ComPtr<IDXGIFactory4> factory;
	if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))))
		return;
	ComPtr<IDXGIAdapter1> adapter;
	for (UINT i = 0; factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
		DXGI_ADAPTER_DESC1 desc{};
		ComPtr<ID3D12Device> device;
		if (SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
		    SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
			std::lock_guard lock(warmMutex);
			warmDevices.push_back(device);
		}
	}
}

// The formats and names OBS itself uses for shared textures.
std::optional<gs_color_format> obsFormat(DXGI_FORMAT format)
{
	switch (format) {
	case DXGI_FORMAT_R8G8B8A8_TYPELESS:
		return GS_RGBA;
	case DXGI_FORMAT_B8G8R8A8_TYPELESS:
		return GS_BGRA;
	case DXGI_FORMAT_B8G8R8X8_TYPELESS:
		return GS_BGRX;
	case DXGI_FORMAT_R8G8B8A8_UNORM:
		return GS_RGBA_UNORM;
	case DXGI_FORMAT_B8G8R8A8_UNORM:
		return GS_BGRA_UNORM;
	case DXGI_FORMAT_B8G8R8X8_UNORM:
		return GS_BGRX_UNORM;
	case DXGI_FORMAT_R10G10B10A2_UNORM:
		return GS_R10G10B10A2;
	case DXGI_FORMAT_R16G16B16A16_FLOAT:
		return GS_RGBA16F;
	default:
		return std::nullopt;
	}
}

FrameBridge::Ptr openBridge(uint32_t handle, bool &gone)
{
	dropLostDevices();
	FrameBridge::Error error;
	auto bridge = FrameBridge::open(handle, static_cast<ID3D11Device *>(gs_get_device_obj()), error);
	if (!bridge)
		LOG(LOG_WARNING, "Fast game capture: %s", error.text.c_str());
	gone = error.gone;
	return bridge;
}

gs_texture_t *openWithBridge(uint32_t handle, bool &gone)
{
	auto bridge = openBridge(handle, gone);
	if (!bridge)
		return nullptr;
	const D3D12_RESOURCE_DESC &source = bridge->source();
	const auto format = obsFormat(source.Format);
	if (!format) {
		LOG(LOG_WARNING, "Fast game capture: format %d is not supported", static_cast<int>(source.Format));
		return nullptr;
	}
	const auto width = static_cast<uint32_t>(source.Width);
	gs_texture_t *const texture = gs_texture_create(width, source.Height, *format, 1, nullptr, 0);
	if (!texture)
		return nullptr;
	LOG(LOG_INFO, "Fast game capture: %ux%u, copied between the graphics cards with Direct3D 12", width,
	    source.Height);
	std::lock_guard lock(capturesMutex);
	Capture &capture = captures[texture];
	capture.handle = handle;
	capture.bridge = std::move(bridge);
	return texture;
}

// Called by the capture plugin inside the graphics context.
gs_texture_t *openShared(uint32_t handle)
{
	if (gs_texture_t *const texture = gs_texture_open_shared(handle))
		return texture; // the same GPU after all
	if (!enabled)
		return nullptr;
	bool gone = false;
	gs_texture_t *const texture = openWithBridge(handle, gone);
	openFailures = texture ? 0 : openFailures + 1;
	if (!texture && (!gone || openFailures >= kFailuresBeforeFallback))
		failureCallback();
	return texture;
}

void destroyTexture(gs_texture_t *texture)
{
	{
		std::lock_guard lock(capturesMutex);
		captures.erase(texture);
	}
	gs_texture_destroy(texture);
}

// OBS calls this before it updates its sources for the next frame.
void updateBridges(void *, float)
{
	bool fallback = false;
	obs_enter_graphics();
	{
		std::lock_guard lock(capturesMutex);
		for (auto &[texture, capture] : captures) {
			if (!capture.bridge) {
				if (Clock::now() < capture.retry)
					continue;
				bool gone = false;
				capture.bridge = openBridge(capture.handle, gone);
				if (capture.bridge)
					LOG(LOG_INFO, "Fast game capture: working again");
			}
			using Result = FrameBridge::Result;
			auto *const output = static_cast<ID3D11Texture2D *>(gs_texture_get_obj(texture));
			const Result result = capture.bridge ? capture.bridge->update(output) : Result::Failed;
			if (result == Result::NewFrame)
				capture.failures = 0;
			if (result != Result::Failed)
				continue;
			// OBS does not notice this. Its picture would stay frozen.
			if (capture.bridge)
				LOG(LOG_WARNING, "Fast game capture: a graphics card stopped responding");
			capture.bridge.reset();
			++capture.failures;
			fallback |= capture.failures == kFailuresBeforeFallback;
			capture.retry = Clock::now() + (capture.failures < kFailuresBeforeFallback
								? kReopenDelay
								: kReopenDelayAfterFallback);
		}
	}
	obs_leave_graphics();
	if (fallback)
		failureCallback();
}

} // namespace

bool startFastCapture(std::function<void()> onFailure)
{
	HMODULE const module = GetModuleHandleW(kCaptureModule);
	if (!module)
		return false;
	failureCallback = std::move(onFailure);
	const OpenShared open = openShared;
	const Destroy destroy = destroyTexture;
	if (!destroyPatch.apply(module, "gs_texture_destroy", reinterpret_cast<void *>(destroy)) ||
	    !openPatch.apply(module, "gs_texture_open_shared", reinterpret_cast<void *>(open))) {
		destroyPatch.restore();
		LOG(LOG_WARNING, "Fast game capture does not work with this version of OBS");
		return false;
	}
	enabled = true;
	obs_add_tick_callback(updateBridges, nullptr);
	warmUp = std::thread(prepareDevices);
	return true;
}

void enableFastCapture(bool enable)
{
	enabled = enable;
}

void stopFastCapture()
{
	if (!warmUp.joinable())
		return;
	warmUp.join();
	openPatch.restore();
	destroyPatch.restore();
	obs_remove_tick_callback(updateBridges, nullptr);
	obs_enter_graphics();
	{
		std::lock_guard lock(capturesMutex);
		captures.clear();
	}
	obs_leave_graphics();
	warmDevices.clear();
}
