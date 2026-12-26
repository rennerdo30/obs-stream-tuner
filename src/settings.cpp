// SPDX-License-Identifier: GPL-2.0-or-later
#include "settings.hpp"

#include "log.hpp"

#include <obs-frontend-api.h>
#include <util/config-file.h>

namespace {

constexpr const char *kGpuId = "Gpu";
constexpr const char *kGpuName = "GpuName";
constexpr const char *kAdaptGameCapture = "AdaptGameCapture";
constexpr const char *kCheckForUpdates = "CheckForUpdates";
constexpr const char *kIntroShown = "IntroShown";
constexpr const char *kAdaptBitrate = "AdaptBitrate";
constexpr const char *kAdaptQuality = "AdaptQuality";
constexpr const char *kMaximumBitrate = "MaximumBitrate";
constexpr const char *kMicrophoneOffset = "MicrophoneOffset";
constexpr const char *kGameOffset = "GameOffset";
constexpr const char *kMusicOffset = "MusicOffset";

config_t *userConfig()
{
	config_t *const config = obs_frontend_get_user_config();
	const Settings defaults;
	config_set_default_bool(config, kPluginSection, kAdaptGameCapture, defaults.adaptGameCapture);
	config_set_default_bool(config, kPluginSection, kCheckForUpdates, defaults.checkForUpdates);
	config_set_default_bool(config, kPluginSection, kAdaptBitrate, defaults.adaptBitrate);
	config_set_default_bool(config, kPluginSection, kAdaptQuality, defaults.adaptQuality);
	return config;
}

std::string readString(config_t *config, const char *key)
{
	const char *const value = config_get_string(config, kPluginSection, key);
	return value ? value : "";
}

void save(config_t *config)
{
	if (config_save_safe(config, "tmp", nullptr) != CONFIG_SUCCESS)
		LOG(LOG_ERROR, "Saving user.ini failed");
}

} // namespace

Settings loadSettings()
{
	config_t *const config = userConfig();
	Settings settings;
	settings.gpuId = readString(config, kGpuId);
	settings.gpuName = readString(config, kGpuName);
	settings.adaptGameCapture = config_get_bool(config, kPluginSection, kAdaptGameCapture);
	settings.checkForUpdates = config_get_bool(config, kPluginSection, kCheckForUpdates);
	settings.introShown = config_get_bool(config, kPluginSection, kIntroShown);
	settings.adaptBitrate = config_get_bool(config, kPluginSection, kAdaptBitrate);
	settings.adaptQuality = config_get_bool(config, kPluginSection, kAdaptQuality);
	settings.maximumBitrate = static_cast<int>(config_get_int(config, kPluginSection, kMaximumBitrate));
	const auto readInt = [&](const char *key) {
		return static_cast<int>(config_get_int(config, kPluginSection, key));
	};
	settings.microphoneOffset = readInt(kMicrophoneOffset);
	settings.gameOffset = readInt(kGameOffset);
	settings.musicOffset = readInt(kMusicOffset);
	return settings;
}

void saveSettings(const Settings &settings)
{
	config_t *const config = userConfig();
	config_set_string(config, kPluginSection, kGpuId, settings.gpuId.c_str());
	config_set_string(config, kPluginSection, kGpuName, settings.gpuName.c_str());
	config_set_bool(config, kPluginSection, kAdaptGameCapture, settings.adaptGameCapture);
	config_set_bool(config, kPluginSection, kCheckForUpdates, settings.checkForUpdates);
	config_set_bool(config, kPluginSection, kIntroShown, settings.introShown);
	config_set_bool(config, kPluginSection, kAdaptBitrate, settings.adaptBitrate);
	config_set_bool(config, kPluginSection, kAdaptQuality, settings.adaptQuality);
	config_set_int(config, kPluginSection, kMaximumBitrate, settings.maximumBitrate);
	config_set_int(config, kPluginSection, kMicrophoneOffset, settings.microphoneOffset);
	config_set_int(config, kPluginSection, kGameOffset, settings.gameOffset);
	config_set_int(config, kPluginSection, kMusicOffset, settings.musicOffset);
	save(config);
}

void saveAdapterIndex(uint32_t index)
{
	config_t *const config = userConfig();
	config_set_uint(config, kObsVideoSection, kObsAdapterKey, index);
	save(config);
	LOG(LOG_INFO, "OBS will render on adapter %u from the next start", index);
}
