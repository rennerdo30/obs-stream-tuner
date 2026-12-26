// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "core.hpp"

// All hardware GPUs, with the index OBS uses for them in this process.
std::vector<Gpu> listGpus();

// The GPU OBS is really rendering on; 0 if it cannot be determined.
int64_t currentRenderLuid();
