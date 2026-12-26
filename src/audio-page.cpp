// SPDX-License-Identifier: GPL-2.0-or-later
#include "audio-page.hpp"

#include <obs-module.h>

#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <tuple>

namespace {

constexpr int kSpacing = 12;
constexpr int kRowSpacing = 4;
constexpr int kMargin = 14;
constexpr int kScrollBarGap = 10;
constexpr int kOffsetRange = 12; // dB
constexpr int kStateWidth = 90;
constexpr int kStateIntervalMs = 300;
constexpr double kNoticeable = 0.5; // dB
constexpr double kFaderOff = 1;    // dB

QString text(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

QLabel *wrappedLabel(const QString &content)
{
	auto *const label = new QLabel(content);
	label->setWordWrap(true);
	label->setTextFormat(Qt::PlainText);
	return label;
}

QLabel *boldLabel(const QString &content)
{
	auto *const label = new QLabel(content);
	auto font = label->font();
	font.setBold(true);
	label->setFont(font);
	return label;
}

} // namespace

AudioPage::AudioPage(const Settings &settings, QWidget *parent) : QWidget(parent)
{
	auto *const layout = new QVBoxLayout(this);
	layout->setContentsMargins(kMargin, kMargin, kMargin, kMargin);
	layout->setSpacing(kSpacing);
	enabled = new QCheckBox(text("Audio.Enable"));
	layout->addWidget(enabled);
	layout->addWidget(wrappedLabel(text("Audio.Intro")));

	const std::vector<AudioSource> sources = listAudioSources();
	const bool inUse = std::any_of(sources.begin(), sources.end(),
				       [](const AudioSource &source) { return source.balanced; });
	const bool known = std::any_of(sources.begin(), sources.end(),
				       [](const AudioSource &source) { return source.role != AudioRole::None; });
	enabled->setChecked(inUse);

	auto *const content = new QWidget;
	auto *const parts = new QVBoxLayout(content);
	parts->setContentsMargins(0, 0, kScrollBarGap, 0);
	parts->setSpacing(kSpacing);

	parts->addWidget(boldLabel(text("Audio.Sources")));
	if (sources.empty())
		parts->addWidget(wrappedLabel(text("Audio.NoSources")));
	auto *const grid = new QGridLayout;
	grid->setColumnStretch(0, 1);
	grid->setHorizontalSpacing(kSpacing);
	grid->setVerticalSpacing(kRowSpacing);
	for (const AudioSource &source : sources) {
		Row row{source, new QComboBox, new QLabel};
		row.role->addItem(text("Audio.None"), static_cast<int>(AudioRole::None));
		row.role->addItem(text("Audio.Microphone"), static_cast<int>(AudioRole::Microphone));
		row.role->addItem(text("Audio.Game"), static_cast<int>(AudioRole::Game));
		row.role->addItem(text("Audio.Music"), static_cast<int>(AudioRole::Music));
		row.role->setCurrentIndex(row.role->findData(static_cast<int>(known ? source.role : source.guess)));
		row.state->setFixedWidth(kStateWidth);
		row.state->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		const int line = static_cast<int>(rows.size());
		auto *const name = wrappedLabel(QString::fromStdString(source.name));
		grid->addWidget(name, line, 0);
		grid->addWidget(row.role, line, 1);
		grid->addWidget(row.state, line, 2);
		rows.push_back(row);
	}
	parts->addLayout(grid);

	parts->addWidget(boldLabel(text("Audio.Balance")));
	auto *const sliders = new QGridLayout;
	sliders->setColumnStretch(2, 1);
	sliders->setHorizontalSpacing(kSpacing);
	sliders->setVerticalSpacing(kRowSpacing);
	const std::tuple<AudioRole, const char *, int> kinds[] = {
		{AudioRole::Microphone, "Audio.Microphone", settings.microphoneOffset},
		{AudioRole::Game, "Audio.Game", settings.gameOffset},
		{AudioRole::Music, "Audio.Music", settings.musicOffset}};
	for (const auto &[role, name, offset] : kinds) {
		Balance balance{role, new QSlider(Qt::Horizontal), offset};
		balance.slider->setRange(-kOffsetRange, kOffsetRange);
		balance.slider->setValue(balance.saved);
		balance.slider->setTickInterval(kOffsetRange);
		balance.slider->setTickPosition(QSlider::TicksBelow);
		balance.slider->setAccessibleName(text(name));
		const int line = static_cast<int>(balances.size());
		sliders->addWidget(new QLabel(text(name)), line, 0);
		sliders->addWidget(new QLabel(text("Audio.Quieter")), line, 1);
		sliders->addWidget(balance.slider, line, 2);
		sliders->addWidget(new QLabel(text("Audio.Louder")), line, 3);
		QObject::connect(balance.slider, &QSlider::valueChanged, this,
				 [role = role](int value) { setAudioOffset(role, value); });
		balances.push_back(balance);
	}
	parts->addLayout(sliders);
	faderHint = wrappedLabel(text("Audio.FaderHint"));
	faderButton = new QPushButton(text("Audio.FaderReset"));
	QObject::connect(faderButton, &QPushButton::clicked, this, [this] {
		for (const Row &row : rows) {
			if (row.role->currentData().toInt() != static_cast<int>(AudioRole::None))
				resetFader(row.source.uuid);
		}
		updateStates();
	});
	parts->addWidget(faderHint);
	parts->addWidget(faderButton, 0, Qt::AlignLeft);
	parts->addWidget(wrappedLabel(text("Audio.OneSourceHint")));
	parts->addStretch();

	auto *const scroll = new QScrollArea;
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	scroll->setWidget(content);
	layout->addWidget(scroll, 1);
	content->setEnabled(inUse);
	QObject::connect(enabled, &QCheckBox::toggled, content, &QWidget::setEnabled);

	auto *const timer = new QTimer(this);
	QObject::connect(timer, &QTimer::timeout, this, [this] { updateStates(); });
	timer->start(kStateIntervalMs);
	updateStates();
}

void AudioPage::updateStates()
{
	bool faderMoved = false;
	for (const Row &row : rows) {
		QString state;
		const AudioState now = audioState(row.source.uuid);
		if (row.role->currentData().toInt() != static_cast<int>(AudioRole::None))
			faderMoved |= std::abs(now.fader) > kFaderOff;
		if (row.source.balanced) {
			const QString amount = locale().toString(std::abs(now.gain), 'f', 0);
			state = !now.audible                         ? text("Audio.Silent")
				: std::abs(now.gain) < kNoticeable   ? text("Audio.Fits")
				: now.gain > 0                       ? text("Audio.Raised").arg(amount)
								     : text("Audio.Lowered").arg(amount);
		}
		row.state->setText(state);
	}
	faderHint->setVisible(faderMoved);
	faderButton->setVisible(faderMoved);
}

void AudioPage::save(Settings &settings)
{
	for (const Row &row : rows)
		setAudioRole(row.source.uuid, static_cast<AudioRole>(row.role->currentData().toInt()),
			     enabled->isChecked());
	for (const Balance &balance : balances) {
		int &offset = balance.role == AudioRole::Microphone ? settings.microphoneOffset
			      : balance.role == AudioRole::Game     ? settings.gameOffset
								    : settings.musicOffset;
		offset = balance.slider->value();
	}
}

void AudioPage::cancel()
{
	for (const Balance &balance : balances)
		setAudioOffset(balance.role, balance.saved);
}
