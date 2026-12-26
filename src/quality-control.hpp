// SPDX-License-Identifier: GPL-2.0-or-later
// Decides how much quality the encoder can work out right now. Knows nothing
// about OBS or the encoders: it only sees steps, from fast to beautiful.
#pragma once

#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

class QualityControl {
public:
	struct Sample {
		double time = 0;          // seconds
		double callShare = 0;     // time OBS waits for the encoder, 1 = a whole frame
		double waitingFrames = 0; // frames inside the encoder
		uint64_t lateFrames = 0;  // frames OBS could not draw or encode in time, since the start
		bool pending = false;     // the last step is not in use yet
		int changes = 0;          // finished changes of the encoder
	};

	QualityControl(int steps, int start);

	// Call several times a second. Returns the new step if it changes.
	std::optional<int> update(const Sample &sample);
	// The step is not possible in this stream, the encoder still uses the other one.
	void reject(int rejected, int inUse);
	int current() const { return step; }

private:
	bool inTrouble(const Sample &sample);
	void remember(const Sample &sample);
	double lateRate(double seconds) const; // per second, lately
	std::optional<int> next(int direction) const;
	std::optional<int> lower(const Sample &sample);

	std::vector<bool> possible;
	int step;
	std::deque<Sample> history;
	double usualWaiting = -1;
	int seenChanges = 0;
	double ignoreUntil = -1;     // the change itself can make a few frames late
	double ignoreLateUntil = -1; // they have another reason
	double changedAt = -1;
	double raisedAt = -1;
	int raisedFrom = 0;
	double calmSince = -1;
	int failedStep = -1;
	double retryWait;
	int loweredFrom = -1; // where the current trouble started
	double rateAtFirst = 0;
	double rateBefore = 0; // with the step before the last lowering
};
