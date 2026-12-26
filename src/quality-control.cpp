// SPDX-License-Identifier: GPL-2.0-or-later
#include "quality-control.hpp"

#include <algorithm>

namespace {

constexpr double kHistorySeconds = 5;
constexpr double kWindowSeconds = 1;
constexpr uint64_t kLateFrames = 3; // within the window
constexpr double kBusyShare = 0.85;
constexpr double kFreeShare = 0.6;

// More frames inside the encoder than usual, and still getting more. After a
// short hiccup the number just stays higher, which is no problem.
constexpr double kPiledUpFrames = 3;
constexpr double kStillGrowing = 0.5;
constexpr double kSteady = 0.5;

constexpr double kIgnoreAfterChangeSeconds = 1.5;
constexpr double kSettleSeconds = 4;
constexpr double kRaiseWaitSeconds = 20;
constexpr double kRaiseFailedWithinSeconds = 40;
constexpr double kRetryWaitSeconds = 60;
constexpr double kRetryWaitMaximumSeconds = 900;

// If a lower step does not make fewer frames late, they have another reason, and
// the quality would be given up for nothing. All steps together have to remove
// at least a third.
constexpr double kStepHelped = 0.9;
constexpr double kAllHelped = 0.67;
constexpr double kRateSeconds = 2;
constexpr double kHeavyRate = 10; // late frames per second: two steps at once
constexpr double kIgnoreLateSeconds = 300;

} // namespace

QualityControl::QualityControl(int steps, int start)
	: possible(static_cast<size_t>(steps), true),
	  step(std::clamp(start, 0, steps - 1)),
	  retryWait(kRetryWaitSeconds)
{
}

std::optional<int> QualityControl::next(int direction) const
{
	for (int candidate = step + direction; candidate >= 0 && candidate < static_cast<int>(possible.size());
	     candidate += direction) {
		if (possible[static_cast<size_t>(candidate)])
			return candidate;
	}
	return std::nullopt;
}

void QualityControl::reject(int rejected, int inUse)
{
	if (rejected >= 0 && rejected < static_cast<int>(possible.size()))
		possible[static_cast<size_t>(rejected)] = false;
	step = inUse;
	raisedAt = changedAt = -1;
}

void QualityControl::remember(const Sample &sample)
{
	history.push_back(sample);
	while (sample.time - history.front().time > kHistorySeconds)
		history.pop_front();
	if (sample.time - history.front().time < kHistorySeconds * 0.9)
		return;
	const auto [least, most] = std::minmax_element(history.begin(), history.end(), [](const Sample &a, const Sample &b) {
		return a.waitingFrames < b.waitingFrames;
	});
	if (most->waitingFrames - least->waitingFrames < kSteady)
		usualWaiting = sample.waitingFrames;
}

double QualityControl::lateRate(double seconds) const
{
	const Sample &last = history.back();
	const auto first = std::find_if(history.begin(), history.end(),
					[&](const Sample &s) { return last.time - s.time <= seconds; });
	const double passed = last.time - first->time;
	return passed > 0 ? static_cast<double>(last.lateFrames - first->lateFrames) / passed : 0;
}

bool QualityControl::inTrouble(const Sample &sample)
{
	const auto start = std::find_if(history.begin(), history.end(), [&](const Sample &s) {
		return sample.time - s.time <= kWindowSeconds;
	});
	if (sample.time >= ignoreLateUntil && sample.lateFrames >= start->lateFrames + kLateFrames)
		return true;
	if (sample.time - start->time < kWindowSeconds / 2)
		return false;
	const bool busy = std::all_of(start, history.end(), [](const Sample &s) { return s.callShare > kBusyShare; });
	const bool piledUp = usualWaiting >= 0 && sample.waitingFrames > usualWaiting + kPiledUpFrames &&
			     sample.waitingFrames > start->waitingFrames + kStillGrowing;
	return busy || piledUp;
}

std::optional<int> QualityControl::lower(const Sample &sample)
{
	const double rate = lateRate(kRateSeconds);
	auto lowerStep = next(-1);
	if (loweredFrom >= 0 && step < loweredFrom && rateBefore > 0 &&
	    (rate > rateBefore * kStepHelped || (!lowerStep && rate > rateAtFirst * kAllHelped))) {
		ignoreLateUntil = sample.time + kIgnoreLateSeconds;
		step = loweredFrom;
		loweredFrom = -1;
		return step;
	}
	if (!lowerStep)
		return std::nullopt;
	if (loweredFrom < 0) {
		loweredFrom = step;
		rateAtFirst = rate;
	}
	rateBefore = rate;
	failedStep = step;
	step = *lowerStep;
	if (rate >= kHeavyRate) {
		lowerStep = next(-1);
		step = lowerStep.value_or(step);
	}
	return step;
}

std::optional<int> QualityControl::update(const Sample &sample)
{
	if (calmSince < 0)
		calmSince = sample.time;
	if (sample.changes != seenChanges) {
		seenChanges = sample.changes;
		history.clear();
		usualWaiting = -1;
		ignoreUntil = sample.time + kIgnoreAfterChangeSeconds;
		changedAt = sample.time;
		if (raisedAt >= 0)
			raisedAt = sample.time;
	}
	if (sample.time < ignoreUntil)
		return std::nullopt;

	remember(sample);
	const bool trouble = inTrouble(sample);
	if (trouble)
		calmSince = sample.time;

	if (sample.pending) {
		// Something started while a step up was waiting for its keyframe.
		if (trouble && raisedAt >= 0) {
			raisedAt = -1;
			step = raisedFrom;
			return step;
		}
		// The trouble may only be building up when the step is chosen.
		if (loweredFrom >= 0) {
			rateBefore = std::max(rateBefore, lateRate(kRateSeconds));
			rateAtFirst = std::max(rateAtFirst, rateBefore);
		}
		return std::nullopt;
	}

	// A failed step up is taken back at once, everything else gets time to work.
	const bool raiseFailed = trouble && raisedAt >= 0 && sample.time - raisedAt < kRaiseFailedWithinSeconds;
	if (!raiseFailed && changedAt >= 0 && sample.time - changedAt < kSettleSeconds)
		return std::nullopt;

	if (trouble) {
		if (raiseFailed)
			retryWait = std::min(retryWait * 2, kRetryWaitMaximumSeconds);
		raisedAt = -1;
		const auto lowered = lower(sample);
		if (lowered)
			changedAt = sample.time;
		return lowered;
	}

	const double calm = sample.time - calmSince;
	if (calm >= kRaiseWaitSeconds)
		loweredFrom = -1;
	const auto higher = next(1);
	if (!higher || sample.callShare > kFreeShare)
		return std::nullopt;
	if (calm < (failedStep >= 0 && *higher >= failedStep ? retryWait : kRaiseWaitSeconds))
		return std::nullopt;
	raisedAt = changedAt = calmSince = sample.time;
	raisedFrom = step;
	step = *higher;
	return step;
}
