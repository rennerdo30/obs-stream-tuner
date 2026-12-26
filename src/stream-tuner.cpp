// SPDX-License-Identifier: GPL-2.0-or-later
#include "stream-tuner.hpp"

#include "bitrate-control.hpp"
#include "encoder-handover.hpp"
#include "log.hpp"
#include "quality-control.hpp"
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
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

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

struct QualityStep {
	const char *name; // as in the settings of OBS
	EncoderSettings settings;
};

// From fast to beautiful. Only settings that leave the structure of the stream
// alone, so the number of B-frames is not one of them.
const std::vector<QualityStep> &amdSteps(std::string_view codec)
{
	static const std::vector<QualityStep> steps = {{"Speed", {{"preset", "speed"}}},
						       {"Balanced", {{"preset", "balanced"}}},
						       {"Quality", {{"preset", "quality"}}}};
	static const std::vector<QualityStep> av1Steps = {steps[0], steps[1], steps[2],
							  {"High Quality", {{"preset", "highQuality"}}}};
	// For other codecs OBS does not know it and would take "balanced".
	return codec == "av1" ? av1Steps : steps;
}

const std::vector<QualityStep> &nvidiaSteps()
{
	static const std::vector<QualityStep> steps = {{"P1", {{"preset", "p1"}, {"multipass", "disabled"}}},
						       {"P3", {{"preset", "p3"}, {"multipass", "disabled"}}},
						       {"P4", {{"preset", "p4"}, {"multipass", "qres"}}},
						       {"P5", {{"preset", "p5"}, {"multipass", "qres"}}},
						       {"P6", {{"preset", "p6"}, {"multipass", "qres"}}},
						       {"P7", {{"preset", "p7"}, {"multipass", "fullres"}}}};
	return steps;
}

const std::vector<QualityStep> *qualitySteps(obs_encoder_t *encoder)
{
	const std::string_view id = obs_encoder_get_id(encoder);
	if (id.starts_with("obs_nvenc_"))
		return &nvidiaSteps();
	if (id.ends_with("_texture_amf"))
		return &amdSteps(obs_encoder_get_codec(encoder));
	return nullptr;
}

// The step that is closest to what the user set in OBS, without going above it.
int configuredStep(obs_encoder_t *encoder, const std::vector<QualityStep> &steps)
{
	OBSDataAutoRelease settings = obs_encoder_get_settings(encoder);
	std::string preset = obs_data_get_string(settings, "preset");
	const auto known = [&] {
		return std::any_of(steps.begin(), steps.end(),
				   [&](const QualityStep &step) { return step.settings.front().second == preset; });
	};
	if (isNvenc(encoder)) {
		// p2 is the only one without a step.
		if (!known() && preset != "p2")
			preset = "p5";
	} else if (!known()) {
		preset = "balanced"; // what OBS takes as well
	}
	int found = 0;
	for (size_t i = 0; i < steps.size(); ++i) {
		const std::string &name = steps[i].settings.front().second;
		if (name == preset || (isNvenc(encoder) && name <= preset))
			found = static_cast<int>(i);
	}
	return found;
}

// Keeps the encoder at the best step the graphics card can manage.
class QualityLoop {
public:
	QualityLoop(obs_encoder_t *encoder, const std::vector<QualityStep> &steps)
		: encoder(encoder),
		  steps(steps),
		  start(configuredStep(encoder, steps)),
		  control(static_cast<int>(steps.size()), start)
	{
	}
	~QualityLoop()
	{
		// For a stream that goes on without this: back to what the user chose.
		const HandoverStatus now = handoverStatus(encoder);
		if (now.ready && now.step >= 0 && now.step != start)
			requestHandover(encoder, start, steps[start].settings);
		else if (now.pending)
			withdrawHandover(encoder);
	}

	void update(double time)
	{
		const HandoverStatus now = handoverStatus(encoder);
		if (!now.ready)
			return;
		const int inUse = now.step >= 0 ? now.step : start;
		name = steps[inUse].name;
		if (now.rejected >= 0 && now.rejected == control.current() && !now.pending) {
			LOG(LOG_INFO, "Encoder quality '%s' is not possible in this stream", steps[now.rejected].name);
			control.reject(now.rejected, inUse);
		}
		const uint64_t late = video_output_get_skipped_frames(obs_get_video()) + obs_get_lagged_frames();
		const int before = control.current();
		const auto step = control.update({time, now.callShare, now.waitingFrames, late, before != inUse, now.changes});
		if (step)
			LOG(LOG_INFO, "Encoder quality '%s' -> '%s' (load %.0f %%, %.1f frames inside, %llu late frames)",
			    steps[before].name, steps[*step].name, now.callShare * 100, now.waitingFrames,
			    static_cast<unsigned long long>(late));
		if (control.current() == inUse) {
			if (now.pending)
				withdrawHandover(encoder);
		} else if (!now.pending || asked != control.current()) {
			// Also after an interrupted handover or a reconnect.
			asked = control.current();
			requestHandover(encoder, asked, steps[asked].settings);
		}
	}

	const char *name = "";

private:
	obs_encoder_t *const encoder;
	const std::vector<QualityStep> &steps;
	const int start;
	QualityControl control;
	int asked = -1;
};

struct Job {
	OBSOutput output;
	OBSEncoder encoder;
	int configured = 0;     // from the settings of OBS
	int maximumSetting = 0; // from our settings, 0 = automatic
	int serviceMaximum = 0; // 0 = none
	int audio = 0;
	bool adaptBitrate = false;
	bool adaptQuality = false;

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

// Follows the connection.
class BitrateLoop {
public:
	explicit BitrateLoop(const Job &job) : job(job), control(job.limits(job.configured))
	{
		applyBitrate(job.encoder, control.current());
	}
	~BitrateLoop()
	{
		// The encoder keeps its settings, and the next stream starts with them.
		applyBitrate(job.encoder, job.configured);
	}

	void reconnected() { control.reconnected(); }
	void update(double time)
	{
		// OBS applies its own value again when the user saves the settings.
		if (const int bitrate = intSetting(job.encoder, kBitrate); bitrate != control.current()) {
			LOG(LOG_INFO, "The bitrate was set to %d kbit/s in OBS", bitrate);
			job.configured = bitrate;
			control = BitrateControl(job.limits(std::min(bitrate, control.current())));
			applyBitrate(job.encoder, control.current());
		}
		const double congestion = obs_output_get_congestion(job.output);
		const int before = control.current();
		if (const auto bitrate = control.update({time, congestion, obs_output_get_total_bytes(job.output)})) {
			applyBitrate(job.encoder, *bitrate);
			LOG(LOG_INFO, "Bitrate %d -> %d kbit/s (congestion %.2f)", before, *bitrate, congestion);
		}
	}
	int current() const { return control.current(); }
	int maximum() const { return job.limits(0).maximum; }

private:
	Job job;
	BitrateControl control;
};

void run(Job job)
{
	std::optional<BitrateLoop> bitrate;
	std::optional<QualityLoop> quality;
	if (job.adaptBitrate)
		bitrate.emplace(job);
	if (job.adaptQuality)
		quality.emplace(job.encoder, *qualitySteps(job.encoder));

	bool reconnecting = false;
	const auto start = Clock::now();
	auto next = start;
	std::unique_lock lock(mutex);
	for (;;) {
		next += kInterval;
		if (wake.wait_until(lock, next, [] { return stopping; }))
			break;
		// Nothing is sent now, which must not look like a good connection.
		if (obs_output_reconnecting(job.output)) {
			reconnecting = true;
			continue;
		}
		if (std::exchange(reconnecting, false) && bitrate)
			bitrate->reconnected();
		lock.unlock();
		const double time = std::chrono::duration<double>(Clock::now() - start).count();
		if (bitrate)
			bitrate->update(time);
		if (quality)
			quality->update(time);
		const int dropped = obs_output_get_frames_dropped(job.output);
		lock.lock();
		if (stopping)
			break;
		if (bitrate) {
			status.bitrate = bitrate->current();
			status.maximum = bitrate->maximum();
		}
		if (quality)
			status.quality = quality->name;
		status.dropped = dropped;
	}
}

} // namespace

void prepareStreamTuner()
{
	const Settings settings = loadSettings();
	OBSOutputAutoRelease output = obs_frontend_get_streaming_output();
	obs_encoder_t *const encoder = output ? obs_output_get_video_encoder(output) : nullptr;
	if (settings.adaptQuality && encoder && qualitySteps(encoder) && !installHandover(encoder))
		LOG(LOG_INFO, "The encoder quality cannot be adapted in this stream");
	if (!settings.adaptBitrate)
		return;

	// "Lookahead causes playback issues when bitrate changes mid-stream" (OBS,
	// which switches it off for its own control as well).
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
	if (!output)
		return;
	obs_encoder_t *const encoder = obs_output_get_video_encoder(output);
	const char *const problem = settings.adaptBitrate ? findProblem(output, encoder) : nullptr;
	if (problem)
		LOG(LOG_INFO, "The bitrate of this stream is not adapted: %s", problem);
	const bool qualityPossible = settings.adaptQuality && encoder && !obs_output_get_video_encoder2(output, 1) &&
				     qualitySteps(encoder);
	const bool qualityReady = qualityPossible && handoverStatus(encoder).ready;

	Job job;
	job.adaptBitrate = settings.adaptBitrate && !problem;
	job.adaptQuality = qualityReady;
	if (!job.adaptBitrate && !job.adaptQuality) {
		std::lock_guard lock(mutex);
		status.problem = problem;
		status.qualityLater = qualityPossible && !qualityReady;
		return;
	}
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
	if (job.adaptBitrate)
		LOG(LOG_INFO, "Adapting the bitrate of '%s': start %d, at most %d, at least %d kbit/s",
		    obs_encoder_get_id(encoder), limits.start, limits.maximum, limits.minimum);
	OBSOutputAutoRelease recording = obs_frontend_get_recording_output();
	if (recording && obs_output_get_video_encoder(recording) == encoder)
		LOG(LOG_INFO, "Recordings use the encoder of the stream, so their quality changes as well");
	stopping = false;
	status = {};
	status.running = job.adaptBitrate;
	status.bitrate = limits.start;
	status.maximum = limits.maximum;
	status.problem = problem;
	status.qualityLater = qualityPossible && !qualityReady;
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
