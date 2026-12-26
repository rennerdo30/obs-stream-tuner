// SPDX-License-Identifier: GPL-2.0-or-later
#include "updater.hpp"

#include "core.hpp"
#include "log.hpp"
#include "restart.hpp"
#include "sha256.hpp"

#include <obs-module.h>

#include <QApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>

#include <windows.h>
#include <shlobj.h>
#include <winhttp.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;

namespace {

constexpr const wchar_t *kUserAgent = L"obs-gpu-select/" PLUGIN_VERSION_W;
// A file in every release. The GitHub API would limit requests per IP address.
constexpr const wchar_t *kLatestReleaseUrl =
	L"https://github.com/rennerdo30/obs-gpu-select/releases/latest/download/update.json";
constexpr const char *kDownloadPrefix = "https://github.com/rennerdo30/obs-gpu-select/releases/download/v";
constexpr const char *kSetupName = "/obs-gpu-select-setup.exe";
constexpr const wchar_t *kDownloadName = L"obs-gpu-select-update-setup.exe";
constexpr int kTimeoutMs = 10000;
constexpr DWORD kHttpOk = 200;
constexpr size_t kMaxReleaseBytes = 1024 * 1024;
constexpr size_t kMaxSetupBytes = 64 * 1024 * 1024;

struct Release {
	std::string version;
	std::string sha256;
	size_t size = 0;
};

struct InternetHandle {
	HINTERNET handle = nullptr;
	explicit InternetHandle(HINTERNET h) : handle(h) {}
	~InternetHandle()
	{
		if (handle)
			WinHttpCloseHandle(handle);
	}
	InternetHandle(const InternetHandle &) = delete;
	InternetHandle &operator=(const InternetHandle &) = delete;
	explicit operator bool() const { return handle != nullptr; }
};

std::thread worker;
std::atomic<bool> working = false;
std::atomic<bool> cancelled = false;
std::mutex requestMutex;
HINTERNET activeRequest = nullptr; // closed from another thread to cancel

// Lets another thread close the request while this one blocks in WinHTTP.
class ActiveRequest {
public:
	explicit ActiveRequest(HINTERNET handle)
	{
		std::lock_guard lock(requestMutex);
		activeRequest = handle;
	}
	~ActiveRequest()
	{
		std::lock_guard lock(requestMutex);
		if (activeRequest)
			WinHttpCloseHandle(activeRequest);
		activeRequest = nullptr;
	}
	ActiveRequest(const ActiveRequest &) = delete;
	ActiveRequest &operator=(const ActiveRequest &) = delete;
};

void cancelRequest()
{
	cancelled = true;
	std::lock_guard lock(requestMutex);
	if (activeRequest)
		WinHttpCloseHandle(activeRequest);
	activeRequest = nullptr;
}

using Sink = std::function<bool(const char *data, size_t size)>;

bool download(const std::wstring &url, size_t limit, const Sink &sink)
{
	URL_COMPONENTS parts{};
	parts.dwStructSize = sizeof(parts);
	parts.dwHostNameLength = static_cast<DWORD>(-1);
	parts.dwUrlPathLength = static_cast<DWORD>(-1);
	if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS)
		return false;
	const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
	const std::wstring path(parts.lpszUrlPath);

	const InternetHandle session(WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
						 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
	if (!session)
		return false;
	WinHttpSetTimeouts(session.handle, kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs);
	const InternetHandle connection(WinHttpConnect(session.handle, host.c_str(), parts.nPort, 0));
	if (!connection)
		return false;
	// Redirects from HTTPS to HTTP are refused by default.
	HINTERNET const request = WinHttpOpenRequest(connection.handle, L"GET", path.c_str(), nullptr,
						     WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
						     WINHTTP_FLAG_SECURE);
	if (!request)
		return false;
	const ActiveRequest active(request);

	DWORD status = 0;
	DWORD statusSize = sizeof(status);
	if (cancelled ||
	    !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
	    !WinHttpReceiveResponse(request, nullptr) ||
	    !WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				 WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
		LOG(LOG_WARNING, "Update request failed: %lu", GetLastError());
		return false;
	}
	if (status != kHttpOk) {
		LOG(LOG_WARNING, "Update request failed: HTTP %lu", status);
		return false;
	}

	std::vector<char> buffer(64 * 1024);
	size_t total = 0;
	while (!cancelled) {
		DWORD read = 0;
		if (!WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &read))
			return false;
		if (read == 0)
			return true;
		total += read;
		if (total > limit || !sink(buffer.data(), read))
			return false;
	}
	return false;
}

std::optional<Release> fetchLatestRelease()
{
	QByteArray json;
	if (!download(kLatestReleaseUrl, kMaxReleaseBytes, [&](const char *data, size_t size) {
		    json.append(data, static_cast<qsizetype>(size));
		    return true;
	    }))
		return std::nullopt;

	const QJsonObject object = QJsonDocument::fromJson(json).object();
	const auto hash = parseSha256(object["sha256"].toString().toStdString());
	Release release;
	release.version = object["version"].toString().toStdString();
	release.size = static_cast<size_t>(object["size"].toInteger());
	// The version becomes part of the download address.
	if (!hash || !isVersion(release.version)) {
		LOG(LOG_WARNING, "The update information is not valid");
		return std::nullopt;
	}
	release.sha256 = *hash;
	return release;
}

// Returns the path of the verified setup, or an empty path.
fs::path downloadSetup(const Release &release, const std::function<void(int)> &progress)
{
	PWSTR localAppData = nullptr;
	const HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData);
	const fs::path directory = SUCCEEDED(hr) ? fs::path(localAppData) / L"obs-gpu-select" : fs::path();
	CoTaskMemFree(localAppData);
	if (directory.empty())
		return {};
	std::error_code error;
	fs::create_directories(directory, error);
	const fs::path path = directory / kDownloadName;

	HANDLE const file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
					FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) {
		LOG(LOG_ERROR, "Creating the update file failed: %lu", GetLastError());
		return {};
	}
	size_t done = 0;
	const std::string url = kDownloadPrefix + release.version + kSetupName;
	const bool complete =
		download(std::wstring(url.begin(), url.end()), kMaxSetupBytes,
			 [&](const char *data, size_t size) {
				 DWORD written = 0;
				 if (!WriteFile(file, data, static_cast<DWORD>(size), &written, nullptr) ||
				     written != size)
					 return false;
				 done += size;
				 if (release.size > 0)
					 progress(static_cast<int>(std::min<size_t>(done * 100 / release.size, 100)));
				 return true;
			 });
	const auto actual = complete ? sha256OfFile(file) : std::nullopt;
	CloseHandle(file);
	if (complete && actual == release.sha256)
		return path;
	if (complete)
		LOG(LOG_ERROR, "The downloaded update does not match its checksum");
	fs::remove(path, error);
	return {};
}

QString text(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

bool startWorker(std::function<void()> job)
{
	if (working.exchange(true))
		return false;
	if (worker.joinable())
		worker.join();
	cancelled = false;
	worker = std::thread([job = std::move(job)] {
		job();
		working = false;
	});
	return true;
}

// All windows belong to the OBS main window, and Qt drops queued calls to
// deleted objects, so nothing below can run after OBS closed its window.
void installUpdate(QPointer<QWidget> parent, const Release &release)
{
	auto *const progress = new QProgressDialog(text("Update.Downloading"), text("Cancel"), 0, 100, parent);
	progress->setWindowTitle(text("Title"));
	progress->setAttribute(Qt::WA_DeleteOnClose);
	progress->setAutoClose(false);
	progress->setAutoReset(false);
	progress->setMinimumDuration(0);
	progress->setValue(0);
	QObject::connect(progress, &QProgressDialog::canceled, progress, [] { cancelRequest(); });

	const bool started = startWorker([parent, release, progress = QPointer(progress)] {
		const fs::path setup = downloadSetup(release, [&](int percent) {
			QMetaObject::invokeMethod(
				qApp,
				[progress, percent] {
					if (progress)
						progress->setValue(percent);
				},
				Qt::QueuedConnection);
		});
		const bool userCancelled = cancelled;
		if (!parent)
			return;
		QMetaObject::invokeMethod(
			parent,
			[parent, progress, setup, userCancelled, sha256 = release.sha256] {
				if (progress)
					progress->close();
				if (userCancelled)
					return;
				if (setup.empty() || !restartObsWithUpdate(setup.wstring(), sha256))
					QMessageBox::warning(parent, text("Title"), text("Update.Failed"));
			},
			Qt::QueuedConnection);
	});
	if (!started)
		progress->close();
}

void offerUpdate(QPointer<QWidget> parent, const Release &release, bool reportResult)
{
	if (isObsBusy()) {
		LOG(LOG_INFO, "Update %s is available, not asking during an output", release.version.c_str());
		if (reportResult)
			QMessageBox::information(parent, text("Title"), text("Busy"));
		return;
	}
	auto *const box = new QMessageBox(QMessageBox::Information, text("Title"),
					  text("Update.Available").arg(QString::fromStdString(release.version)),
					  QMessageBox::NoButton, parent);
	box->setAttribute(Qt::WA_DeleteOnClose);
	QPushButton *const install = box->addButton(text("Update.Install"), QMessageBox::AcceptRole);
	box->addButton(text("Update.Later"), QMessageBox::RejectRole);
	box->setDefaultButton(install);
	QObject::connect(install, &QPushButton::clicked, parent, [parent, release] {
		if (isObsBusy())
			QMessageBox::information(parent, text("Title"), text("Busy"));
		else
			installUpdate(parent, release);
	});
	box->open();
}

} // namespace

void checkForUpdate(QWidget *parentWidget, bool reportResult)
{
	const QPointer<QWidget> parent(parentWidget);
	startWorker([parent, reportResult] {
		const auto release = fetchLatestRelease();
		const bool newer = release && isNewerVersion(release->version, PLUGIN_VERSION);
		LOG(LOG_INFO, "Update check: installed %s, latest %s", PLUGIN_VERSION,
		    release ? release->version.c_str() : "unknown");
		if (!parent || cancelled || (!newer && !reportResult))
			return;
		QMetaObject::invokeMethod(
			parent,
			[parent, release, newer, reportResult] {
				if (newer)
					offerUpdate(parent, *release, reportResult);
				else if (release)
					QMessageBox::information(parent, text("Title"),
								 text("Update.None").arg(PLUGIN_VERSION));
				else
					QMessageBox::warning(parent, text("Title"), text("Update.CheckFailed"));
			},
			Qt::QueuedConnection);
	});
}

void stopUpdater()
{
	cancelRequest();
	if (worker.joinable())
		worker.join();
}
