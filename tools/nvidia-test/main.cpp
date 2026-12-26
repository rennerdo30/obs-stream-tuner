// SPDX-License-Identifier: GPL-2.0-or-later
// Finds out which NVIDIA encoder settings can change while a stream is running,
// what they cost and what they gain. Changes nothing on the PC. Writes
// NVIDIA-Ergebnis.txt and NVIDIA-Video.h264 next to the program.
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "nvEncodeAPI.h"

using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;

namespace {

constexpr UINT kNvidiaVendorId = 0x10de;
constexpr UINT kWidth = 1920, kHeight = 1080;
constexpr uint32_t kFps = 60, kGop = 120;
constexpr uint32_t kBitrate = 6000 * 1000;
constexpr int kTableFrames = 180;
constexpr int kStepFrames = 60;
constexpr size_t kBuffers = 48; // more than the longest look-ahead

FILE *report = nullptr;
NV_ENCODE_API_FUNCTION_LIST api{NV_ENCODE_API_FUNCTION_LIST_VER};
ComPtr<ID3D11Device> device;
ComPtr<ID3D11DeviceContext> context;

void say(const char *format, ...)
{
	char line[512];
	va_list arguments;
	va_start(arguments, format);
	std::vsnprintf(line, sizeof(line), format, arguments);
	va_end(arguments);
	std::printf("%s\n", line);
	if (report) {
		std::fprintf(report, "%s\n", line);
		std::fflush(report); // the results so far survive a crash
	}
}

double ms(Clock::duration d)
{
	return std::chrono::duration<double, std::milli>(d).count();
}

// A moving, detailed picture that is as hard to compress as a busy game.
class Picture {
public:
	Picture() : noise(kSize * kSize), frame(size_t(kWidth) * kHeight * 3 / 2)
	{
		uint32_t state = 12345;
		std::vector<float> value(kSize * kSize, 0.f);
		for (int cell = 128; cell >= 2; cell /= 2) {
			std::vector<float> grid((kSize / cell) * (kSize / cell));
			for (float &g : grid) {
				state = state * 1664525u + 1013904223u;
				g = float(state >> 16) / 65535.f;
			}
			const int cells = kSize / cell;
			const float weight = std::sqrt(float(cell)) / 26.f;
			for (int y = 0; y < kSize; ++y)
				for (int x = 0; x < kSize; ++x) {
					const int cx = x / cell, cy = y / cell;
					const float fx = float(x % cell) / cell, fy = float(y % cell) / cell;
					const auto at = [&](int gx, int gy) { return grid[(gy % cells) * cells + gx % cells]; };
					value[y * kSize + x] += weight * ((at(cx, cy) * (1 - fx) + at(cx + 1, cy) * fx) * (1 - fy) +
									  (at(cx, cy + 1) * (1 - fx) + at(cx + 1, cy + 1) * fx) * fy);
				}
		}
		for (size_t i = 0; i < value.size(); ++i)
			noise[i] = uint8_t(std::clamp(16.f + value[i] * 200.f, 16.f, 235.f));
	}

	const uint8_t *draw(int n)
	{
		// Three layers move at different speeds, with a cut every three seconds.
		const int cut = (n / 180) * 377;
		uint8_t *out = frame.data();
		for (UINT y = 0; y < kHeight; ++y) {
			const int speed = y < kHeight / 3 ? 2 : y < kHeight * 2 / 3 ? 7 : 15;
			const int sway = int(20 * std::sin((n + int(y) / 8) * 0.05));
			for (UINT x = 0; x < kWidth; ++x)
				*out++ = noise[((y + cut) % kSize) * kSize + (x + n * speed + sway + cut + kSize) % kSize];
		}
		for (UINT y = 0; y < kHeight / 2; ++y)
			for (UINT x = 0; x < kWidth / 2; ++x) {
				const uint8_t v = noise[((y + 300) % kSize) * kSize + (x + n * 3) % kSize];
				*out++ = uint8_t(96 + v / 4);
				*out++ = uint8_t(160 - v / 4);
			}
		return frame.data();
	}

private:
	static constexpr int kSize = 1024;
	std::vector<uint8_t> noise, frame;
};

struct Quality {
	const char *name;
	const GUID *preset;
	NV_ENC_MULTI_PASS multipass;
	bool aq, temporalAq;
	int lookahead;
	int bframes;
};

struct Result {
	int frames = 0, keyframes = 0;
	double time = 0, slowest = 0, qp = 0, bytes = 0;
	void print(const char *name) const
	{
		if (frames == 0)
			return say("  %-38s keine Bilder", name);
		say("  %-38s %6.2f ms (max %5.1f)  QP %5.2f  %6.0f kbit/s  Keyframes %d", name, time / frames, slowest,
		    qp / frames, bytes * 8 * kFps / frames / 1000, keyframes);
	}
};

class Encoder {
public:
	~Encoder() { close(); }

	NVENCSTATUS open(const Quality &quality, uint32_t bitrate = kBitrate)
	{
		NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS session{NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS_VER};
		session.deviceType = NV_ENC_DEVICE_TYPE_DIRECTX;
		session.device = device.Get();
		session.apiVersion = NVENCAPI_VERSION;
		NVENCSTATUS status = api.nvEncOpenEncodeSessionEx(&session, &encoder);
		if (status != NV_ENC_SUCCESS)
			return status;
		if ((status = configure(quality, bitrate)) != NV_ENC_SUCCESS)
			return status;
		if ((status = api.nvEncInitializeEncoder(encoder, &init)) != NV_ENC_SUCCESS)
			return status;
		for (size_t i = 0; i < kBuffers; ++i) {
			Buffer buffer;
			D3D11_TEXTURE2D_DESC desc{kWidth, kHeight, 1, 1, DXGI_FORMAT_NV12, {1, 0}, D3D11_USAGE_DEFAULT,
						  D3D11_BIND_RENDER_TARGET, 0, 0};
			if (FAILED(device->CreateTexture2D(&desc, nullptr, &buffer.texture)))
				return NV_ENC_ERR_OUT_OF_MEMORY;
			NV_ENC_REGISTER_RESOURCE resource{NV_ENC_REGISTER_RESOURCE_VER};
			resource.resourceType = NV_ENC_INPUT_RESOURCE_TYPE_DIRECTX;
			resource.resourceToRegister = buffer.texture.Get();
			resource.width = kWidth;
			resource.height = kHeight;
			resource.bufferFormat = NV_ENC_BUFFER_FORMAT_NV12;
			if ((status = api.nvEncRegisterResource(encoder, &resource)) != NV_ENC_SUCCESS)
				return status;
			buffer.registered = resource.registeredResource;
			NV_ENC_CREATE_BITSTREAM_BUFFER bitstream{NV_ENC_CREATE_BITSTREAM_BUFFER_VER};
			if ((status = api.nvEncCreateBitstreamBuffer(encoder, &bitstream)) != NV_ENC_SUCCESS)
				return status;
			buffer.bitstream = bitstream.bitstreamBuffer;
			buffers.push_back(buffer);
		}
		return NV_ENC_SUCCESS;
	}

	// Changes the running encoder without a reset and without a forced keyframe.
	NVENCSTATUS change(const Quality &quality, uint32_t bitrate)
	{
		const NV_ENC_CONFIG oldConfig = config;
		const NV_ENC_INITIALIZE_PARAMS oldInit = init;
		NVENCSTATUS status = configure(quality, bitrate);
		if (status == NV_ENC_SUCCESS) {
			NV_ENC_RECONFIGURE_PARAMS change{NV_ENC_RECONFIGURE_PARAMS_VER};
			change.reInitEncodeParams = init;
			status = api.nvEncReconfigureEncoder(encoder, &change);
		}
		if (status != NV_ENC_SUCCESS) {
			config = oldConfig;
			init = oldInit;
			init.encodeConfig = &config;
		}
		return status;
	}

	NVENCSTATUS encode(const uint8_t *picture, int number, bool keyframe, Result &result, FILE *out)
	{
		Buffer &buffer = buffers[next];
		next = (next + 1) % buffers.size();
		context->UpdateSubresource(buffer.texture.Get(), 0, nullptr, picture, kWidth, kWidth * kHeight);
		context->Flush();

		NV_ENC_MAP_INPUT_RESOURCE map{NV_ENC_MAP_INPUT_RESOURCE_VER};
		map.registeredResource = buffer.registered;
		NVENCSTATUS status = api.nvEncMapInputResource(encoder, &map);
		if (status != NV_ENC_SUCCESS)
			return status;
		buffer.mapped = map.mappedResource;
		NV_ENC_PIC_PARAMS params{NV_ENC_PIC_PARAMS_VER};
		params.pictureStruct = NV_ENC_PIC_STRUCT_FRAME;
		params.inputBuffer = buffer.mapped;
		params.bufferFmt = map.mappedBufferFmt;
		params.inputTimeStamp = uint64_t(number);
		params.inputWidth = kWidth;
		params.inputHeight = kHeight;
		params.outputBitstream = buffer.bitstream;
		if (keyframe)
			params.encodePicFlags = NV_ENC_PIC_FLAG_FORCEIDR | NV_ENC_PIC_FLAG_OUTPUT_SPSPPS;
		buffer.sent = Clock::now();
		status = api.nvEncEncodePicture(encoder, &params);
		if (status != NV_ENC_SUCCESS && status != NV_ENC_ERR_NEED_MORE_INPUT)
			return status;
		waiting.push_back(&buffer);
		return status == NV_ENC_SUCCESS ? collect(waiting.size() > held() ? waiting.size() - held() : 0, result, out)
						: NV_ENC_SUCCESS;
	}

	NVENCSTATUS finish(Result &result, FILE *out)
	{
		NV_ENC_PIC_PARAMS params{NV_ENC_PIC_PARAMS_VER};
		params.encodePicFlags = NV_ENC_PIC_FLAG_EOS;
		const NVENCSTATUS status = api.nvEncEncodePicture(encoder, &params);
		return status == NV_ENC_SUCCESS ? collect(waiting.size(), result, out) : status;
	}

	// What the platform gets once at the start of a stream.
	std::vector<uint8_t> header()
	{
		std::vector<uint8_t> data(512);
		uint32_t size = 0;
		NV_ENC_SEQUENCE_PARAM_PAYLOAD payload{NV_ENC_SEQUENCE_PARAM_PAYLOAD_VER};
		payload.spsppsBuffer = data.data();
		payload.inBufferSize = uint32_t(data.size());
		payload.outSPSPPSPayloadSize = &size;
		if (api.nvEncGetSequenceParams(encoder, &payload) != NV_ENC_SUCCESS)
			return {};
		data.resize(size);
		return data;
	}

	std::string lastError() const
	{
		const char *const text = encoder ? api.nvEncGetLastErrorString(encoder) : nullptr;
		return text ? text : "";
	}

private:
	struct Buffer {
		ComPtr<ID3D11Texture2D> texture;
		NV_ENC_REGISTERED_PTR registered = nullptr;
		NV_ENC_INPUT_PTR mapped = nullptr;
		NV_ENC_OUTPUT_PTR bitstream = nullptr;
		Clock::time_point sent;
	};

	// Pictures the encoder keeps back on purpose.
	size_t held() const
	{
		const auto &rc = config.rcParams;
		return size_t(rc.enableLookahead ? rc.lookaheadDepth : 0) + size_t(config.frameIntervalP - 1);
	}

	NVENCSTATUS configure(const Quality &quality, uint32_t bitrate)
	{
		NV_ENC_PRESET_CONFIG preset{NV_ENC_PRESET_CONFIG_VER};
		preset.presetCfg.version = NV_ENC_CONFIG_VER;
		const NVENCSTATUS status = api.nvEncGetEncodePresetConfigEx(encoder, NV_ENC_CODEC_H264_GUID, *quality.preset,
									    NV_ENC_TUNING_INFO_HIGH_QUALITY, &preset);
		if (status != NV_ENC_SUCCESS)
			return status;
		config = preset.presetCfg;
		config.version = NV_ENC_CONFIG_VER;
		config.profileGUID = NV_ENC_H264_PROFILE_HIGH_GUID;
		config.gopLength = kGop;
		config.frameIntervalP = quality.bframes + 1;
		config.encodeCodecConfig.h264Config.idrPeriod = kGop;
		config.encodeCodecConfig.h264Config.repeatSPSPPS = 1;
		config.encodeCodecConfig.h264Config.outputBufferingPeriodSEI = 1; // as OBS does
		config.encodeCodecConfig.h264Config.outputPictureTimingSEI = 1;
		NV_ENC_RC_PARAMS &rc = config.rcParams;
		rc.rateControlMode = NV_ENC_PARAMS_RC_CBR;
		rc.averageBitRate = rc.maxBitRate = rc.vbvBufferSize = bitrate;
		rc.multiPass = quality.multipass;
		rc.enableAQ = quality.aq;
		rc.enableTemporalAQ = quality.temporalAq;
		rc.enableLookahead = quality.lookahead > 0;
		rc.lookaheadDepth = uint16_t(quality.lookahead);

		init = {NV_ENC_INITIALIZE_PARAMS_VER};
		init.encodeGUID = NV_ENC_CODEC_H264_GUID;
		init.presetGUID = *quality.preset;
		init.tuningInfo = NV_ENC_TUNING_INFO_HIGH_QUALITY;
		init.encodeWidth = init.darWidth = init.maxEncodeWidth = kWidth;
		init.encodeHeight = init.darHeight = init.maxEncodeHeight = kHeight;
		init.frameRateNum = kFps;
		init.frameRateDen = 1;
		init.enablePTD = 1;
		init.encodeConfig = &config;
		return NV_ENC_SUCCESS;
	}

	NVENCSTATUS collect(size_t count, Result &result, FILE *out)
	{
		for (; count > 0 && !waiting.empty(); --count) {
			Buffer &buffer = *waiting.front();
			NV_ENC_LOCK_BITSTREAM lock{NV_ENC_LOCK_BITSTREAM_VER};
			lock.outputBitstream = buffer.bitstream;
			const NVENCSTATUS status = api.nvEncLockBitstream(encoder, &lock);
			if (status != NV_ENC_SUCCESS)
				return status;
			const double time = ms(Clock::now() - buffer.sent);
			++result.frames;
			result.keyframes += lock.pictureType == NV_ENC_PIC_TYPE_IDR;
			result.time += time;
			result.slowest = std::max(result.slowest, time);
			result.qp += lock.frameAvgQP;
			result.bytes += lock.bitstreamSizeInBytes;
			if (out)
				std::fwrite(lock.bitstreamBufferPtr, 1, lock.bitstreamSizeInBytes, out);
			api.nvEncUnlockBitstream(encoder, buffer.bitstream);
			api.nvEncUnmapInputResource(encoder, buffer.mapped);
			waiting.pop_front();
		}
		return NV_ENC_SUCCESS;
	}

	void close()
	{
		if (!encoder)
			return;
		for (Buffer *const buffer : waiting)
			api.nvEncUnmapInputResource(encoder, buffer->mapped);
		for (const Buffer &buffer : buffers) {
			api.nvEncUnregisterResource(encoder, buffer.registered);
			api.nvEncDestroyBitstreamBuffer(encoder, buffer.bitstream);
		}
		api.nvEncDestroyEncoder(encoder);
		encoder = nullptr;
	}

	void *encoder = nullptr;
	NV_ENC_CONFIG config{};
	NV_ENC_INITIALIZE_PARAMS init{};
	std::vector<Buffer> buffers;
	std::deque<Buffer *> waiting;
	size_t next = 0;
};

const Quality kStart = {"P5, wie OBS", &NV_ENC_PRESET_P5_GUID, NV_ENC_TWO_PASS_QUARTER_RESOLUTION, true, false, 0, 0};

bool setUp()
{
	ComPtr<IDXGIFactory1> factory;
	ComPtr<IDXGIAdapter1> adapter;
	if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
		return false;
	DXGI_ADAPTER_DESC1 desc{};
	bool found = false;
	for (UINT i = 0; !found && factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
		adapter->GetDesc1(&desc);
		say("Grafikkarte %u: %ls", i, desc.Description);
		found = desc.VendorId == kNvidiaVendorId;
	}
	if (!found) {
		say("Keine NVIDIA-Grafikkarte gefunden.");
		return false;
	}
	const HRESULT hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
					     D3D11_SDK_VERSION, &device, nullptr, &context);
	if (FAILED(hr)) {
		say("Direct3D 11 startet nicht: 0x%08lX", static_cast<unsigned long>(hr));
		return false;
	}
	HMODULE const library = LoadLibraryExW(L"nvEncodeAPI64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (!library) {
		say("Der NVIDIA-Treiber hat keinen Encoder (nvEncodeAPI64.dll fehlt).");
		return false;
	}
	using GetVersion = NVENCSTATUS(NVENCAPI *)(uint32_t *);
	using Create = NVENCSTATUS(NVENCAPI *)(NV_ENCODE_API_FUNCTION_LIST *);
	const auto getVersion = reinterpret_cast<GetVersion>(GetProcAddress(library, "NvEncodeAPIGetMaxSupportedVersion"));
	const auto create = reinterpret_cast<Create>(GetProcAddress(library, "NvEncodeAPICreateInstance"));
	uint32_t version = 0;
	if (!getVersion || !create || getVersion(&version) != NV_ENC_SUCCESS)
		return false;
	say("NVENC im Treiber: %u.%u, Testprogramm: %d.%d", version >> 4, version & 15, NVENCAPI_MAJOR_VERSION,
	    NVENCAPI_MINOR_VERSION);
	const NVENCSTATUS status = create(&api);
	if (status != NV_ENC_SUCCESS)
		say("NVENC startet nicht: Fehler %d. Bitte den NVIDIA-Treiber aktualisieren.", status);
	return status == NV_ENC_SUCCESS;
}

void testTable(Picture &picture)
{
	say("\n1. Was kostet und was bringt jede Einstellung? (niedrigerer QP = besseres Bild)");
	const auto quarter = NV_ENC_TWO_PASS_QUARTER_RESOLUTION, full = NV_ENC_TWO_PASS_FULL_RESOLUTION,
		   off = NV_ENC_MULTI_PASS_DISABLED;
	const Quality table[] = {
		{"P1", &NV_ENC_PRESET_P1_GUID, off, false, false, 0, 0},
		{"P4", &NV_ENC_PRESET_P4_GUID, off, false, false, 0, 0},
		{"P5", &NV_ENC_PRESET_P5_GUID, off, false, false, 0, 0},
		{"P7", &NV_ENC_PRESET_P7_GUID, off, false, false, 0, 0},
		{"P5 + Multipass 1/4", &NV_ENC_PRESET_P5_GUID, quarter, false, false, 0, 0},
		{"P5 + Multipass voll", &NV_ENC_PRESET_P5_GUID, full, false, false, 0, 0},
		{"P5 + AQ", &NV_ENC_PRESET_P5_GUID, off, true, false, 0, 0},
		{"P5 + Look-ahead 16", &NV_ENC_PRESET_P5_GUID, off, false, false, 16, 0},
		{"P5 + 2 B-Frames", &NV_ENC_PRESET_P5_GUID, off, false, false, 0, 2},
		{"P7 + alles", &NV_ENC_PRESET_P7_GUID, full, true, true, 16, 2},
	};
	for (const Quality &quality : table) {
		Encoder encoder;
		Result result;
		NVENCSTATUS status = encoder.open(quality);
		for (int i = 0; i < kTableFrames && status == NV_ENC_SUCCESS; ++i)
			status = encoder.encode(picture.draw(i), i, i == 0, result, nullptr);
		if (status == NV_ENC_SUCCESS)
			status = encoder.finish(result, nullptr);
		if (status == NV_ENC_SUCCESS)
			result.print(quality.name);
		else
			say("  %-38s Fehler %d %s", quality.name, status, encoder.lastError().c_str());
	}
}

void testLive(Picture &picture)
{
	say("\n2. Was laesst sich im laufenden Encoder aendern? (0 = klappt, Keyframes sollten 0 sein)");
	struct Step {
		Quality quality;
		uint32_t bitrate;
	};
	std::vector<Step> steps;
	const auto add = [&](const char *name, uint32_t bitrate, auto change) {
		Quality quality = kStart;
		quality.name = name;
		change(quality);
		steps.push_back({quality, bitrate});
	};
	add("Bitrate halbiert", kBitrate / 2, [](Quality &) {});
	add("Bitrate zurueck", kBitrate, [](Quality &) {});
	add("AQ aus", kBitrate, [](Quality &q) { q.aq = false; });
	add("Temporal AQ an", kBitrate, [](Quality &q) { q.temporalAq = true; });
	add("Multipass aus", kBitrate, [](Quality &q) { q.multipass = NV_ENC_MULTI_PASS_DISABLED; });
	add("Multipass voll", kBitrate, [](Quality &q) { q.multipass = NV_ENC_TWO_PASS_FULL_RESOLUTION; });
	add("Preset P7", kBitrate, [](Quality &q) { q.preset = &NV_ENC_PRESET_P7_GUID; });
	add("Preset P1", kBitrate, [](Quality &q) { q.preset = &NV_ENC_PRESET_P1_GUID; });
	add("Look-ahead 16 an", kBitrate, [](Quality &q) { q.lookahead = 16; });

	for (const Step &step : steps) {
		// A new encoder each time, so that a failed change cannot affect the next one.
		Encoder encoder;
		Result before, after;
		int number = 0;
		NVENCSTATUS status = encoder.open(kStart);
		for (; number < kStepFrames / 2 && status == NV_ENC_SUCCESS; ++number)
			status = encoder.encode(picture.draw(number), number, number == 0, before, nullptr);
		if (status != NV_ENC_SUCCESS) {
			say("  %-38s Start fehlgeschlagen: %d", step.quality.name, status);
			continue;
		}
		const auto start = Clock::now();
		const NVENCSTATUS changed = encoder.change(step.quality, step.bitrate);
		const double time = ms(Clock::now() - start);
		const std::string error = changed == NV_ENC_SUCCESS ? "" : encoder.lastError();
		for (const int end = number + kStepFrames; number < end && status == NV_ENC_SUCCESS; ++number)
			status = encoder.encode(picture.draw(number), number, false, after, nullptr);
		say("  %s: Ergebnis %d (%.2f ms) %s%s", step.quality.name, changed, time, error.c_str(),
		    status == NV_ENC_SUCCESS ? "" : ", danach Fehler beim Encodieren");
		before.print("   vorher");
		after.print("   nachher");
	}
}

void testSwap(Picture &picture, const std::wstring &path)
{
	say("\n3. Wechsel zu einem zweiten Encoder am Keyframe");
	FILE *const out = _wfopen(path.c_str(), L"wb");
	const Quality ladder[] = {
		{"P7 + alles", &NV_ENC_PRESET_P7_GUID, NV_ENC_TWO_PASS_FULL_RESOLUTION, true, true, 0, 0},
		{"P1", &NV_ENC_PRESET_P1_GUID, NV_ENC_MULTI_PASS_DISABLED, false, false, 0, 0},
		kStart,
	};
	std::unique_ptr<Encoder> running;
	int number = 0;
	for (int round = 0; round < 6; ++round) {
		const Quality &quality = ladder[round % 3];
		auto next = std::make_unique<Encoder>();
		// Opened while the other one is still running, as it would be in a stream.
		const auto start = Clock::now();
		NVENCSTATUS status = next->open(quality);
		const double opened = ms(Clock::now() - start);
		if (status != NV_ENC_SUCCESS) {
			say("  %s: Fehler %d %s", quality.name, status, next->lastError().c_str());
			break;
		}
		const auto closing = Clock::now();
		running = std::move(next);
		const double closed = ms(Clock::now() - closing);
		Result result;
		for (int i = 0; i < kStepFrames && status == NV_ENC_SUCCESS; ++i, ++number)
			status = running->encode(picture.draw(number), number, i == 0, result, out);
		say("  Oeffnen %.1f ms, Schliessen %.1f ms, Ergebnis %d", opened, closed, status);
		result.print(quality.name);
	}
	if (out)
		std::fclose(out);
}

std::string toHex(const std::vector<uint8_t> &data)
{
	std::string hex;
	char byte[4];
	for (const uint8_t value : data) {
		std::snprintf(byte, sizeof(byte), "%02x", value);
		hex += byte;
	}
	return hex;
}

// The steps Stream Tuner uses. It can only switch between steps with the same
// header, with the two B-frames that OBS uses.
void testSteps(Picture &picture)
{
	say("\n4. Passen die Stufen von Stream Tuner zusammen? (gleicher Header = Wechsel im Stream moeglich)");
	const auto quarter = NV_ENC_TWO_PASS_QUARTER_RESOLUTION, full = NV_ENC_TWO_PASS_FULL_RESOLUTION,
		   off = NV_ENC_MULTI_PASS_DISABLED;
	const Quality steps[] = {
		{"P1", &NV_ENC_PRESET_P1_GUID, off, true, false, 0, 2},
		{"P3", &NV_ENC_PRESET_P3_GUID, off, true, false, 0, 2},
		{"P4 + Multipass 1/4", &NV_ENC_PRESET_P4_GUID, quarter, true, false, 0, 2},
		{"P5 + Multipass 1/4", &NV_ENC_PRESET_P5_GUID, quarter, true, false, 0, 2},
		{"P6 + Multipass 1/4", &NV_ENC_PRESET_P6_GUID, quarter, true, false, 0, 2},
		{"P7 + Multipass voll", &NV_ENC_PRESET_P7_GUID, full, true, false, 0, 2},
	};
	for (const Quality &quality : steps) {
		Encoder encoder;
		Result result;
		NVENCSTATUS status = encoder.open(quality);
		const std::vector<uint8_t> header = status == NV_ENC_SUCCESS ? encoder.header() : std::vector<uint8_t>();
		for (int i = 0; i < kTableFrames && status == NV_ENC_SUCCESS; ++i)
			status = encoder.encode(picture.draw(i), i, i == 0, result, nullptr);
		if (status == NV_ENC_SUCCESS)
			status = encoder.finish(result, nullptr);
		if (status == NV_ENC_SUCCESS)
			result.print(quality.name);
		else
			say("  %-38s Fehler %d %s", quality.name, status, encoder.lastError().c_str());
		say("     Header bei 6000: %s", toHex(header).c_str());
		Encoder slower;
		if (slower.open(quality, kBitrate / 2) == NV_ENC_SUCCESS)
			say("     Header bei 3000: %s", toHex(slower.header()).c_str());
	}
}

std::wstring besideProgram(const wchar_t *name)
{
	std::wstring path(MAX_PATH, L'\0');
	path.resize(GetModuleFileNameW(nullptr, path.data(), MAX_PATH));
	return path.substr(0, path.find_last_of(L'\\') + 1) + name;
}

} // namespace

int main()
{
	const std::wstring reportPath = besideProgram(L"NVIDIA-Ergebnis.txt");
	report = _wfopen(reportPath.c_str(), L"w");
	if (!report)
		std::printf("Bitte das Programm zuerst aus der ZIP-Datei in einen Ordner ziehen.\n");
	say("Stream Tuner: NVIDIA-Test. Dauert ein bis zwei Minuten, bitte warten.\n");
	const bool ready = setUp();
	if (ready) {
		Picture picture;
		testTable(picture);
		testLive(picture);
		testSwap(picture, besideProgram(L"NVIDIA-Video.h264"));
		testSteps(picture);
	}
	say("\nFertig.");
	if (report) {
		std::fclose(report);
		ShellExecuteW(nullptr, L"open", reportPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	}
	std::printf("\nBitte schick die Datei NVIDIA-Ergebnis.txt zurueck (und NVIDIA-Video.h264, falls vorhanden).\n");
	std::printf("Zum Schliessen Enter druecken.\n");
	std::getchar();
	return ready ? 0 : 1;
}
