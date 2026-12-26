// SPDX-License-Identifier: GPL-2.0-or-later
// Makes the normal OBS game capture work across two GPUs without the option
// "SLI/Crossfire Capture Mode (Slow)".
//
// Game capture opens the game's texture with gs_texture_open_shared(), which
// fails when OBS uses another GPU. For this one plugin inside OBS that call is
// redirected: if it fails, FrameBridge supplies a texture that is kept up to
// date. Nothing changes inside the game.
#pragma once

#include <functional>

// False if this OBS version does not allow it. onFailure is called, on any
// thread, when games cannot be captured this way.
bool startFastCapture(std::function<void()> onFailure);
// Switched off, new captures are left to OBS. Running ones continue.
void enableFastCapture(bool enable);
// Only while OBS closes.
void stopFastCapture();
