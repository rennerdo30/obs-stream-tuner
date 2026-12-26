// SPDX-License-Identifier: GPL-2.0-or-later
#include "audio-balance.hpp"
#include "game-capture.hpp"
#include "gpu-dialog.hpp"
#include "gpus.hpp"
#include "log.hpp"
#include "restart.hpp"
#include "settings.hpp"
#include "slow-capture-warning.hpp"
#include "stream-tuner.hpp"
#include "updater.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QMessageBox>
#include <QTimer>
#include <QWidget>

OBS_DECLARE_MODULE()
OBS_MODULE_AUTHOR("rennerdo30")
OBS_MODULE_USE_DEFAULT_LOCALE("obs-gpu-select", "en-US")

namespace {

// Leaves OBS alone while it is still starting up.
constexpr int kUpdateCheckDelayMs = 5000;

QWidget *mainWindow()
{
	return static_cast<QWidget *>(obs_frontend_get_main_window());
}

QString text(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

void askForRestart(const QString &message)
{
	if (QMessageBox::question(mainWindow(), text("Title"), message) != QMessageBox::Yes)
		return;
	if (isObsBusy() || !restartObs())
		QMessageBox::warning(mainWindow(), text("Title"), text("RestartYourself"));
}

// Windows can renumber GPUs, for example after a hardware or driver change, and
// OBS only remembers the number. Finds the chosen GPU again.
void checkChosenGpu()
{
	Settings settings = loadSettings();
	const std::vector<Gpu> gpus = listGpus();
	const Gpu *const active = findGpuByLuid(gpus, currentRenderLuid());
	LOG(LOG_INFO, "OBS renders on: %s", active ? active->name.c_str() : "unknown");

	if (settings.gpuId.empty()) {
		if (gpus.size() > 1 && !settings.introShown) {
			settings.introShown = true;
			saveSettings(settings);
			showGpuDialog();
		}
		return;
	}
	const QString name = QString::fromStdString(settings.gpuName);
	const Gpu *const chosen = findGpuById(gpus, settings.gpuId);
	if (!chosen) {
		LOG(LOG_WARNING, "The chosen graphics card is gone: %s", settings.gpuName.c_str());
		settings.gpuId.clear();
		settings.gpuName.clear();
		saveSettings(settings);
		saveAdapterIndex(kDefaultAdapterIndex);
		if (active && active->index == kDefaultAdapterIndex)
			QMessageBox::information(mainWindow(), text("Title"), text("GpuGone").arg(name));
		else // on another card, or on the slow software renderer
			askForRestart(text("GpuGone.Restart").arg(name));
		return;
	}
	if (chosen == active)
		return;
	LOG(LOG_WARNING, "OBS should render on %s", chosen->name.c_str());
	saveAdapterIndex(chosen->index);
	askForRestart(text("WrongGpu").arg(name));
}

void finishedLoading()
{
	checkChosenGpu();
	scheduleSlowCaptureCheck();
	if (loadSettings().checkForUpdates)
		QTimer::singleShot(kUpdateCheckDelayMs, mainWindow(), [] { checkForUpdate(mainWindow(), false); });
}

void frontendEvent(enum obs_frontend_event event, void *)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		// Queued, so that a message box does not hold up OBS itself.
		QTimer::singleShot(0, mainWindow(), finishedLoading);
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
		closeGpuDialog(); // it shows sources that are about to go
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTING:
		prepareStreamTuner();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		startStreamTuner();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		stopStreamTuner();
		scheduleSlowCaptureCheck();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
	case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED:
	case OBS_FRONTEND_EVENT_VIRTUALCAM_STOPPED:
		scheduleSlowCaptureCheck();
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		stopStreamTuner();
		stopSlowCaptureWarning();
		stopUpdater();
		break;
	default:
		break;
	}
}

} // namespace

bool obs_module_load()
{
	LOG(LOG_INFO, "Version %s", PLUGIN_VERSION);
	registerAudioBalance();
	return true;
}

void obs_module_post_load()
{
	const std::vector<Gpu> gpus = listGpus();
	const Gpu *const active = findGpuByLuid(gpus, currentRenderLuid());
	startGameCaptureAdaption(loadSettings().adaptGameCapture && active && !active->mainMonitor);
	const Settings settings = loadSettings();
	setAudioOffset(AudioRole::Microphone, settings.microphoneOffset);
	setAudioOffset(AudioRole::Game, settings.gameOffset);
	setAudioOffset(AudioRole::Music, settings.musicOffset);
	startSlowCaptureWarning();
	obs_frontend_add_event_callback(frontendEvent, nullptr);
	obs_frontend_add_tools_menu_item(
		obs_module_text("Menu"), [](void *) { showGpuDialog(); }, nullptr);
}

void obs_module_unload()
{
	stopStreamTuner();
	stopUpdater();
	stopGameCaptureAdaption();
}

const char *obs_module_name()
{
	return "Stream Tuner for OBS";
}

const char *obs_module_description()
{
	return obs_module_text("Description");
}
