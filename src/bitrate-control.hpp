// SPDX-License-Identifier: GPL-2.0-or-later
// Decides the video bitrate from what the connection really carries. Knows
// nothing about OBS, so the tests can run it against simulated connections.
#pragma once

#include <cstdint>
#include <deque>
#include <optional>

class BitrateControl {
public:
	struct Limits {
		int start = 0; // kbit/s, video only
		int minimum = 0;
		int maximum = 0;
		int audio = 0; // sent as well, but not controlled
	};
	struct Sample {
		double time = 0;       // seconds
		double congestion = 0; // 0 = everything is sent at once, 1 = OBS is about to drop frames
		uint64_t bytes = 0;    // sent since the stream started
	};

	explicit BitrateControl(const Limits &limits);

	// Call several times a second. Returns the new bitrate if it changes.
	std::optional<int> update(const Sample &sample);
	int current() const { return bitrate; }
	// The connection was lost and is back. What was known about it no longer counts.
	void reconnected();

private:
	std::optional<int> lower(const Sample &sample);
	std::optional<int> raise(double time);
	void measure(const Sample &sample);
	int measuredThroughput() const; // 0 if unknown

	Limits limits;
	int bitrate;
	std::deque<Sample> sent; // samples in which something was completely sent
	double lastCalm = -1;
	double calmSince = -1;
	double loweredAt = -1;
	double raisedAt = -1;
	int failedBitrate = 0; // the connection could not carry this one lately
	int provenBitrate = 0; // before the last step up
	double retryWait;      // before that bitrate is tried again
};
