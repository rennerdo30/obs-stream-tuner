// SPDX-License-Identifier: GPL-2.0-or-later
#include "quality-control.hpp"

#include <algorithm>
#include <cstdio>
#include <functional>

static int failures = 0;

#define CHECK(condition)                                                          \
	do {                                                                      \
		if (!(condition)) {                                               \
			std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
			++failures;                                               \
		}                                                                 \
	} while (0)

struct World {
	// Late frames per second at a time with a step.
	std::function<double(double, int)> late = [](double, int) { return 0.0; };
	// Frames inside the encoder.
	std::function<double(double)> waiting = [](double) { return 4.0; };
	int impossible = -1;   // does not fit into the stream
	double keyframe = 2;   // seconds between them
	int lateByChange = 2;  // late frames that a change itself causes
};

struct Outcome {
	int final = 0, asked = 0, highest = 0, lowest = 99;
	double late = 0, firstLowered = -1;
};

static Outcome run(const char *name, int start, double seconds, const World &world)
{
	QualityControl control(6, start);
	Outcome outcome;
	int inUse = start, changes = 0;
	double nextKeyframe = world.keyframe;
	for (double time = 0; time < seconds; time += 0.1) {
		if (time >= nextKeyframe) {
			nextKeyframe += world.keyframe;
			if (control.current() != inUse) {
				if (control.current() == world.impossible) {
					control.reject(world.impossible, inUse);
				} else {
					inUse = control.current();
					++changes;
					outcome.late += world.lateByChange;
				}
			}
		}
		outcome.late += world.late(time, inUse) * 0.1;
		const int before = control.current();
		const auto step = control.update({time, 0.3, world.waiting(time), static_cast<uint64_t>(outcome.late),
						  control.current() != inUse, changes});
		if (step) {
			++outcome.asked;
			if (*step < before && outcome.firstLowered < 0)
				outcome.firstLowered = time;
		}
		outcome.highest = std::max(outcome.highest, inUse);
		outcome.lowest = std::min(outcome.lowest, inUse);
	}
	outcome.final = inUse;
	std::printf("%-44s ends at %d (range %d to %d), asked %3d times, %5.0f late frames\n", name, outcome.final,
		    outcome.lowest, outcome.highest, outcome.asked, outcome.late);
	return outcome;
}

// Late frames whenever the step is higher than the graphics card can manage.
static std::function<double(double, int)> manages(std::function<int(double)> highest)
{
	return [highest](double time, int step) { return step > highest(time) ? 10.0 * (step - highest(time)) : 0.0; };
}

int main()
{
	World world;
	Outcome o = run("plenty of room", 3, 300, world);
	CHECK(o.final == 5 && o.asked == 2);

	world.late = manages([](double t) { return t < 60 ? 5 : 2; });
	o = run("a game starts after a minute", 5, 120, world);
	CHECK(o.firstLowered > 60 && o.firstLowered < 61.5 && o.final <= 2);

	world.late = manages([](double t) { return t > 60 && t < 180 ? 2 : 5; });
	o = run("the game ends again", 5, 700, world);
	CHECK(o.final == 5);

	world.late = manages([](double) { return 3; });
	o = run("never enough for the step above, 1 hour", 3, 3600, world);
	CHECK(o.final == 3 && o.asked <= 20);

	world = {};
	world.impossible = 4;
	o = run("one step does not fit into the stream", 3, 300, world);
	CHECK(o.final == 5 && o.asked <= 3);

	// The late frames come from something else.
	world = {};
	world.late = [](double t, int) { return t > 30 ? 8.0 : 0.0; };
	o = run("lowering does not help", 4, 200, world);
	CHECK(o.final >= 4 && o.lowest >= 3);

	// The graphics card is hopelessly busy, but every step helps.
	world.late = [](double t, int step) { return t > 30 ? 4.0 * (step + 1) : 0.0; };
	o = run("every step helps a little", 4, 200, world);
	CHECK(o.final <= 1);

	// A hiccup leaves four more frames inside the encoder for good.
	world = {};
	world.waiting = [](double t) { return t < 60 ? 4.0 : t < 60.5 ? 4 + (t - 60) * 8 : 8.0; };
	o = run("a hiccup without late frames", 5, 200, world);
	CHECK(o.final == 5 && o.asked <= 2);

	// It cannot keep up: more and more frames.
	world.waiting = [](double t) { return t < 60 ? 4.0 : std::min(4 + (t - 60) * 2, 30.0); };
	o = run("more and more frames inside the encoder", 5, 66, world);
	CHECK(o.firstLowered > 60 && o.firstLowered < 63);

	// Handovers that make frames late themselves, with keyframes far apart.
	world = {};
	world.lateByChange = 6;
	world.keyframe = 8.3;
	o = run("rough changes, rare keyframes", 2, 400, world);
	CHECK(o.final == 5 && o.lowest == 2);

	if (failures == 0)
		std::printf("all tests passed\n");
	return failures == 0 ? 0 : 1;
}
