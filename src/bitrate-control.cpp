// SPDX-License-Identifier: GPL-2.0-or-later
#include "bitrate-control.hpp"

#include <algorithm>

namespace {

// Congestion 1 means that OBS has 0.7 s of video waiting and drops frames.
constexpr double kCongested = 0.2;
constexpr double kCalm = 0.1;
// A keyframe is many times larger than other frames and looks like congestion
// for a moment, also on a good connection. The difference: the connection still
// carries more than the bitrate.
constexpr double kCongestedForSure = 0.6;
constexpr double kEnoughThroughput = 0.95;
constexpr double kKeyframeSeconds = 1.0;

constexpr double kMeasureSeconds = 0.5; // short, so that a collapse shows at once
constexpr double kStalledSeconds = 1.0; // a single frame does not take that long

// Below the measured throughput, so that the waiting video can be sent as well.
constexpr double kLowerToThroughput = 0.85;
constexpr double kLowerAtLeast = 0.85;
constexpr double kLowerBlindly = 0.6; // nothing could be measured
constexpr double kLowerAgainSeconds = 0.5;

// Every change costs a little quality, so going up takes few and larger steps.
constexpr double kRaiseStep = 0.15;
constexpr double kFastRaiseStep = 0.35; // well below the bitrate that failed
constexpr double kFastRaiseBelow = 0.8;
constexpr int kRaiseMinimum = 200;
constexpr double kRaiseWaitSeconds = 4;
constexpr double kNearFailure = 0.95;
constexpr double kRetryWaitSeconds = 15;
constexpr double kRetryWaitMaximumSeconds = 60;
constexpr double kRaiseFailedWithinSeconds = 15;
constexpr double kBackToProven = 0.9;
constexpr double kProvenSeconds = 10; // a bitrate that failed before works again

constexpr int kRounding = 50;

} // namespace

BitrateControl::BitrateControl(const Limits &limits)
	: limits(limits),
	  bitrate(std::clamp(limits.start, limits.minimum, limits.maximum)),
	  retryWait(kRetryWaitSeconds)
{
}

// OBS counts a frame only when all of it is sent. Measuring from one counted
// frame to another keeps a large one from looking like a standstill.
void BitrateControl::measure(const Sample &sample)
{
	if (!sent.empty() && sample.bytes < sent.back().bytes)
		reconnected(); // the counter starts again with each connection
	if (sent.empty() || sample.bytes > sent.back().bytes)
		sent.push_back(sample);
	while (sent.size() > 2 && sent.back().time - sent[1].time >= kMeasureSeconds)
		sent.pop_front();
}

int BitrateControl::measuredThroughput() const
{
	if (sent.size() < 2 || sent.back().time - sent.front().time < kMeasureSeconds)
		return 0;
	const double kbits = static_cast<double>(sent.back().bytes - sent.front().bytes) * 8 / 1000;
	return std::max(1, static_cast<int>(kbits / (sent.back().time - sent.front().time)) - limits.audio);
}

void BitrateControl::reconnected()
{
	sent.clear();
	lastCalm = calmSince = raisedAt = loweredAt = -1;
}

std::optional<int> BitrateControl::update(const Sample &sample)
{
	measure(sample);
	if (calmSince < 0)
		lastCalm = calmSince = sample.time;
	if (sample.congestion <= kCalm)
		lastCalm = sample.time;
	else if (sample.time - lastCalm > kKeyframeSeconds)
		calmSince = sample.time;

	if (sample.congestion >= kCongested)
		return lower(sample);
	return sample.congestion <= kCalm ? raise(sample.time) : std::nullopt;
}

std::optional<int> BitrateControl::lower(const Sample &sample)
{
	if (loweredAt >= 0 && sample.time - loweredAt < kLowerAgainSeconds)
		return std::nullopt;
	const bool stalled = !sent.empty() && sample.time - sent.back().time >= kStalledSeconds;
	if (!stalled && !sent.empty() && sent.back().time < sample.time)
		return std::nullopt; // in the middle of a frame, the next sample knows more
	const int throughput = stalled ? 0 : measuredThroughput();
	const bool afterLowering = loweredAt > raisedAt;
	// Video from before the last change is larger and takes a while to send. If
	// the connection carries more than the current bitrate, that sorts itself out.
	if (throughput >= bitrate * kEnoughThroughput && (afterLowering || sample.congestion < kCongestedForSure))
		return std::nullopt;

	double target = throughput > 0 ? std::min(throughput * kLowerToThroughput, bitrate * kLowerAtLeast)
				       : bitrate * kLowerBlindly;
	const bool raiseFailed = raisedAt >= 0 && sample.time - raisedAt < kRaiseFailedWithinSeconds;
	if (raiseFailed) // the bitrate before that step worked, and a short measurement can be off
		target = std::max(target, std::min(provenBitrate * kBackToProven, bitrate * kLowerAtLeast));
	const int next = std::max(static_cast<int>(target) / kRounding * kRounding, limits.minimum);
	loweredAt = sample.time;
	if (next >= bitrate)
		return std::nullopt;

	if (raiseFailed)
		retryWait = std::min(retryWait * 2, kRetryWaitMaximumSeconds);
	// Going down in several steps: the first bitrate is the one that failed.
	if (failedBitrate == 0 || raisedAt >= 0 || bitrate > failedBitrate)
		failedBitrate = bitrate;
	raisedAt = -1;
	bitrate = next;
	calmSince = sample.time;
	return bitrate;
}

std::optional<int> BitrateControl::raise(double time)
{
	const double calm = time - calmSince;
	if (failedBitrate > 0 && bitrate >= failedBitrate && time - raisedAt >= kProvenSeconds) {
		failedBitrate = 0;
		retryWait = kRetryWaitSeconds;
	}
	if (bitrate >= limits.maximum)
		return std::nullopt;

	const int fastNext = static_cast<int>(bitrate * (1 + kFastRaiseStep));
	const double share = fastNext < failedBitrate * kFastRaiseBelow ? kFastRaiseStep : kRaiseStep;
	const int step = std::max(static_cast<int>(bitrate * share), kRaiseMinimum);
	const int next = std::min((bitrate + step) / kRounding * kRounding, limits.maximum);
	// Above it the connection got better, and climbing goes on at the normal pace.
	const bool nearFailure = bitrate < failedBitrate && next >= failedBitrate * kNearFailure;
	if (calm < (nearFailure ? retryWait : kRaiseWaitSeconds))
		return std::nullopt;

	provenBitrate = bitrate;
	bitrate = next;
	raisedAt = time;
	calmSince = time;
	return bitrate;
}
