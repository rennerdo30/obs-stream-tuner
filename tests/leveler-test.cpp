// SPDX-License-Identifier: GPL-2.0-or-later
#include "leveler.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <numbers>
#include <random>
#include <vector>

static int failures = 0;

#define CHECK(condition)                                                          \
	do {                                                                      \
		if (!(condition)) {                                               \
			std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
			++failures;                                               \
		}                                                                 \
	} while (0)

constexpr double kRate = 48000;
constexpr size_t kChunk = 480;

// Loudness of the output over time, one value per tenth of a second.
struct Run {
	std::vector<double> out, gain;
	double peak = 0;
	double at(double seconds) const { return out[static_cast<size_t>(seconds * 10)]; }
	double gainAt(double seconds) const { return gain[static_cast<size_t>(seconds * 10)]; }
};

using Level = std::function<double(double)>; // dBFS of noise at a time

static Run run(const Leveler::Settings &settings, double seconds, const Level &level)
{
	Leveler leveler(kRate, settings);
	LoudnessMeter meter(kRate);
	std::mt19937 random(3);
	std::normal_distribution<float> noise(0, 1);
	std::vector<float> left(kChunk), right(kChunk);
	float *const channels[] = {left.data(), right.data()};
	Run result;
	for (size_t frame = 0; static_cast<double>(frame) < seconds * kRate; frame += kChunk) {
		const double time = static_cast<double>(frame) / kRate;
		const auto amplitude = static_cast<float>(std::pow(10.0, level(time) / 20));
		for (size_t i = 0; i < kChunk; ++i) {
			left[i] = std::clamp(noise(random) * amplitude, -1.f, 1.f);
			right[i] = std::clamp(noise(random) * amplitude, -1.f, 1.f);
		}
		leveler.process(channels, 2, kChunk);
		for (size_t i = 0; i < kChunk; ++i) {
			result.peak = std::max({result.peak, std::abs(double(left[i])), std::abs(double(right[i]))});
			if (meter.add(channels, 2, i)) {
				result.out.push_back(meter.loudness());
				result.gain.push_back(leveler.gain());
			}
		}
	}
	return result;
}

static void testMeter()
{
	// The reference of the standard: a full scale 997 Hz sine in one channel is -3.01 LUFS.
	LoudnessMeter meter(kRate);
	std::vector<float> sine(static_cast<size_t>(kRate));
	for (size_t i = 0; i < sine.size(); ++i)
		sine[i] = static_cast<float>(std::sin(2 * std::numbers::pi * 997 * static_cast<double>(i) / kRate));
	const float *const channels[] = {sine.data()};
	for (size_t i = 0; i < sine.size(); ++i)
		meter.add(channels, 1, i);
	std::printf("reference sine: %.2f LUFS (should be -3.01)\n", meter.loudness());
	CHECK(std::abs(meter.loudness() + 3.01) < 0.05);
}

int main()
{
	testMeter();
	const Leveler::Settings game{-26, 20, 30};

	// Whatever game starts, the result is the same.
	for (const double level : {-50.0, -40.0, -30.0, -20.0, -8.0}) {
		const Run r = run(game, 20, [&](double) { return level; });
		std::printf("game at %3.0f dBFS: after 2 s %.1f, 5 s %.1f, 15 s %.1f LUFS, peak %.2f\n", level, r.at(2),
			    r.at(5), r.at(15), r.peak);
		if (level > -45)
			CHECK(std::abs(r.at(15) + 26) < 1.5);
		CHECK(r.peak <= 0.8);
	}

	// A quiet game, then a loud one.
	Run r = run(game, 40, [](double t) { return t < 20 ? -45.0 : -12.0; });
	std::printf("switch to a game 33 dB louder: at once %.1f, 1 s %.1f, 3 s %.1f, 10 s %.1f LUFS\n", r.at(20.3),
		    r.at(21), r.at(23), r.at(30));
	CHECK(r.at(21) < -16 && std::abs(r.at(30) + 26) < 2);

	// Silence is not pulled up, and the level is right again directly after it.
	r = run(game, 60, [](double t) { return t > 20 && t < 50 ? -75.0 : -30.0; });
	std::printf("30 s of silence: gain before %.1f, during %.1f, after %.1f dB\n", r.gainAt(19), r.gainAt(49),
		    r.gainAt(51));
	CHECK(std::abs(r.gainAt(49) - r.gainAt(19)) < 1);

	// A calm scene of a few seconds stays calmer than the action around it.
	r = run(game, 40, [](double t) { return t > 20 && t < 25 ? -42.0 : -30.0; });
	std::printf("calm scene, 12 dB quieter: %.1f instead of %.1f LUFS\n", r.at(24.5), r.at(19));
	CHECK(r.at(24.5) < r.at(19) - 6);

	// An explosion 15 dB above the rest is held back, but still louder.
	r = run(game, 30, [](double t) { return t > 20 && t < 20.6 ? -15.0 : -30.0; });
	const double explosion = *std::max_element(r.out.begin() + 200, r.out.begin() + 212);
	std::printf("explosion: %.1f LUFS, the rest %.1f\n", explosion, r.at(19));
	CHECK(explosion > r.at(19) + 3 && explosion < r.at(19) + 13);

	// A loud game, a pause at the desktop, then a much quieter game.
	r = run(game, 90, [](double t) { return t < 30 ? -10.0 : t < 36 ? -90.0 : -40.0; });
	std::printf("switch to a game 30 dB quieter: after 2 s %.1f, 5 s %.1f, 10 s %.1f LUFS\n", r.at(38), r.at(41),
		    r.at(46));
	CHECK(std::abs(r.at(46) + 26) < 2);
	// The same without a pause.
	r = run(game, 90, [](double t) { return t < 30 ? -10.0 : -40.0; });
	std::printf("the same without a pause: after 10 s %.1f, 30 s %.1f LUFS\n", r.at(40), r.at(60));
	CHECK(std::abs(r.at(60) + 26) < 2);
	// The first second is a loud logo.
	r = run(game, 60, [](double t) { return t < 1 ? -8.0 : -35.0; });
	std::printf("loud logo first: after 10 s %.1f, 25 s %.1f LUFS\n", r.at(11), r.at(26));
	CHECK(std::abs(r.at(26) + 26) < 2);

	// Microphone: sentences with pauses, next to a fan.
	const Leveler::Settings microphone{-16, 24, 30, -48, true};
	const auto speech = [](double t) { return std::fmod(t, 0.8) < 0.55 ? -32.0 : -46.0; };
	r = run(microphone, 30, [](double) { return -44.0; });
	std::printf("only a fan: gain %.1f dB\n", r.gainAt(29));
	CHECK(std::abs(r.gainAt(29)) < 1);
	r = run(microphone, 120, [&](double t) { return t > 20 && t < 80 ? -46.0 : speech(t); });
	std::printf("speech %.1f dB, after a minute of only the fan %.1f dB, speaking again %.1f dB\n", r.gainAt(19),
		    r.gainAt(79), r.gainAt(85));
	CHECK(r.gainAt(19) > 10 && std::abs(r.gainAt(79) - r.gainAt(19)) < 2 && std::abs(r.gainAt(85) - r.gainAt(19)) < 2);

	if (failures == 0)
		std::printf("all tests passed\n");
	return failures == 0 ? 0 : 1;
}
