// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "audio-balance.hpp"
#include "settings.hpp"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSlider;

// The "Sound" tab: says what each audio source is and how loud each kind should be.
class AudioPage : public QWidget {
public:
	explicit AudioPage(const Settings &settings, QWidget *parent = nullptr);
	void save(Settings &settings);
	void cancel(); // the sliders work at once, so that the user hears the change

private:
	struct Row {
		AudioSource source;
		QComboBox *role = nullptr;
		QLabel *state = nullptr;
	};
	struct Balance {
		AudioRole role = AudioRole::None;
		QSlider *slider = nullptr;
		int saved = 0;
	};

	void updateStates();

	QCheckBox *enabled = nullptr;
	QLabel *faderHint = nullptr;
	QPushButton *faderButton = nullptr;
	std::vector<Row> rows;
	std::vector<Balance> balances;
};
