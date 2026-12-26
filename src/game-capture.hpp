// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <obs.hpp>

#include <string>
#include <vector>

// OBS game capture shares textures with the game, which only works while both
// use the same GPU. If they do not ("needed"), this copies the frames between
// the GPUs with Direct3D 12 (fast-capture.hpp). Where that is not possible, it
// switches on the option "SLI/Crossfire Capture Mode (Slow)" of OBS, and back off
// when it is no longer needed.

void startGameCaptureAdaption(bool needed);
void stopGameCaptureAdaption();
// Applies a changed need to all existing game captures.
void setGameCaptureAdaption(bool needed);

bool isGameCapture(const obs_source_t *source);
// Game captures where the user switched the slow option on although the fast way
// works. Empty if the fast way is not in use. UI thread only.
std::vector<OBSSource> slowGameCaptures();
// The name of that option in the language and version of this OBS.
std::string slowOptionName();
// Switches the option off, or remembers that the user wants to keep it.
void answerSlowGameCapture(obs_source_t *source, bool switchOff);
