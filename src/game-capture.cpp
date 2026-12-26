// SPDX-License-Identifier: GPL-2.0-or-later
#include "game-capture.hpp"

#include "log.hpp"

#include <obs-module.h>
#include <obs.hpp>

#include <atomic>
#include <cstring>

namespace {

constexpr const char *kGameCaptureId = "game_capture";
constexpr const char *kCompatibilityKey = "sli_compatibility"; // name used by OBS
constexpr const char *kSetByUsKey = "obs_gpu_select_compatibility";

std::atomic<bool> adaptionNeeded = false;

void adaptSource(obs_source_t *source)
{
	const char *const id = obs_source_get_unversioned_id(source);
	if (!id || std::strcmp(id, kGameCaptureId) != 0)
		return;

	const bool needed = adaptionNeeded;
	OBSDataAutoRelease settings = obs_source_get_settings(source);
	OBSDataAutoRelease ours = obs_source_get_private_settings(source);
	const bool enabled = obs_data_get_bool(settings, kCompatibilityKey);
	const bool setByUs = obs_data_get_bool(ours, kSetByUsKey);

	// An option the user switched on is never switched off.
	if (needed == enabled || (!needed && !setByUs))
		return;

	OBSDataAutoRelease change = obs_data_create();
	obs_data_set_bool(change, kCompatibilityKey, needed);
	obs_source_update(source, change);
	obs_data_set_bool(ours, kSetByUsKey, needed);
	LOG(LOG_INFO, "Game capture '%s': multi-adapter compatibility %s", obs_source_get_name(source),
	    needed ? "on" : "off");
}

void sourceCreated(void *, calldata_t *data)
{
	if (auto *const source = static_cast<obs_source_t *>(calldata_ptr(data, "source")))
		adaptSource(source);
}

bool adaptEach(void *, obs_source_t *source)
{
	adaptSource(source);
	return true;
}

} // namespace

void startGameCaptureAdaption(bool needed)
{
	adaptionNeeded = needed;
	signal_handler_connect(obs_get_signal_handler(), "source_create", sourceCreated, nullptr);
}

void stopGameCaptureAdaption()
{
	signal_handler_disconnect(obs_get_signal_handler(), "source_create", sourceCreated, nullptr);
}

void setGameCaptureAdaption(bool needed)
{
	adaptionNeeded = needed;
	obs_enum_sources(adaptEach, nullptr);
}
