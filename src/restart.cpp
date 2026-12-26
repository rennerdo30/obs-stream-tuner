// SPDX-License-Identifier: GPL-2.0-or-later
#include "restart.hpp"

#include "core.hpp"
#include "log.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QMetaObject>
#include <QWidget>

#include <windows.h>
#include <shellapi.h>

#include <filesystem>

namespace fs = std::filesystem;

bool isObsBusy()
{
	return obs_frontend_streaming_active() || obs_frontend_recording_active() ||
	       obs_frontend_replay_buffer_active() || obs_frontend_virtualcam_active();
}

namespace {

constexpr const wchar_t *kHelperName = L"obs-gpu-select-helper.exe";
constexpr DWORD kMaxPath = 32768;

std::wstring modulePath(HMODULE module)
{
	std::wstring path(kMaxPath, L'\0');
	path.resize(GetModuleFileNameW(module, path.data(), kMaxPath));
	return path;
}

fs::path helperPath()
{
	HMODULE self = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			   reinterpret_cast<LPCWSTR>(&helperPath), &self);
	return fs::path(modulePath(self)).parent_path() / kHelperName;
}

// The command line that starts this OBS again.
std::wstring obsCommandLine()
{
	int count = 0;
	std::vector<std::wstring> arguments;
	if (LPWSTR *const argv = CommandLineToArgvW(GetCommandLineW(), &count)) {
		arguments.assign(argv + 1, argv + count);
		LocalFree(argv);
	}
	std::wstring command = L"\"" + modulePath(nullptr) + L"\"";
	for (const std::wstring &argument : restartArguments(arguments))
		command += L" " + quoteArgument(argument);
	return command;
}

bool closeObsWithHelper(const fs::path &helper, const std::wstring &job)
{
	if (isObsBusy())
		return false;
	// The helper takes everything after " -- " as the OBS command line.
	std::wstring command = quoteArgument(helper.wstring()) + L" " + job + L" -- " + obsCommandLine();
	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	PROCESS_INFORMATION process{};
	if (!CreateProcessW(helper.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup,
			    &process)) {
		LOG(LOG_ERROR, "Starting the helper failed: %lu", GetLastError());
		return false;
	}
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	auto *const window = static_cast<QWidget *>(obs_frontend_get_main_window());
	QMetaObject::invokeMethod(window, "close", Qt::QueuedConnection);
	return true;
}

} // namespace

bool restartObs()
{
	return closeObsWithHelper(helperPath(), L"restart " + std::to_wstring(GetCurrentProcessId()));
}

bool restartObsWithUpdate(const std::wstring &installer, const std::string &sha256)
{
	// The update replaces the installed helper, so a copy has to do the work.
	const fs::path copy = fs::path(installer).parent_path() / kHelperName;
	std::error_code error;
	fs::copy_file(helperPath(), copy, fs::copy_options::overwrite_existing, error);
	if (error) {
		LOG(LOG_ERROR, "Copying the helper failed: %s", error.message().c_str());
		return false;
	}
	return closeObsWithHelper(copy, L"update " + std::to_wstring(GetCurrentProcessId()) + L" " +
						quoteArgument(installer) + L" " +
						std::wstring(sha256.begin(), sha256.end()));
}
