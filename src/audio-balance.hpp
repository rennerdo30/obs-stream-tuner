// SPDX-License-Identifier: GPL-2.0-or-later
// Keeps microphone, game and music at the same balance, whatever plays. Works as
// an audio filter on the sources the user picked, so OBS saves it with the scenes.
#pragma once

#include <string>
#include <vector>

enum class AudioRole { None, Microphone, Game, Music };

struct AudioSource {
	std::string uuid;
	std::string name;
	AudioRole role = AudioRole::None;  // as set up now
	bool balanced = false;             // false if the balance is switched off
	AudioRole guess = AudioRole::None; // what it probably is
};

struct AudioState {
	bool audible = false;
	double gain = 0; // dB, what the leveling does right now
	// The volume in the OBS mixer comes on top and shifts the balance.
	double fader = 0; // dB
};

void registerAudioBalance(); // while the module loads

std::vector<AudioSource> listAudioSources();
void setAudioRole(const std::string &uuid, AudioRole role, bool balanced);
// How much louder or quieter than normal a role should be, in dB. Works at once.
void setAudioOffset(AudioRole role, int offset);
void resetFader(const std::string &uuid);
AudioState audioState(const std::string &uuid);
