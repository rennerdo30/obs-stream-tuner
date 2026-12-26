// SPDX-License-Identifier: GPL-2.0-or-later
// Brings one audio source to a wanted loudness. Knows nothing about OBS, so the
// tests can run it on generated sound.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>

// Loudness as people hear it, after ITU-R BS.1770 (LUFS), of the last 0.4 s.
class LoudnessMeter {
public:
	static constexpr size_t kMaxChannels = 8;
	static constexpr double kSilence = -100;

	explicit LoudnessMeter(double sampleRate);
	// Returns true when a new value is ready, ten times a second.
	bool add(const float *const *channels, size_t channelCount, size_t frame);
	double loudness() const { return current; }

private:
	struct Biquad {
		double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
	};
	struct State {
		double z1 = 0, z2 = 0;
	};
	static double filter(const Biquad &f, State &s, double x);

	Biquad shelf, highPass;
	std::array<std::array<State, 2>, kMaxChannels> states{};
	std::array<double, 4> blocks{}; // energy of the last four tenths of a second
	size_t block = 0;
	double energy = 0;
	size_t blockFrames, framesInBlock = 0;
	double current = kSilence;
};

class Leveler {
public:
	struct Settings {
		double target = -20;       // LUFS
		double maximumBoost = 20;  // dB
		double maximumCut = 30;    // dB
		double absoluteGate = -55; // LUFS, below it is background noise or a pause
		bool speechOnly = false;   // ignore steady noise, such as a fan next to a microphone
	};

	Leveler(double sampleRate, const Settings &settings);
	void change(const Settings &changed) { settings = changed; }
	// Continues with a gain from before, so that a start is not too quiet or loud.
	void startWith(double gain) { levelGain = gain; }

	// Works in place. Channels may be null.
	void process(float *const *channels, size_t channelCount, size_t frames);

	double loudness() const { return meter.loudness(); } // before leveling
	double gain() const { return levelGain; }            // dB, without peaks
	bool active() const { return isActive; }             // there is more than background noise

private:
	void updateGain();
	bool counts(double now); // says something about how loud this source is
	double usualLoudness() const;

	double sampleRate;
	Settings settings;
	LoudnessMeter meter;
	std::deque<double> heard;  // LUFS every tenth of a second, only what counts
	std::deque<double> recent; // the same with everything audible
	int heardSinceRestart = 0;
	int silentBlocks = 0, audibleBlocks = 0, ignoredBlocks = 0;
	double levelGain = 0, loudCut = 0; // dB
	double appliedGain = 1, wantedGain = 1; // factors
	double limiter = 1;
	bool isActive = false;
};
