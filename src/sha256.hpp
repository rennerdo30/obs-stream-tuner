// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <windows.h>

#include <optional>
#include <string>

// Lower-case hex SHA-256 of an open file, read from its start.
std::optional<std::string> sha256OfFile(HANDLE file);
