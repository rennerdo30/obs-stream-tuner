// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// OBS game capture shares textures with the game, which only works while both
// use the same GPU. Its "Multi-adapter Compatibility" option copies the frames
// instead. These functions switch that option on while OBS renders on another
// GPU than the main monitor, and back off afterwards.

void startGameCaptureAdaption(bool needed);
void stopGameCaptureAdaption();
// Applies a changed need to all existing game captures.
void setGameCaptureAdaption(bool needed);
