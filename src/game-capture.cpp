// SPDX-License-Identifier: GPL-2.0-or-later
#include "game-capture.hpp"

#include "fast-capture.hpp"
#include "log.hpp"

#include <obs-module.h>
#include <obs.hpp>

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

std::atomic<bool> adaptionNeeded = false;
bool fastCaptureRunning = false; // UI thread only
bool fastCaptureFailed = false;  // UI thread only

// While OBS loads a scene collection, it restores the private settings only
// after "source_create" and drops a mark made there. Such sources wait here for
// "source_load", which follows the restore.
std::mutex changedMutex;
std::set<std::string> changedOnCreate;

bool isGameCapture(obs_source_t *source)
{
	const char *const id = obs_source_get_unversioned_id(source);
	return id && std::strcmp(id, kGameCaptureId) == 0;
}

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
	LOG(LOG_INFO, "Game capture '%s': multi-adapter compatibility %s", obs_source_get_name(source),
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
	LOG(LOG_WARNING, "Fast game capture failed, using multi-adapter compatibility until OBS restarts");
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
	adaptionNeeded = needed && (!fastCaptureRunning || fastCaptureFailed);
}

} // namespace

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
