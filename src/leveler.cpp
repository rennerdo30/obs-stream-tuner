// SPDX-License-Identifier: GPL-2.0-or-later
#include "leveler.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

constexpr double kBlockSeconds = 0.1;
constexpr double kNothing = 1e-15;
constexpr double kLoudnessOffset = -0.691; // BS.1770

// "How loud is this" is the loud part of the last 20 seconds. Calm scenes and
// pauses in between do not change it.
constexpr size_t kHeardBlocks = 200;
constexpr size_t kEnoughBlocks = 5;
constexpr double kLoudPart = 0.75;     // the loudest quarter sets the reference,
constexpr double kLoudPartRange = 10;  // everything down to 10 dB below it counts
constexpr size_t kSuddenBlocks = 20;   // much louder for two seconds: act before the 20 s are over
constexpr double kSuddenMargin = 4;    // dB

// After a silence something else may be playing, for example another game.
constexpr int kNewSoundAfterBlocks = 50;
constexpr int kNewSoundBlocks = 50; // gets its level quickly

// Speech goes up and down all the time, unlike a fan or hiss.
constexpr size_t kSpeechBlocks = 30;
constexpr size_t kSpeechEnoughBlocks = 8;
constexpr int kMeterBlocks = 4; // until the meter has seen only the new sound
constexpr double kSpeechRange = 3.5;          // dB, a fan stays below 1
constexpr double kSpeechBelowUsual = 12;      // dB, quieter is more likely the room
constexpr int kSpeechReallyQuieterBlocks = 200;

constexpr double kUpPerSecond = 5; // dB
constexpr double kUpPerSecondNew = 8;
constexpr double kDownPerSecond = 20;

// A sudden loud moment may stand out by this much, the rest is held back.
constexpr double kLoudMoment = 6; // dB
constexpr double kLoudCutShare = 0.75;
constexpr double kLoudReleasePerSecond = 8; // dB

constexpr double kCeiling = 0.79; // -2 dBFS
constexpr double kLimiterReleaseSeconds = 0.15;
constexpr double kGainSmoothSeconds = 0.05;

double toEnergy(double lufs)
{
	return std::pow(10.0, (lufs - kLoudnessOffset) / 10);
}

double toLufs(double energy)
{
	return energy > 0 ? std::max(LoudnessMeter::kSilence, kLoudnessOffset + 10 * std::log10(energy))
			  : LoudnessMeter::kSilence;
}

double toFactor(double db)
{
	return std::pow(10.0, db / 20);
}

double approach(double value, double goal, double up, double down)
{
	return goal > value ? std::min(goal, value + up) : std::max(goal, value - down);
}

} // namespace

// The two filters of BS.1770, calculated for any sample rate.
LoudnessMeter::LoudnessMeter(double sampleRate) : blockFrames(static_cast<size_t>(sampleRate * kBlockSeconds))
{
	{
		constexpr double frequency = 1681.974450955533, gain = 3.999843853973347, q = 0.7071752369554196;
		const double k = std::tan(std::numbers::pi * frequency / sampleRate);
		const double vh = std::pow(10.0, gain / 20), vb = std::pow(vh, 0.4996667741545416);
		const double a0 = 1 + k / q + k * k;
		shelf = {(vh + vb * k / q + k * k) / a0, 2 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0,
			 2 * (k * k - 1) / a0, (1 - k / q + k * k) / a0};
	}
	{
		constexpr double frequency = 38.13547087602444, q = 0.5003270373238773;
		const double k = std::tan(std::numbers::pi * frequency / sampleRate);
		const double a0 = 1 + k / q + k * k;
		highPass = {1, -2, 1, 2 * (k * k - 1) / a0, (1 - k / q + k * k) / a0};
	}
}

double LoudnessMeter::filter(const Biquad &f, State &s, double x)
{
	const double y = f.b0 * x + s.z1;
	s.z1 = f.b1 * x - f.a1 * y + s.z2;
	s.z2 = f.b2 * x - f.a2 * y;
	return y;
}

bool LoudnessMeter::add(const float *const *channels, size_t channelCount, size_t frame)
{
	for (size_t c = 0; c < std::min(channelCount, kMaxChannels); ++c) {
		if (!channels[c])
			continue;
		const double input = channels[c][frame];
		const double y = filter(highPass, states[c][1],
					filter(shelf, states[c][0], std::isfinite(input) ? input : 0));
		energy += y * y;
	}
	if (++framesInBlock < blockFrames)
		return false;
	blocks[block] = energy / static_cast<double>(blockFrames);
	block = (block + 1) % blocks.size();
	energy = 0;
	framesInBlock = 0;
	// In digital silence the filters would go on with tiny numbers, which are slow
	// on some processors.
	for (auto &channel : states) {
		for (State &state : channel) {
			if (std::abs(state.z1) + std::abs(state.z2) < kNothing)
				state = {};
		}
	}
	double sum = 0;
	for (const double b : blocks)
		sum += b;
	current = toLufs(sum / static_cast<double>(blocks.size()));
	return true;
}

Leveler::Leveler(double sampleRate, const Settings &settings)
	: sampleRate(sampleRate),
	  settings(settings),
	  meter(sampleRate)
{
}

bool Leveler::counts(double now)
{
	if (now <= settings.absoluteGate) {
		if (++silentBlocks == kNewSoundAfterBlocks && !settings.speechOnly) {
			heard.clear();
			heardSinceRestart = 0;
		}
		audibleBlocks = 0;
		return false;
	}
	silentBlocks = 0;
	if (!settings.speechOnly)
		return true;

	if (++audibleBlocks <= kMeterBlocks)
		return false;
	recent.push_back(now);
	if (recent.size() > kSpeechBlocks)
		recent.pop_front();
	const auto [quietest, loudest] = std::minmax_element(recent.begin(), recent.end());
	if (recent.size() < kSpeechEnoughBlocks || *loudest - *quietest < kSpeechRange)
		return false;
	if (heard.size() >= kEnoughBlocks && now < usualLoudness() - kSpeechBelowUsual) {
		// Unless it stays like that: then the microphone was turned down.
		if (++ignoredBlocks < kSpeechReallyQuieterBlocks)
			return false;
		heard.clear();
		heardSinceRestart = 0;
	}
	ignoredBlocks = 0;
	return true;
}

double Leveler::usualLoudness() const
{
	std::vector<double> sorted(heard.begin(), heard.end());
	const auto reference = sorted.begin() + static_cast<std::ptrdiff_t>(static_cast<double>(sorted.size() - 1) * kLoudPart);
	std::nth_element(sorted.begin(), reference, sorted.end());
	const double limit = *reference - kLoudPartRange;
	double sum = 0;
	size_t count = 0;
	for (const double loudness : heard) {
		if (loudness >= limit) {
			sum += toEnergy(loudness);
			++count;
		}
	}
	double usual = toLufs(sum / static_cast<double>(count));
	if (heard.size() > kSuddenBlocks) {
		sum = 0;
		for (size_t i = heard.size() - kSuddenBlocks; i < heard.size(); ++i)
			sum += toEnergy(heard[i]);
		usual = std::max(usual, toLufs(sum / static_cast<double>(kSuddenBlocks)) - kSuddenMargin);
	}
	return usual;
}

void Leveler::updateGain()
{
	const double now = meter.loudness();
	isActive = counts(now);
	if (isActive) {
		heard.push_back(now);
		++heardSinceRestart;
		if (heard.size() > kHeardBlocks)
			heard.pop_front();
	}
	if (isActive && heard.size() >= kEnoughBlocks) {
		const double wanted =
			std::clamp(settings.target - usualLoudness(), -settings.maximumCut, settings.maximumBoost);
		const double up = heardSinceRestart < kNewSoundBlocks ? kUpPerSecondNew : kUpPerSecond;
		levelGain = approach(levelGain, wanted, up * kBlockSeconds, kDownPerSecond * kBlockSeconds);
	}

	const double over = now + levelGain - (settings.target + kLoudMoment);
	loudCut = std::max(over > 0 ? over * kLoudCutShare : 0, loudCut - kLoudReleasePerSecond * kBlockSeconds);
	wantedGain = toFactor(levelGain - loudCut);
}

void Leveler::process(float *const *channels, size_t channelCount, size_t frames)
{
	const double smooth = 1 - std::exp(-1 / (kGainSmoothSeconds * sampleRate));
	const double release = 1 - std::exp(-1 / (kLimiterReleaseSeconds * sampleRate));
	for (size_t i = 0; i < frames; ++i) {
		if (meter.add(channels, channelCount, i))
			updateGain();
		appliedGain += (wantedGain - appliedGain) * smooth;

		double peak = 0;
		for (size_t c = 0; c < channelCount; ++c) {
			if (channels[c] && !std::isfinite(channels[c][i]))
				channels[c][i] = 0;
			if (channels[c])
				peak = std::max(peak, std::abs(channels[c][i] * appliedGain));
		}
		limiter += (1 - limiter) * release;
		if (peak * limiter > kCeiling)
			limiter = kCeiling / peak;
		const auto factor = static_cast<float>(appliedGain * limiter);
		for (size_t c = 0; c < channelCount; ++c) {
			if (channels[c])
				channels[c][i] *= factor;
		}
	}
}
