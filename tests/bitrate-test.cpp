// SPDX-License-Identifier: GPL-2.0-or-later
// Runs BitrateControl against simulated upload connections.
#include "bitrate-control.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <functional>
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

constexpr double kStep = 0.1;
constexpr double kDropSeconds = 0.7; // OBS drops frames when this much video is waiting
constexpr int kAudio = 160;

struct Outcome {
	double droppedSeconds = 0; // time in which OBS would drop frames
	double average = 0;        // kbit/s that reached the platform
	int changes = 0;
	int lowered = 0;
	int lowest = 1 << 30;
	int final = 0;
	double reachedMaximum = -1;
};

using Capacity = std::function<double(double)>; // kbit/s at a time

// Like OBS: frames wait in a queue, its playing time is the congestion, and the
// counter of sent bytes only moves when a whole frame is out.
static Outcome run(const char *name, int start, int maximum, double seconds, const Capacity &capacity,
		   bool adapt = true, double keyframeKbit = 1000)
{
	constexpr double kFrame = 1 / 60.0;
	constexpr int kKeyframeEvery = 120;
	constexpr double kSocketBuffer = 64 * 8; // kbit, invisible to OBS
	BitrateControl control({start, 500, maximum, kAudio});
	Outcome outcome;
	std::deque<double> waiting;
	double inSocket = 0, arrived = 0, sent = 0, current = 0, nextSample = 0;
	int bitrate = control.current();
	for (int frame = 0; frame * kFrame < seconds; ++frame) {
		const double time = frame * kFrame;
		const double group = bitrate * kKeyframeEvery * kFrame;
		const double keyframe = std::min(keyframeKbit, group * 0.5);
		const double size = (frame % kKeyframeEvery == 0 ? keyframe : (group - keyframe) / (kKeyframeEvery - 1)) +
				    kAudio * kFrame;
		if (static_cast<double>(waiting.size()) * kFrame > kDropSeconds)
			outcome.droppedSeconds += kFrame;
		else
			waiting.push_back(size);

		const double out = std::min(inSocket, capacity(time) * kFrame);
		inSocket -= out;
		arrived += out;
		while (!waiting.empty() && inSocket < kSocketBuffer) {
			const double part = std::min(waiting.front() - current, kSocketBuffer - inSocket);
			inSocket += part;
			current += part;
			if (waiting.front() - current > 1e-9)
				break;
			sent += waiting.front();
			waiting.pop_front();
			current = 0;
		}
		if (time < nextSample)
			continue;
		nextSample += kStep;
		// OBS reports nothing for less than five packets.
		const double congestion =
			waiting.size() < 3 ? 0 : static_cast<double>(waiting.size()) * kFrame / kDropSeconds;
		const auto next =
			control.update({time, std::min(1.0, congestion), static_cast<uint64_t>(sent * 1000 / 8)});
		if (next && adapt) {
			++outcome.changes;
			outcome.lowered += *next < bitrate;
			bitrate = *next;
			outcome.lowest = std::min(outcome.lowest, bitrate);
		}
		if (bitrate == maximum && outcome.reachedMaximum < 0)
			outcome.reachedMaximum = time;
	}
	outcome.average = arrived / seconds;
	outcome.final = bitrate;
	std::printf("%-34s %-8s avg %5.0f  dropping %5.1f s  changes %3d (down %2d)  final %d\n", name,
		    adapt ? "adaptive" : "fixed", outcome.average, outcome.droppedSeconds, outcome.changes, outcome.lowered,
		    outcome.final);
	return outcome;
}

int main()
{
	const auto good = [](double) { return 20000.0; };
	Outcome o = run("good connection at the limit", 6000, 6000, 600, good);
	CHECK(o.changes == 0);

	o = run("good connection, starting low", 3500, 6000, 600, good);
	CHECK(o.final == 6000 && o.lowered == 0 && o.reachedMaximum < 60);

	// Large keyframes must not look like a bad connection.
	for (const double link : {6800.0, 8000.0, 10000.0}) {
		for (const double keyframe : {1500.0, 2100.0, 3000.0}) {
			char name[64];
			std::snprintf(name, sizeof(name), "keyframes of %.0f KB on %.0f", keyframe / 8, link);
			const Outcome fixed = run(name, 6000, 6000, 300, [&](double) { return link; }, false, keyframe);
			o = run(name, 6000, 6000, 300, [&](double) { return link; }, true, keyframe);
			CHECK(fixed.droppedSeconds > 0 || o.average > 5600);
		}
	}

	// Upload collapses for a minute and comes back.
	const auto collapse = [](double t) { return t > 60 && t < 120 ? 2500.0 : 9000.0; };
	run("collapse to 2500 for a minute", 6000, 6000, 400, collapse, false);
	o = run("collapse to 2500 for a minute", 6000, 6000, 400, collapse);
	CHECK(o.droppedSeconds < 0.5 && o.final == 6000 && o.lowest >= 1500);

	// Never enough for the wanted bitrate: must not run into the wall all the time.
	const auto slow = [](double) { return 4000.0; };
	run("always only 4000", 6000, 6000, 1800, slow, false);
	o = run("always only 4000", 6000, 6000, 1800, slow);
	CHECK(o.droppedSeconds < 5 && o.average > 3400 && o.lowered <= 30);

	// Nothing goes out for two seconds.
	const auto stall = [](double t) { return t > 60 && t < 62 ? 0.0 : 9000.0; };
	o = run("two second stall", 6000, 6000, 300, stall);
	CHECK(o.final == 6000 && o.lowest >= 500);

	// Slow swings, as in the evening on a shared cable segment.
	const auto swings = [](double t) { return 4500 + 2500 * std::sin(t / 45); };
	run("slow swings 2000 to 7000", 6000, 6000, 1800, swings, false);
	o = run("slow swings 2000 to 7000", 6000, 6000, 1800, swings);
	CHECK(o.droppedSeconds < 2);

	// A new random capacity every few seconds, the worst case.
	std::mt19937 random(7);
	std::vector<double> levels(2000);
	for (double &level : levels)
		level = std::uniform_real_distribution(2500.0, 8000.0)(random);
	const auto erratic = [&](double t) { return levels[static_cast<size_t>(t / 5)]; };
	const Outcome fixed = run("random 2500 to 8000 every 5 s", 6000, 6000, 1800, erratic, false);
	o = run("random 2500 to 8000 every 5 s", 6000, 6000, 1800, erratic);
	CHECK(o.droppedSeconds < fixed.droppedSeconds / 20);

	// Too slow even for the minimum: stays there and does not go below.
	o = run("only 400", 6000, 6000, 120, [](double) { return 400.0; });
	CHECK(o.lowest == 500);

	if (failures == 0)
		std::printf("all tests passed\n");
	return failures == 0 ? 0 : 1;
}
