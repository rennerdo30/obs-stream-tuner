// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

class QWidget;

// Looks for a newer release on GitHub in the background and offers to install
// it. With reportResult the user also hears that everything is up to date.
void checkForUpdate(QWidget *parent, bool reportResult);

// Cancels running requests and waits for them. Call before the plugin unloads.
void stopUpdater();
