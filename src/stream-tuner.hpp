// SPDX-License-Identifier: GPL-2.0-or-later
// Adapts the running stream to the connection.
#pragma once

#include <string>

struct TunerStatus {
	bool running = false;
	int bitrate = 0; // kbit/s
	int maximum = 0;
	int dropped = 0; // frames OBS had to drop
	const char *problem = nullptr; // locale key: why the bitrate is not adapted
	std::string quality;           // setting of the encoder in use, empty if it is not adapted
	bool qualityLater = false;     // it can be adapted from the next stream on
};

// Before OBS connects. Keeps out of the way what does not go together with a
// changing bitrate: OBS's own simpler control, and look-ahead on NVIDIA cards.
void prepareStreamTuner();
void startStreamTuner();
void stopStreamTuner();
TunerStatus streamTunerStatus();
