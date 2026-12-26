// SPDX-License-Identifier: GPL-2.0-or-later
// Changes settings of a running video encoder that it cannot change itself, such
// as the preset. At a keyframe a second copy of the same OBS encoder with the
// new settings takes over. Viewers get every frame, in one continuous stream.
//
// OBS keeps the functions of an encoder in a table inside each encoder object.
// This puts itself between OBS and that table, for one encoder only, so it works
// with the encoder the user already chose.
#pragma once

#include <obs-module.h>

#include <string>
#include <utility>
#include <vector>

using EncoderSettings = std::vector<std::pair<std::string, std::string>>;

struct HandoverStatus {
	bool ready = false;    // this encoder can be handed over
	bool pending = false;  // a handover was asked for and is not finished
	int step = -1;         // of the last finished handover
	int rejected = -1;     // step that is not possible in the running stream
	int changes = 0;       // finished handovers
	double callShare = 0;  // time OBS waits for the encoder, 1 = a whole frame
	double waitingFrames = 0; // frames inside the encoder
};

// Before the encoder starts. False if this version of OBS does not allow it.
bool installHandover(obs_encoder_t *encoder);
// Takes over at one of the next keyframes. The step comes back in the status.
void requestHandover(obs_encoder_t *encoder, int step, const EncoderSettings &settings);
// If it has not happened yet.
void withdrawHandover(obs_encoder_t *encoder);
HandoverStatus handoverStatus(obs_encoder_t *encoder);
