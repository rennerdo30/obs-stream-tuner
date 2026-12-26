// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <string>

// True while streaming, recording, or running the replay buffer or virtual camera.
bool isObsBusy();

// Closes OBS and starts it again with the same options. False if that is not possible.
bool restartObs();

// Closes OBS, installs the downloaded update and starts OBS again.
bool restartObsWithUpdate(const std::wstring &installer, const std::string &sha256);
