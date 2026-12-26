// SPDX-License-Identifier: GPL-2.0-or-later
// Does the jobs that need OBS to be closed:
//   restart <pid> -- <OBS command line>
//   update <pid> <setup.exe> <sha256> -- <OBS command line>
//   reset [--quiet]
#include "core.hpp"
#include "resource.h"
#include "sha256.hpp"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <filesystem>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

namespace {

constexpr DWORD kCloseTimeoutMs = 2 * 60 * 1000; // the user may still answer a question from OBS
constexpr DWORD kSetupTimeoutMs = 5 * 60 * 1000;
constexpr const wchar_t *kObsProcess = L"obs64.exe";
constexpr std::wstring_view kCommandSeparator = L" -- ";

std::wstring loadText(UINT id)
{
	const wchar_t *text = nullptr;
	// With size 0 LoadString returns a pointer to the resource, without a terminator.
	const int length = LoadStringW(GetModuleHandleW(nullptr), id, reinterpret_cast<LPWSTR>(&text), 0);
	return std::wstring(text, static_cast<size_t>(length));
}

int message(UINT id, UINT flags)
{
	return MessageBoxW(nullptr, loadText(id).c_str(), loadText(IDS_TITLE).c_str(), flags | MB_SETFOREGROUND);
}

bool waitForExit(DWORD pid)
{
	HANDLE const process = OpenProcess(SYNCHRONIZE, FALSE, pid);
	if (!process)
		return true; // already gone
	const DWORD result = WaitForSingleObject(process, kCloseTimeoutMs);
	CloseHandle(process);
	return result == WAIT_OBJECT_0;
}

// OBS finds its files relative to its own folder, so it has to start there.
bool startObs(std::wstring command)
{
	int count = 0;
	LPWSTR *const argv = CommandLineToArgvW(command.c_str(), &count);
	if (!argv)
		return false;
	const fs::path exe = argv[0];
	LocalFree(argv);
	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	PROCESS_INFORMATION process{};
	if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
			    exe.parent_path().c_str(), &startup, &process))
		return false;
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	return true;
}

// Returns false if the update failed; declining the Windows prompt is no failure.
bool runSetup(const fs::path &setup, const std::string &expectedHash)
{
	// Keeping the file open prevents a change between the check and the start.
	HANDLE const file = CreateFileW(setup.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
					FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE)
		return false;
	bool ok = sha256OfFile(file) == expectedHash;
	if (ok) {
		SHELLEXECUTEINFOW info{};
		info.cbSize = sizeof(info);
		info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
		info.lpVerb = L"runas";
		info.lpFile = setup.c_str();
		info.lpParameters = L"/S";
		info.nShow = SW_SHOWNORMAL;
		if (ShellExecuteExW(&info) && info.hProcess) {
			DWORD exitCode = 1;
			ok = WaitForSingleObject(info.hProcess, kSetupTimeoutMs) == WAIT_OBJECT_0 &&
			     GetExitCodeProcess(info.hProcess, &exitCode) && exitCode == 0;
			CloseHandle(info.hProcess);
		} else {
			ok = GetLastError() == ERROR_CANCELLED;
		}
	}
	CloseHandle(file);
	DeleteFileW(setup.c_str());
	return ok;
}

bool isObsRunning()
{
	HANDLE const snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
		return false;
	PROCESSENTRY32W entry{};
	entry.dwSize = sizeof(entry);
	bool found = false;
	for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry))
		found = _wcsicmp(entry.szExeFile, kObsProcess) == 0;
	CloseHandle(snapshot);
	return found;
}

bool resetFile(const fs::path &path)
{
	std::ifstream input(path, std::ios::binary);
	if (!input)
		return false;
	std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
	input.close();

	text = removeIniSection(text, kPluginSection);
	text = setIniValue(text, kObsVideoSection, kObsAdapterKey, std::to_string(kDefaultAdapterIndex));

	// Written next to the original and swapped in, so a failure cannot damage it.
	fs::path temporary = path;
	temporary += L".obs-gpu-select";
	std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
	output << text;
	output.close();
	if (!output) {
		DeleteFileW(temporary.c_str());
		return false;
	}
	return MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

int reset(bool quiet)
{
	if (!quiet && message(IDS_RESET_ASK, MB_YESNO | MB_ICONQUESTION) != IDYES)
		return 0;
	// OBS writes its settings when it closes and would undo the reset.
	while (isObsRunning()) {
		if (quiet || message(IDS_CLOSE_OBS, MB_RETRYCANCEL | MB_ICONEXCLAMATION) != IDRETRY)
			return 1;
	}
	PWSTR roaming = nullptr;
	const HRESULT hr = SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming);
	const fs::path path = SUCCEEDED(hr) ? fs::path(roaming) / L"obs-studio" / L"user.ini" : fs::path();
	CoTaskMemFree(roaming);

	std::error_code error;
	if (path.empty() || !fs::exists(path, error)) {
		if (!quiet)
			message(IDS_RESET_NOTHING, MB_ICONINFORMATION);
		return 0;
	}
	const bool ok = resetFile(path);
	if (!quiet)
		message(ok ? IDS_RESET_DONE : IDS_RESET_FAILED, ok ? MB_ICONINFORMATION : MB_ICONERROR);
	return ok ? 0 : 1;
}

int restart(const std::vector<std::wstring> &arguments, const std::wstring &obsCommand)
{
	const bool update = arguments.size() == 4 && arguments[0] == L"update";
	if (obsCommand.empty() || (!update && arguments.size() != 2))
		return 1;
	if (!waitForExit(wcstoul(arguments[1].c_str(), nullptr, 10)))
		return 1; // the user decided to keep OBS open
	if (update) {
		const std::string hash = fs::path(arguments[3]).string();
		if (!runSetup(arguments[2], hash))
			message(IDS_UPDATE_FAILED, MB_ICONWARNING);
	}
	if (!startObs(obsCommand)) {
		message(IDS_START_FAILED, MB_ICONWARNING);
		return 1;
	}
	return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
	std::wstring own = GetCommandLineW();
	std::wstring obsCommand;
	if (const size_t separator = own.find(kCommandSeparator); separator != std::wstring::npos) {
		obsCommand = own.substr(separator + kCommandSeparator.size());
		own.resize(separator);
	}
	int count = 0;
	LPWSTR *const argv = CommandLineToArgvW(own.c_str(), &count);
	if (!argv)
		return 1;
	const std::vector<std::wstring> arguments(argv + 1, argv + count);
	LocalFree(argv);

	if (arguments.empty())
		return 1;
	if (arguments[0] == L"reset")
		return reset(arguments.size() > 1 && arguments[1] == L"--quiet");
	if (arguments[0] == L"restart" || arguments[0] == L"update")
		return restart(arguments, obsCommand);
	return 1;
}
