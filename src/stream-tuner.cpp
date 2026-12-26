// SPDX-License-Identifier: GPL-2.0-or-later
#include "stream-tuner.hpp"

#include "bitrate-control.hpp"
#include "log.hpp"
#include "settings.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.hpp>
#include <util/config-file.h>

#include <QMetaObject>
#include <QWidget>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>

namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kInterval = std::chrono::milliseconds(100);
constexpr const char *kRtmpOutput = "rtmp_output"; // the only one that reports congestion
constexpr const char *kBitrate = "bitrate";
constexpr const char *kRateControl = "rate_control";
constexpr const char *kLookahead = "lookahead";
constexpr const char *kObsControl = "dyn_bitrate"; // of the output, copied from the profile
constexpr double kMinimumShare = 0.15; // of the maximum, below that the picture is of no use
constexpr int kMinimumBitrate = 500;
// Some platforms name a technical limit far above what a stream needs.
constexpr int kHighestUsefulServiceLimit = 10000;

std::thread worker; // started and stopped on the UI thread
std::mutex mutex;   // protects everything below
std::condition_variable wake;
bool stopping = false;
TunerStatus status;

int intSetting(obs_encoder_t *encoder, const char *name)
{
	OBSDataAutoRelease settings = obs_encoder_get_settings(encoder);
	return static_cast<int>(obs_data_get_int(settings, name));
}

void applyBitrate(obs_encoder_t *encoder, int bitrate)
{
	if (intSetting(encoder, kBitrate) == bitrate)
		return;
	OBSDataAutoRelease change = obs_data_create();
	obs_data_set_int(change, kBitrate, bitrate);
	obs_encoder_update(encoder, change);
}

bool isNvenc(obs_encoder_t *encoder)
{
	return std::string_view(obs_encoder_get_id(encoder)).find("nvenc") != std::string_view::npos;
}

bool usesLookahead(obs_encoder_t *encoder)
{
	OBSDataAutoRelease settings = obs_encoder_get_settings(encoder);
	return isNvenc(encoder) && obs_data_get_bool(settings, kLookahead);
}

// With a variable bitrate or constant quality the encoder has limits of its own.
bool usesConstantBitrate(obs_encoder_t *encoder)
{
	OBSDataAutoRelease settings = obs_encoder_get_settings(encoder);
	const std::string_view mode = obs_data_get_string(settings, kRateControl);
	return mode.empty() || mode == "CBR" || mode == "ABR";
}

// Locale key of the reason, or null if the stream can be adapted.
const char *findProblem(obs_output_t *output, obs_encoder_t *encoder)
{
	OBSDataAutoRelease outputSettings = obs_output_get_settings(output);
	if (std::string_view(obs_output_get_id(output)) != kRtmpOutput)
		return "Problem.Protocol"; // does not report congestion
	if (!encoder || obs_output_get_video_encoder2(output, 1))
		return "Problem.Platform"; // Enhanced Broadcasting
	if (obs_data_get_bool(outputSettings, kObsControl))
		return "Problem.ObsControl";
	if (obs_output_get_delay(output) != 0)
		return "Problem.Delay"; // a change would only show after the delay
	if (!(obs_encoder_get_caps(encoder) & OBS_ENCODER_CAP_DYN_BITRATE) || intSetting(encoder, kBitrate) <= 0)
		return "Problem.Encoder";
	if (!usesConstantBitrate(encoder))
		return "Problem.RateControl";
	if (usesLookahead(encoder))
		return "Problem.Lookahead";
	return nullptr;
}

struct Job {
	OBSOutput output;
	OBSEncoder encoder;
	int configured = 0;     // from the settings of OBS
	int maximumSetting = 0; // from our settings, 0 = automatic
	int serviceMaximum = 0; // 0 = none
	int audio = 0;

	BitrateControl::Limits limits(int start) const
	{
		BitrateControl::Limits limits;
		limits.maximum = maximumSetting > 0 ? maximumSetting : std::max(configured, serviceMaximum);
		limits.minimum = std::min(limits.maximum,
					  std::max(kMinimumBitrate, static_cast<int>(limits.maximum * kMinimumShare)));
		limits.start = std::clamp(start, limits.minimum, limits.maximum);
		limits.audio = audio;
		return limits;
	}
};

void run(Job job)
{
	const OBSOutput &output = job.output;
	const OBSEncoder &encoder = job.encoder;
	BitrateControl control(job.limits(job.configured));
	applyBitrate(encoder, control.current());
	bool reconnecting = false;
	const auto start = Clock::now();
	auto next = start;
	std::unique_lock lock(mutex);
	for (;;) {
		next += kInterval;
		if (wake.wait_until(lock, next, [] { return stopping; }))
			break;
		// Nothing is sent now, which must not look like a good connection.
		if (obs_output_reconnecting(output)) {
			reconnecting = true;
			continue;
		}
		if (std::exchange(reconnecting, false))
			control.reconnected();
		lock.unlock();

		// OBS applies its own value again when the user saves the settings.
		if (const int bitrate = intSetting(encoder, kBitrate); bitrate != control.current()) {
			LOG(LOG_INFO, "The bitrate was set to %d kbit/s in OBS", bitrate);
			job.configured = bitrate;
			control = BitrateControl(job.limits(std::min(bitrate, control.current())));
			applyBitrate(encoder, control.current());
		}
		const BitrateControl::Sample sample{std::chrono::duration<double>(Clock::now() - start).count(),
						    obs_output_get_congestion(output),
						    obs_output_get_total_bytes(output)};
		const int before = control.current();
		const auto bitrate = control.update(sample);
		if (bitrate) {
			applyBitrate(encoder, *bitrate);
			LOG(LOG_INFO, "Bitrate %d -> %d kbit/s (congestion %.2f)", before, *bitrate, sample.congestion);
		}
		const int dropped = obs_output_get_frames_dropped(output);
		lock.lock();
		status.bitrate = control.current();
		status.maximum = job.limits(0).maximum;
		status.dropped = dropped;
	}
	lock.unlock();
	// The encoder keeps its settings, and the next stream starts with them.
	applyBitrate(encoder, job.configured);
}

} // namespace

void prepareStreamTuner()
{
	if (!loadSettings().adaptBitrate)
		return;

	// "Lookahead causes playback issues when bitrate changes mid-stream" (OBS,
	// which switches it off for its own control as well).
	OBSOutputAutoRelease output = obs_frontend_get_streaming_output();
	obs_encoder_t *const encoder = output ? obs_output_get_video_encoder(output) : nullptr;
	if (encoder && !obs_encoder_active(encoder) && usesLookahead(encoder)) {
		OBSDataAutoRelease change = obs_data_create();
		obs_data_set_bool(change, kLookahead, false);
		obs_encoder_update(encoder, change);
		LOG(LOG_INFO, "Look-ahead is off for this stream, it does not work with a changing bitrate");
	}

	// OBS copies this value right after the event that leads here. The queued
	// call puts the choice of the user back afterwards.
	config_t *const profile = obs_frontend_get_profile_config();
	if (config_get_bool(profile, "Stream1", "EnableMultitrackVideo") ||
	    !config_get_bool(profile, "Output", "DynamicBitrate"))
		return;
	config_set_bool(profile, "Output", "DynamicBitrate", false);
	LOG(LOG_INFO, "This plugin controls the bitrate of this stream instead of OBS");
	QMetaObject::invokeMethod(
		static_cast<QWidget *>(obs_frontend_get_main_window()),
		[] { config_set_bool(obs_frontend_get_profile_config(), "Output", "DynamicBitrate", true); },
		Qt::QueuedConnection);
}

void startStreamTuner()
{
	stopStreamTuner();
	const Settings settings = loadSettings();
	OBSOutputAutoRelease output = obs_frontend_get_streaming_output();
	if (!settings.adaptBitrate || !output)
		return;
	obs_encoder_t *const encoder = obs_output_get_video_encoder(output);
	if (const char *const problem = findProblem(output, encoder)) {
		LOG(LOG_INFO, "The bitrate of this stream is not adapted: %s", problem);
		std::lock_guard lock(mutex);
		status.problem = problem;
		return;
	}

	Job job;
	job.output = output.Get();
	job.encoder = encoder;
	job.configured = intSetting(encoder, kBitrate);
	job.maximumSetting = settings.maximumBitrate;
	int video = 0, audio = 0;
	obs_service_get_max_bitrate(obs_frontend_get_streaming_service(), &video, &audio);
	if (video <= kHighestUsefulServiceLimit)
		job.serviceMaximum = video;
	if (obs_encoder_t *const audioEncoder = obs_output_get_audio_encoder(output, 0))
		job.audio = intSetting(audioEncoder, kBitrate);

	const BitrateControl::Limits limits = job.limits(job.configured);
	LOG(LOG_INFO, "Adapting the bitrate of '%s': start %d, at most %d, at least %d kbit/s",
	    obs_encoder_get_id(encoder), limits.start, limits.maximum, limits.minimum);
	OBSOutputAutoRelease recording = obs_frontend_get_recording_output();
	if (recording && obs_output_get_video_encoder(recording) == encoder)
		LOG(LOG_INFO, "Recordings use the encoder of the stream, so their quality changes as well");
	stopping = false;
	status = {true, limits.start, limits.maximum, 0, nullptr};
	worker = std::thread(run, std::move(job));
}

void stopStreamTuner()
{
	{
		std::lock_guard lock(mutex);
		stopping = true;
		status = {};
	}
	wake.notify_all();
	if (worker.joinable())
		worker.join();
}

TunerStatus streamTunerStatus()
{
	std::lock_guard lock(mutex);
	return status;
}
