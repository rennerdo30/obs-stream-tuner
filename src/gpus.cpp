// SPDX-License-Identifier: GPL-2.0-or-later
#include "gpus.hpp"

#include "log.hpp"

#include <obs-module.h>

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {

// "Microsoft Basic Render Driver" does not always carry the software flag.
constexpr UINT kMicrosoftVendorId = 0x1414;
constexpr UINT kBasicRenderDeviceId = 0x8c;

bool isSoftware(const DXGI_ADAPTER_DESC1 &desc)
{
	return (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) ||
	       (desc.VendorId == kMicrosoftVendorId && desc.DeviceId == kBasicRenderDeviceId);
}

int64_t toInt64(LUID luid)
{
	return (static_cast<int64_t>(luid.HighPart) << 32) | luid.LowPart;
}

std::string toUtf8(const wchar_t *text)
{
	const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
	if (size <= 1)
		return {};
	std::string result(static_cast<size_t>(size) - 1, '\0');
	WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size, nullptr, nullptr);
	return result;
}

void readMonitors(IDXGIAdapter1 *adapter, Gpu &gpu)
{
	ComPtr<IDXGIOutput> output;
	for (UINT i = 0; adapter->EnumOutputs(i, output.ReleaseAndGetAddressOf()) == S_OK; ++i) {
		DXGI_OUTPUT_DESC desc{};
		if (FAILED(output->GetDesc(&desc)) || !desc.AttachedToDesktop)
			continue;
		gpu.hasMonitor = true;
		MONITORINFO info{};
		info.cbSize = sizeof(info);
		if (GetMonitorInfoW(desc.Monitor, &info) && (info.dwFlags & MONITORINFOF_PRIMARY))
			gpu.mainMonitor = true;
	}
}

} // namespace

std::vector<Gpu> listGpus()
{
	std::vector<Gpu> gpus;
	ComPtr<IDXGIFactory1> factory;
	const HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
	if (FAILED(hr)) {
		LOG(LOG_ERROR, "Listing graphics cards failed: 0x%08lX", static_cast<unsigned long>(hr));
		return gpus;
	}
	ComPtr<IDXGIAdapter1> adapter;
	for (UINT i = 0; factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
		DXGI_ADAPTER_DESC1 desc{};
		if (FAILED(adapter->GetDesc1(&desc)) || isSoftware(desc))
			continue;
		Gpu gpu;
		gpu.index = i;
		gpu.name = toUtf8(desc.Description);
		gpu.id = makeGpuId(desc.VendorId, desc.DeviceId, desc.SubSysId, gpus);
		gpu.luid = toInt64(desc.AdapterLuid);
		readMonitors(adapter.Get(), gpu);
		gpus.push_back(std::move(gpu));
	}
	return gpus;
}

int64_t currentRenderLuid()
{
	int64_t luid = 0;
	obs_enter_graphics();
	if (gs_get_device_type() == GS_DEVICE_DIRECT3D_11) {
		auto *const device = static_cast<ID3D11Device *>(gs_get_device_obj());
		ComPtr<IDXGIDevice> dxgiDevice;
		ComPtr<IDXGIAdapter> adapter;
		DXGI_ADAPTER_DESC desc{};
		if (device && SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgiDevice))) &&
		    SUCCEEDED(dxgiDevice->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&desc)))
			luid = toInt64(desc.AdapterLuid);
	}
	obs_leave_graphics();
	return luid;
}
