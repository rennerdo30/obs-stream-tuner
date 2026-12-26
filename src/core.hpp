// SPDX-License-Identifier: GPL-2.0-or-later
// Logic without OBS, Qt or Windows UI, shared by the plugin, the helper and the tests.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Where OBS keeps the render GPU: user.ini, [Video] AdapterIdx.
inline constexpr const char *kObsVideoSection = "Video";
inline constexpr const char *kObsAdapterKey = "AdapterIdx";
inline constexpr uint32_t kDefaultAdapterIndex = 0;
// Our own settings live in the same file, so a reset clears both together.
inline constexpr const char *kPluginSection = "ObsGpuSelect";

struct Gpu {
	uint32_t index = 0;       // DXGI adapter index, the value OBS stores
	std::string name;         // UTF-8, as shown by Windows
	std::string id;           // stable across restarts, unlike index and luid
	int64_t luid = 0;         // valid until Windows restarts
	bool hasMonitor = false;  // at least one monitor is connected
	bool mainMonitor = false; // drives the main monitor
};

// Hardware identity plus a counter that tells identical cards apart.
std::string makeGpuId(uint32_t vendor, uint32_t device, uint32_t subsystem, const std::vector<Gpu> &previous);

const Gpu *findGpuById(const std::vector<Gpu> &gpus, std::string_view id);
const Gpu *findGpuByLuid(const std::vector<Gpu> &gpus, int64_t luid);

// Line-based INI edits that keep everything else in the file untouched.
std::string setIniValue(std::string_view text, std::string_view section, std::string_view key, std::string_view value);
std::string removeIniSection(std::string_view text, std::string_view section);

// Plain versions only: 1.2.3
bool isVersion(std::string_view text);
// False if either is not a plain version.
bool isNewerVersion(std::string_view candidate, std::string_view current);

// Quotes one argument the way CommandLineToArgvW reads it back.
std::wstring quoteArgument(std::wstring_view argument);
// Drops options that must not repeat on an automatic restart, such as going live.
std::vector<std::wstring> restartArguments(const std::vector<std::wstring> &arguments);

// 64 hex digits, returned in lower case.
std::optional<std::string> parseSha256(std::string_view text);
