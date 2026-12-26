// SPDX-License-Identifier: GPL-2.0-or-later
#include "gpu-dialog.hpp"

#include "audio-page.hpp"
#include "game-capture.hpp"
#include "gpus.hpp"
#include "log.hpp"
#include "restart.hpp"
#include "settings.hpp"
#include "stream-tuner.hpp"
#include "updater.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace {

constexpr int kDialogWidth = 500;
constexpr int kSpacing = 12;
constexpr int kMargin = 18;
constexpr int kPageMargin = 14;
constexpr int kHintIndent = 28;
constexpr int kSectionSpacing = 10;
constexpr int kMaximumBitrate = 50000;
constexpr int kBitrateStep = 500;
constexpr int kStatusIntervalMs = 500;
constexpr int kStatusLines = 3;
constexpr const char *kRadioStyle = "QRadioButton { spacing: 8px; }";

QString text(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

QString gpuHint(const Gpu &gpu, bool active)
{
	const char *const key = gpu.mainMonitor ? "Gpu.MainMonitor"
				: gpu.hasMonitor ? "Gpu.OtherMonitor"
						 : "Gpu.NoMonitor";
	return active ? text("Gpu.Active") + "\n" + text(key) : text(key);
}

QLabel *wrappedLabel(const QString &content)
{
	auto *const label = new QLabel(content);
	label->setWordWrap(true);
	label->setTextFormat(Qt::PlainText);
	return label;
}

QLabel *heading(const QString &content)
{
	auto *const label = new QLabel(content);
	auto font = label->font();
	font.setBold(true);
	font.setPointSizeF(font.pointSizeF() * 1.15);
	label->setFont(font);
	return label;
}

class GpuDialog : public QDialog {
public:
	explicit GpuDialog(QWidget *parent) : QDialog(parent), gpus(listGpus()), settings(loadSettings())
	{
		setWindowTitle(text("Title"));
		setAttribute(Qt::WA_DeleteOnClose);
		setMinimumWidth(kDialogWidth);

		auto *const window = new QVBoxLayout(this);
		window->setContentsMargins(kMargin, kMargin, kMargin, kMargin);
		window->setSpacing(kSpacing);
		auto *const tabs = new QTabWidget;
		auto *const picture = new QWidget;
		audio = new AudioPage(settings);
		tabs->addTab(picture, text("Tab.Picture"));
		tabs->addTab(audio, text("Tab.Sound"));
		window->addWidget(tabs, 1);

		auto *const layout = new QVBoxLayout(picture);
		layout->setContentsMargins(kPageMargin, kPageMargin, kPageMargin, kPageMargin);
		layout->setSpacing(kSpacing);
		layout->addWidget(heading(text("Section.Gpu")));
		layout->addWidget(wrappedLabel(text(gpus.size() > 1 ? "Intro" : "OnlyOneGpu")));

		const Gpu *const active = findGpuByLuid(gpus, currentRenderLuid());
		const Gpu *chosen = findGpuById(gpus, settings.gpuId);
		activeId = active ? active->id : "";
		if (!chosen)
			chosen = active;

		for (size_t i = 0; i < gpus.size(); ++i) {
			const Gpu &gpu = gpus[i];
			// "&" would otherwise mark a keyboard shortcut.
			auto *const button =
				new QRadioButton(QString::fromStdString(gpu.name).replace("&", "&&"));
			auto font = button->font();
			font.setBold(true);
			button->setFont(font);
			button->setStyleSheet(kRadioStyle);
			button->setChecked(&gpu == chosen);
			choices.addButton(button, static_cast<int>(i));
			auto *const hint = wrappedLabel(gpuHint(gpu, &gpu == active));
			hint->setIndent(kHintIndent);
			auto *const entry = new QVBoxLayout;
			entry->setSpacing(2);
			entry->addWidget(button);
			entry->addWidget(hint);
			layout->addLayout(entry);
		}

		adaptGameCapture = new QCheckBox(text("GameCapture"));
		adaptGameCapture->setToolTip(text("GameCapture.Tip"));
		adaptGameCapture->setChecked(settings.adaptGameCapture);
		adaptGameCapture->setVisible(gpus.size() > 1);
		layout->addWidget(adaptGameCapture);

		layout->addSpacing(kSectionSpacing);
		addStreamSection(layout);
		layout->addStretch(); // takes spare height, so the rows stay together

		checkForUpdates = new QCheckBox(text("AutoUpdate"));
		checkForUpdates->setChecked(settings.checkForUpdates);
		auto *const updateButton = new QPushButton(text("Update.CheckNow"));
		auto *const updates = new QHBoxLayout;
		updates->addWidget(checkForUpdates);
		updates->addStretch();
		updates->addWidget(updateButton);
		window->addLayout(updates);

		auto *const footer = new QHBoxLayout;
		updateButton->setToolTip(text("Version").arg(PLUGIN_VERSION));
		auto *const cancelButton = new QPushButton(text("Cancel"));
		saveButton = new QPushButton;
		saveButton->setDefault(true);
		footer->addStretch();
		footer->addWidget(cancelButton);
		footer->addWidget(saveButton);
		window->addLayout(footer);

		QObject::connect(&choices, &QButtonGroup::idClicked, this, [this] { updateSaveButton(); });
		QObject::connect(updateButton, &QPushButton::clicked, this,
				 [this] { checkForUpdate(parentWidget(), true); });
		QObject::connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
		QObject::connect(this, &QDialog::rejected, audio, [this] { audio->cancel(); });
		QObject::connect(saveButton, &QPushButton::clicked, this, [this] { save(); });
		updateSaveButton();
	}

private:
	void addStreamSection(QVBoxLayout *layout)
	{
		layout->addWidget(heading(text("Section.Stream")));
		adaptBitrate = new QCheckBox(text("AdaptBitrate"));
		adaptBitrate->setToolTip(text("AdaptBitrate.Tip"));
		adaptBitrate->setChecked(settings.adaptBitrate);
		layout->addWidget(adaptBitrate);

		auto *const label = new QLabel(text("MaximumBitrate"));
		label->setIndent(kHintIndent);
		maximumBitrate = new QSpinBox;
		maximumBitrate->setRange(0, kMaximumBitrate);
		maximumBitrate->setSingleStep(kBitrateStep);
		maximumBitrate->setSuffix(" " + text("KilobitsPerSecond"));
		maximumBitrate->setSpecialValueText(text("MaximumBitrate.Automatic")); // shown for 0
		maximumBitrate->setValue(settings.maximumBitrate);
		maximumBitrate->setToolTip(text("MaximumBitrate.Tip"));
		maximumBitrate->setEnabled(settings.adaptBitrate);
		QObject::connect(adaptBitrate, &QCheckBox::toggled, maximumBitrate, &QWidget::setEnabled);
		auto *const row = new QHBoxLayout;
		row->addWidget(label);
		row->addStretch();
		row->addWidget(maximumBitrate);
		layout->addLayout(row);

		adaptQuality = new QCheckBox(text("AdaptQuality"));
		adaptQuality->setToolTip(text("AdaptQuality.Tip"));
		adaptQuality->setChecked(settings.adaptQuality);
		layout->addWidget(adaptQuality);

		streamStatus = wrappedLabel({});
		streamStatus->setIndent(kHintIndent);
		// The text gets longer while live. Without this the rows above would shrink.
		streamStatus->setMinimumHeight(streamStatus->fontMetrics().lineSpacing() * kStatusLines + kSpacing);
		streamStatus->setAlignment(Qt::AlignLeft | Qt::AlignTop);
		layout->addWidget(streamStatus);
		auto *const timer = new QTimer(this);
		QObject::connect(timer, &QTimer::timeout, this, [this] { updateStreamStatus(); });
		timer->start(kStatusIntervalMs);
		updateStreamStatus();
	}

	void updateStreamStatus()
	{
		const TunerStatus status = streamTunerStatus();
		const char *const key = status.problem    ? status.problem
					: !status.running ? "Status.NotLive"
					: status.bitrate < status.maximum ? "Status.Limited"
									  : "Status.Full";
		QString content = text(key).arg(locale().toString(status.bitrate), locale().toString(status.maximum));
		if (!status.quality.empty())
			content += "\n" + text("Status.Quality").arg(QString::fromStdString(status.quality));
		else if (status.qualityLater)
			content += "\n" + text("Status.QualityLater");
		streamStatus->setText(content);
	}

	const Gpu *selected() const
	{
		const int index = choices.checkedId();
		return index >= 0 ? &gpus[static_cast<size_t>(index)] : nullptr;
	}

	bool needsRestart() const
	{
		const Gpu *const gpu = selected();
		return gpu && gpu->id != activeId;
	}

	void updateSaveButton() { saveButton->setText(text(needsRestart() ? "SaveAndRestart" : "Save")); }

	void save()
	{
		const Gpu *const gpu = selected();
		const bool restart = needsRestart();
		settings.adaptGameCapture = adaptGameCapture->isChecked();
		settings.checkForUpdates = checkForUpdates->isChecked();
		if (gpu) {
			settings.gpuId = gpu->id;
			settings.gpuName = gpu->name;
			LOG(LOG_INFO, "Chosen graphics card: %s", gpu->name.c_str());
			saveAdapterIndex(gpu->index);
		}
		const bool tunerChanged = settings.adaptBitrate != adaptBitrate->isChecked() ||
					  settings.adaptQuality != adaptQuality->isChecked() ||
					  settings.maximumBitrate != maximumBitrate->value();
		settings.adaptBitrate = adaptBitrate->isChecked();
		settings.adaptQuality = adaptQuality->isChecked();
		settings.maximumBitrate = maximumBitrate->value();
		audio->save(settings);
		saveSettings(settings);
		if (tunerChanged && obs_frontend_streaming_active()) {
			stopStreamTuner();
			startStreamTuner();
		}

		const Gpu *const active = findGpuById(gpus, activeId);
		setGameCaptureAdaption(settings.adaptGameCapture && active && !active->mainMonitor);

		accept();
		if (!restart)
			return;
		if (isObsBusy())
			QMessageBox::information(parentWidget(), text("Title"), text("RestartLater"));
		else if (!restartObs())
			QMessageBox::warning(parentWidget(), text("Title"), text("RestartYourself"));
	}

	std::vector<Gpu> gpus;
	Settings settings;
	std::string activeId;
	QButtonGroup choices;
	QCheckBox *adaptGameCapture = nullptr;
	QCheckBox *checkForUpdates = nullptr;
	QCheckBox *adaptBitrate = nullptr;
	QCheckBox *adaptQuality = nullptr;
	QSpinBox *maximumBitrate = nullptr;
	QLabel *streamStatus = nullptr;
	QPushButton *saveButton = nullptr;
	AudioPage *audio = nullptr;
};

QPointer<QDialog> openDialog;

} // namespace

void showGpuDialog()
{
	if (!openDialog) {
		openDialog = new GpuDialog(static_cast<QWidget *>(obs_frontend_get_main_window()));
		openDialog->show();
	}
	openDialog->raise();
	openDialog->activateWindow();
}

void closeGpuDialog()
{
	if (openDialog)
		openDialog->reject();
}
