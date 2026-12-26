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
};

Settings loadSettings();
void saveSettings(const Settings &settings);

// The GPU OBS uses the next time it starts.
void saveAdapterIndex(uint32_t index);
