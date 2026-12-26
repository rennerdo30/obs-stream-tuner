// SPDX-License-Identifier: GPL-2.0-or-later
#include "slow-capture-warning.hpp"

#include "game-capture.hpp"
#include "log.hpp"
#include "restart.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QStringList>
#include <QTimer>
#include <QWidget>

namespace {

constexpr int kCheckDelayMs = 1000;
constexpr const char *kSignals[] = {"source_create", "source_update"};

// Both belong to the main window, which deletes them.
QPointer<QTimer> timer;
QPointer<QMessageBox> warning;

QWidget *mainWindow()
{
	return static_cast<QWidget *>(obs_frontend_get_main_window());
}

QString text(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

void check()
{
	// Asked again when the stream or recording ends.
	if (warning || isObsBusy())
		return;
	const std::vector<OBSSource> sources = slowGameCaptures();
	if (sources.empty())
		return;

	QStringList names;
	for (const OBSSource &source : sources) {
		LOG(LOG_WARNING, "Game capture '%s' uses the slow SLI/Crossfire mode",
		    obs_source_get_name(source));
		names << QString::fromUtf8(obs_source_get_name(source));
	}
	// Weak references, so that an open question does not keep a deleted source alive.
	std::vector<OBSWeakSource> asked;
	for (const OBSSource &source : sources)
		asked.push_back(OBSGetWeakRef(source));

	warning = new QMessageBox(mainWindow());
	warning->setAttribute(Qt::WA_DeleteOnClose);
	warning->setIcon(QMessageBox::Warning);
	warning->setWindowTitle(text("Title"));
	warning->setTextFormat(Qt::PlainText);
	warning->setText(text("SlowCapture").arg(QString::fromStdString(slowOptionName()), names.join(", ")));
	QPushButton *const fast = warning->addButton(text("SlowCapture.SwitchOff"), QMessageBox::AcceptRole);
	QPushButton *const keep = warning->addButton(text("SlowCapture.Keep"), QMessageBox::RejectRole);
	warning->setDefaultButton(fast);
	warning->setEscapeButton(keep);
	QObject::connect(warning, &QMessageBox::finished, mainWindow(), [asked, box = warning, fast] {
		const bool switchOff = box && box->clickedButton() == fast;
		for (const OBSWeakSource &weak : asked) {
			if (const OBSSource source = OBSGetStrongRef(weak))
				answerSlowGameCapture(source, switchOff);
		}
	});
	warning->open();
}

// Can arrive on any thread and before the settings are complete.
void sourceChanged(void *, calldata_t *data)
{
	const auto *const source = static_cast<const obs_source_t *>(calldata_ptr(data, "source"));
	if (source && isGameCapture(source))
		QMetaObject::invokeMethod(mainWindow(), scheduleSlowCaptureCheck, Qt::QueuedConnection);
}

} // namespace

void startSlowCaptureWarning()
{
	timer = new QTimer(mainWindow());
	timer->setSingleShot(true);
	timer->setInterval(kCheckDelayMs);
	QObject::connect(timer, &QTimer::timeout, mainWindow(), check);
	for (const char *const signal : kSignals)
		signal_handler_connect(obs_get_signal_handler(), signal, sourceChanged, nullptr);
}

void stopSlowCaptureWarning()
{
	for (const char *const signal : kSignals)
		signal_handler_disconnect(obs_get_signal_handler(), signal, sourceChanged, nullptr);
	delete timer;
}

void scheduleSlowCaptureCheck()
{
	if (timer)
		timer->start();
}
