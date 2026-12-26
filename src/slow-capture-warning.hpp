// SPDX-License-Identifier: GPL-2.0-or-later
// Warns if the user switched on "SLI/Crossfire Capture Mode (Slow)" in a
// game capture although the fast way works, and offers to switch it off.
#pragma once

void startSlowCaptureWarning();
void stopSlowCaptureWarning();

// Looks at all game captures shortly afterwards. Several calls in a row lead to
// one check. UI thread only.
void scheduleSlowCaptureCheck();
