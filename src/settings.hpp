// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "core.hpp"

// Stored in OBS's own user.ini next to the setting that OBS reads at startup.
struct Settings {
	std::string gpuId; // empty until the user picked a GPU
	std::string gpuName;
	bool adaptGameCapture = true;
	bool checkForUpdates = true;
	bool introShown = false;
	bool adaptBitrate = true;
	bool adaptQuality = true;
	int maximumBitrate = 0; // kbit/s, 0 = automatic
	int microphoneOffset = 0; // dB
	int gameOffset = 0;
	int musicOffset = 0;
};

Settings loadSettings();
void saveSettings(const Settings &settings);

// The GPU OBS uses the next time it starts.
void saveAdapterIndex(uint32_t index);
