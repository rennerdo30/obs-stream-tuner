// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <util/base.h>

// Writes to the normal OBS log (Help > Log Files).
#define LOG(level, format, ...) blog(level, "[obs-gpu-select] " format, ##__VA_ARGS__)
