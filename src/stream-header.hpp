// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>
#include <vector>

// True if a stream can continue with video that belongs to the other header.
// For H.264 the bitrate noted in the header may be different: decoders do not
// need it, and encoders also change it when only the bitrate changes. In every
// other case both have to be the same.
bool fitsIntoStream(const std::vector<uint8_t> &header, const std::vector<uint8_t> &other, bool h264);
