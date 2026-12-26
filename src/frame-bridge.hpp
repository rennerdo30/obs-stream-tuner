// SPDX-License-Identifier: GPL-2.0-or-later
// Copies a texture that a game shares on one GPU to a texture on another GPU,
// using Direct3D 12 memory both GPUs can reach. The CPU never touches a pixel
// and neither the game nor the caller waits for a copy.
//
//   game GPU:  shared texture -> snapshot (graphics queue) -> shared memory (copy queue)
//   other GPU: shared memory -> texture (copy queue) -> output (Direct3D 11)
#pragma once

#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

class FrameBridge {
public:
	// Waits briefly for running copies. If a GPU hangs, the memory it may still
	// use is given up instead of freed.
	struct Deleter {
		void operator()(FrameBridge *bridge) const;
	};
	using Ptr = std::unique_ptr<FrameBridge, Deleter>;

	struct Error {
		std::string text;
		bool gone = false; // the texture no longer exists, for example because the game closed
	};
	// Finds the GPU that owns the legacy shared handle. Null on failure.
	static Ptr open(uint32_t sharedHandle, ID3D11Device *target, Error &error);
	FrameBridge(const FrameBridge &) = delete;
	FrameBridge &operator=(const FrameBridge &) = delete;

	const D3D12_RESOURCE_DESC &source() const { return sourceDesc; }

	enum class Result { NoNewFrame, NewFrame, Failed };
	// Call once per output frame on the thread that owns the target's immediate
	// context. Shows the newest finished copy in output and starts the next one.
	// output has the size and format family of the source.
	Result update(ID3D11Texture2D *output);

private:
	template<typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;
	static constexpr size_t kSlots = 3;

	struct Commands {
		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12GraphicsCommandList> list;
	};
	struct Slot {
		ComPtr<ID3D12Resource> snapshot; // game GPU
		ComPtr<ID3D12Resource> sent;     // shared memory, seen by the game GPU
		ComPtr<ID3D12Resource> received; // the same memory, seen by the target GPU
		ComPtr<ID3D12Resource> arrived;  // target GPU
		ComPtr<ID3D11Texture2D> readable; // the same texture in Direct3D 11
		Commands take, send, receive;
		uint64_t frame = 0;   // last copy started in this slot
		uint64_t readMark = 0; // value of readFence once Direct3D 11 is done with it
	};

	FrameBridge() = default;
	~FrameBridge() = default;
	bool finish(DWORD timeoutMs);
	HRESULT createSharedHeap(uint64_t bytes, ComPtr<ID3D12Heap> &sendHeap, ComPtr<ID3D12Heap> &receiveHeap);
	HRESULT create(ID3D11Device *target);
	HRESULT createSlot(ID3D11Device *target, ID3D12Heap *sendHeap, ID3D12Heap *receiveHeap, uint64_t offset, Slot &slot);
	HRESULT record(Slot &slot);
	HRESULT startCopy(Slot &slot);

	ComPtr<ID3D12Device> gameDevice, targetDevice;
	ComPtr<ID3D12Resource> shared;
	D3D12_RESOURCE_DESC sourceDesc{};
	D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
	uint64_t frameBytes = 0;

	ComPtr<ID3D12CommandQueue> takeQueue, sendQueue, receiveQueue;
	ComPtr<ID3D12Fence> takenFence;                    // snapshot finished, game GPU only
	ComPtr<ID3D12Fence> sentFence, sentFenceOnTarget; // one fence on both GPUs
	ComPtr<ID3D12Fence> arrivedFence;                 // target GPU only
	ComPtr<ID3D11DeviceContext4> context;
	ComPtr<ID3D11Fence> readFence;

	std::array<Slot, kSlots> slots;
	uint64_t lastStarted = 0;
	uint64_t lastShown = 0;
	uint64_t lastRead = 0;
	uint64_t lastArrived = 0;
	std::chrono::steady_clock::time_point lastProgress; // when a copy finished or none was running
	bool failed = false;
};
