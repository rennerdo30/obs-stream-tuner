// SPDX-License-Identifier: GPL-2.0-or-later
// Manual check of FrameBridge on a PC with two GPUs; not part of the automatic
// tests. A thread plays the game: it fills a shared texture with one colour per
// frame. Every received frame must have exactly one colour (no tearing) and
// show a recent game frame.
//   bridge-bench <game adapter> <target adapter> <width> <height> <seconds> <game fps>
#include "frame-bridge.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;

static ComPtr<ID3D11Device> makeDevice(UINT index)
{
	ComPtr<IDXGIFactory4> factory;
	ComPtr<IDXGIAdapter1> adapter;
	ComPtr<ID3D11Device> device;
	if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) || FAILED(factory->EnumAdapters1(index, &adapter)))
		return nullptr;
	D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device,
			  nullptr, nullptr);
	return device;
}

int main(int argc, char **argv)
{
	if (argc != 7)
		return 2;
	const UINT width = std::atoi(argv[3]), height = std::atoi(argv[4]);
	const double seconds = std::atof(argv[5]), gameFps = std::atof(argv[6]);
	const ComPtr<ID3D11Device> game = makeDevice(std::atoi(argv[1])), target = makeDevice(std::atoi(argv[2]));
	if (!game || !target)
		return 1;

	D3D11_TEXTURE2D_DESC desc{width, height, 1, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT,
				  D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_SHARED};
	ComPtr<ID3D11Texture2D> shared, back;
	game->CreateTexture2D(&desc, nullptr, &shared);
	desc.MiscFlags = 0;
	desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET;
	game->CreateTexture2D(&desc, nullptr, &back);
	ComPtr<IDXGIResource> resource;
	HANDLE handle = nullptr;
	shared.As(&resource);
	resource->GetSharedHandle(&handle);

	desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	ComPtr<ID3D11Texture2D> output, staging;
	target->CreateTexture2D(&desc, nullptr, &output);
	desc.BindFlags = 0;
	desc.Usage = D3D11_USAGE_STAGING;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	target->CreateTexture2D(&desc, nullptr, &staging);
	ComPtr<ID3D11DeviceContext> context;
	target->GetImmediateContext(&context);

	FrameBridge::Error error;
	const auto opened = Clock::now();
	auto bridge = FrameBridge::open(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(handle)), target.Get(), error);
	if (!bridge) {
		std::printf("%s\n", error.text.c_str());
		return 1;
	}
	std::printf("opened in %.1f ms\n", std::chrono::duration<double, std::milli>(Clock::now() - opened).count());

	std::atomic<uint32_t> number = 0;
	std::atomic<bool> stop = false;
	std::thread gameThread([&] {
		ComPtr<ID3D11DeviceContext> gameContext;
		ComPtr<ID3D11RenderTargetView> view;
		game->GetImmediateContext(&gameContext);
		game->CreateRenderTargetView(back.Get(), nullptr, &view);
		auto next = Clock::now();
		while (!stop) {
			const uint32_t n = ++number;
			const float colour[] = {(n & 255) / 255.f, (n >> 8 & 255) / 255.f, 0.5f, 1.f};
			gameContext->ClearRenderTargetView(view.Get(), colour);
			gameContext->CopyResource(shared.Get(), back.Get());
			gameContext->Flush();
			next += std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1 / gameFps));
			std::this_thread::sleep_until(next);
		}
	});

	size_t ticks = 0, frames = 0, torn = 0;
	uint32_t maxLag = 0;
	std::vector<double> updateMs;
	const auto start = Clock::now();
	auto next = start;
	while (std::chrono::duration<double>(Clock::now() - start).count() < seconds) {
		++ticks;
		const auto before = Clock::now();
		const auto result = bridge->update(output.Get());
		updateMs.push_back(std::chrono::duration<double, std::milli>(Clock::now() - before).count());
		if (result == FrameBridge::Result::Failed) {
			std::printf("bridge failed\n");
			stop = true;
			gameThread.join();
			return 1;
		}
		if (result == FrameBridge::Result::NewFrame) {
			++frames;
			context->CopyResource(staging.Get(), output.Get());
			D3D11_MAPPED_SUBRESOURCE map{};
			if (SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) {
				uint32_t first = 0;
				std::memcpy(&first, map.pData, sizeof(first));
				bool same = true;
				for (UINT y = 0; y < height && same; y += 7) {
					uint32_t ends[2];
					const char *const row = static_cast<const char *>(map.pData) + size_t(map.RowPitch) * y;
					std::memcpy(&ends[0], row, 4);
					std::memcpy(&ends[1], row + size_t(width - 1) * 4, 4);
					same = ends[0] == first && ends[1] == first;
				}
				torn += !same;
				if (frames > 5)
					maxLag = std::max(maxLag, (number - (first & 0xFFFF)) & 0xFFFF);
				context->Unmap(staging.Get(), 0);
			}
		}
		context->Flush();
		next += std::chrono::microseconds(16667);
		std::this_thread::sleep_until(next);
	}
	stop = true;
	gameThread.join();
	std::sort(updateMs.begin(), updateMs.end());
	std::printf("ticks %zu  new frames %zu  torn %zu  max lag %u game frames  update median %.3f ms  p99 %.3f ms\n",
		    ticks, frames, torn, maxLag, updateMs[updateMs.size() / 2], updateMs[updateMs.size() * 99 / 100]);
	return torn == 0 && frames > 0 ? 0 : 1;
}
