// SPDX-License-Identifier: GPL-2.0-or-later
#include "game-capture.hpp"

#include "fast-capture.hpp"
#include "log.hpp"

#include <obs-module.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <utility>

namespace {

constexpr const char *kGameCaptureId = "game_capture";
constexpr const char *kCompatibilityKey = "sli_compatibility"; // name used by OBS
constexpr const char *kSetByUsKey = "obs_gpu_select_compatibility";
constexpr const char *kKeepKey = "obs_gpu_select_keep_compatibility";

std::atomic<bool> adaptionNeeded = false;
bool fastCaptureRunning = false; // UI thread only
bool fastCaptureFailed = false;  // UI thread only
bool fastCaptureInUse = false;   // UI thread only

// While OBS loads a scene collection, it restores the private settings only
// after "source_create" and drops a mark made there. Such sources wait here for
// "source_load", which follows the restore.
std::mutex changedMutex;
std::set<std::string> changedOnCreate;

bool adaptSource(obs_source_t *source)
{
	if (!isGameCapture(source))
		return false;

	const bool needed = adaptionNeeded;
	OBSDataAutoRelease settings = obs_source_get_settings(source);
	OBSDataAutoRelease ours = obs_source_get_private_settings(source);
	const bool enabled = obs_data_get_bool(settings, kCompatibilityKey);
	const bool setByUs = obs_data_get_bool(ours, kSetByUsKey);

	// An option the user switched on is never switched off.
	if (needed == enabled || (!needed && !setByUs))
		return false;

	OBSDataAutoRelease change = obs_data_create();
	obs_data_set_bool(change, kCompatibilityKey, needed);
	obs_source_update(source, change);
	obs_data_set_bool(ours, kSetByUsKey, needed);
	LOG(LOG_INFO, "Game capture '%s': slow SLI/Crossfire mode %s", obs_source_get_name(source),
	    needed ? "on" : "off");
	return true;
}

void sourceCreated(void *, calldata_t *data)
{
	auto *const source = static_cast<obs_source_t *>(calldata_ptr(data, "source"));
	if (source && adaptSource(source)) {
		std::lock_guard lock(changedMutex);
		changedOnCreate.insert(obs_source_get_uuid(source));
	}
}

void sourceLoaded(void *, calldata_t *data)
{
	auto *const source = static_cast<obs_source_t *>(calldata_ptr(data, "source"));
	if (!source || !isGameCapture(source))
		return;
	bool changed = false;
	{
		std::lock_guard lock(changedMutex);
		changed = changedOnCreate.erase(obs_source_get_uuid(source)) > 0;
	}
	if (changed) {
		OBSDataAutoRelease ours = obs_source_get_private_settings(source);
		obs_data_set_bool(ours, kSetByUsKey, true);
	} else {
		adaptSource(source);
	}
}

bool adaptEach(void *, obs_source_t *source)
{
	adaptSource(source);
	return true;
}

void useCompatibility(void *)
{
	if (std::exchange(fastCaptureFailed, true))
		return;
	LOG(LOG_WARNING, "Fast game capture failed, using the slow SLI/Crossfire mode until OBS restarts");
	fastCaptureInUse = false;
	adaptionNeeded = true;
	obs_enum_sources(adaptEach, nullptr);
}

// The fast way if possible, otherwise the compatibility option of OBS.
void chooseMethod(bool needed)
{
	if (needed && !fastCaptureRunning && !fastCaptureFailed) {
		// Failures arrive on the graphics thread, where sources must not be changed.
		fastCaptureRunning = startFastCapture([] { obs_queue_task(OBS_TASK_UI, useCompatibility, nullptr, false); });
	} else if (fastCaptureRunning) {
		enableFastCapture(needed);
	}
	fastCaptureInUse = needed && fastCaptureRunning && !fastCaptureFailed;
	adaptionNeeded = needed && !fastCaptureInUse;
}

bool collectSlow(void *param, obs_source_t *source)
{
	if (!isGameCapture(source))
		return true;
	OBSDataAutoRelease settings = obs_source_get_settings(source);
	OBSDataAutoRelease ours = obs_source_get_private_settings(source);
	if (!obs_data_get_bool(settings, kCompatibilityKey))
		obs_data_erase(ours, kKeepKey); // ask again if it is switched on later
	else if (!obs_data_get_bool(ours, kKeepKey))
		static_cast<std::vector<OBSSource> *>(param)->emplace_back(source);
	return true;
}

} // namespace

bool isGameCapture(const obs_source_t *source)
{
	const char *const id = obs_source_get_unversioned_id(source);
	return id && std::strcmp(id, kGameCaptureId) == 0;
}

std::vector<OBSSource> slowGameCaptures()
{
	std::vector<OBSSource> sources;
	if (fastCaptureInUse)
		obs_enum_sources(collectSlow, &sources);
	return sources;
}

std::string slowOptionName()
{
	std::string name = "SLI/Crossfire";
	obs_properties_t *const properties = obs_get_source_properties(kGameCaptureId);
	obs_property_t *const option = properties ? obs_properties_get(properties, kCompatibilityKey) : nullptr;
	if (option && obs_property_description(option))
		name = obs_property_description(option);
	obs_properties_destroy(properties);
	return name;
}

void answerSlowGameCapture(obs_source_t *source, bool switchOff)
{
	LOG(LOG_INFO, "Game capture '%s': the user %s", obs_source_get_name(source),
	    switchOff ? "switched the slow mode off" : "keeps the slow mode");
	if (switchOff) {
		OBSDataAutoRelease change = obs_data_create();
		obs_data_set_bool(change, kCompatibilityKey, false);
		obs_source_update(source, change);
	} else {
		OBSDataAutoRelease ours = obs_source_get_private_settings(source);
		obs_data_set_bool(ours, kKeepKey, true);
	}
}

void startGameCaptureAdaption(bool needed)
{
	chooseMethod(needed);
	signal_handler_connect(obs_get_signal_handler(), "source_create", sourceCreated, nullptr);
	signal_handler_connect(obs_get_signal_handler(), "source_load", sourceLoaded, nullptr);
}

void stopGameCaptureAdaption()
{
	signal_handler_disconnect(obs_get_signal_handler(), "source_create", sourceCreated, nullptr);
	signal_handler_disconnect(obs_get_signal_handler(), "source_load", sourceLoaded, nullptr);
	stopFastCapture();
}

void setGameCaptureAdaption(bool needed)
{
	chooseMethod(needed);
	obs_enum_sources(adaptEach, nullptr);
}
