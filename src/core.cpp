// SPDX-License-Identifier: GPL-2.0-or-later
#include "core.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <iterator>

namespace {

constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";
constexpr size_t kSha256HexLength = 64;

char lower(char c)
{
	return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b)
{
	return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return lower(x) == lower(y); });
}

std::string_view trim(std::string_view s)
{
	constexpr std::string_view kBlank = " \t\r\n";
	const size_t first = s.find_first_not_of(kBlank);
	if (first == std::string_view::npos)
		return {};
	return s.substr(first, s.find_last_not_of(kBlank) - first + 1);
}

// Lines keep their line ending.
std::vector<std::string_view> splitLines(std::string_view text)
{
	std::vector<std::string_view> lines;
	while (!text.empty()) {
		const size_t end = text.find('\n');
		const size_t length = end == std::string_view::npos ? text.size() : end + 1;
		lines.push_back(text.substr(0, length));
		text.remove_prefix(length);
	}
	return lines;
}

std::optional<std::string_view> sectionName(std::string_view line)
{
	if (line.starts_with(kUtf8Bom))
		line.remove_prefix(kUtf8Bom.size());
	line = trim(line);
	if (line.size() < 2 || line.front() != '[' || line.back() != ']')
		return std::nullopt;
	return line.substr(1, line.size() - 2);
}

bool isKey(std::string_view line, std::string_view key)
{
	const size_t equals = line.find('=');
	return equals != std::string_view::npos && equalsIgnoreCase(trim(line.substr(0, equals)), key);
}

std::optional<std::array<uint32_t, 3>> parseVersion(std::string_view text)
{
	std::array<uint32_t, 3> version{};
	const char *position = text.data();
	const char *const end = text.data() + text.size();
	for (size_t i = 0; i < version.size(); ++i) {
		if (i > 0) {
			if (position == end || *position != '.')
				return std::nullopt;
			++position;
		}
		const auto [next, error] = std::from_chars(position, end, version[i]);
		if (error != std::errc() || next == position)
			return std::nullopt;
		position = next;
	}
	if (position != end)
		return std::nullopt;
	return version;
}

} // namespace

std::string makeGpuId(uint32_t vendor, uint32_t device, uint32_t subsystem, const std::vector<Gpu> &previous)
{
	char hardware[48];
	std::snprintf(hardware, sizeof(hardware), "%04x-%04x-%08x-", vendor, device, subsystem);
	const std::string prefix = hardware;
	const auto same = std::count_if(previous.begin(), previous.end(),
					[&](const Gpu &gpu) { return gpu.id.starts_with(prefix); });
	return prefix + std::to_string(same);
}

const Gpu *findGpuById(const std::vector<Gpu> &gpus, std::string_view id)
{
	const auto it = std::find_if(gpus.begin(), gpus.end(), [&](const Gpu &gpu) { return gpu.id == id; });
	return it == gpus.end() ? nullptr : &*it;
}

const Gpu *findGpuByLuid(const std::vector<Gpu> &gpus, int64_t luid)
{
	const auto it = std::find_if(gpus.begin(), gpus.end(), [&](const Gpu &gpu) { return gpu.luid == luid; });
	return it == gpus.end() ? nullptr : &*it;
}

std::string setIniValue(std::string_view text, std::string_view section, std::string_view key, std::string_view value)
{
	const std::string newline = text.find("\r\n") != std::string_view::npos ? "\r\n" : "\n";
	const std::string entry = std::string(key) + "=" + std::string(value) + newline;
	std::string result;
	bool inSection = false;
	bool written = false;
	for (const std::string_view line : splitLines(text)) {
		const auto name = sectionName(line);
		if (name) {
			inSection = equalsIgnoreCase(*name, section);
			result += line;
			if (inSection && !written) {
				if (!line.ends_with('\n'))
					result += newline;
				result += entry;
				written = true;
			}
			continue;
		}
		if (inSection && isKey(line, key))
			continue; // replaced by the entry written under the header
		result += line;
	}
	if (!written) {
		if (!result.empty() && !result.ends_with('\n') && result != kUtf8Bom)
			result += newline;
		result += "[" + std::string(section) + "]" + newline + entry;
	}
	return result;
}

std::string removeIniSection(std::string_view text, std::string_view section)
{
	std::string result;
	if (text.starts_with(kUtf8Bom)) {
		result = kUtf8Bom;
		text.remove_prefix(kUtf8Bom.size());
	}
	bool inSection = false;
	for (const std::string_view line : splitLines(text)) {
		if (const auto name = sectionName(line))
			inSection = equalsIgnoreCase(*name, section);
		if (!inSection)
			result += line;
	}
	return result;
}

bool isVersion(std::string_view text)
{
	return parseVersion(text).has_value();
}

bool isNewerVersion(std::string_view candidate, std::string_view current)
{
	const auto a = parseVersion(candidate);
	const auto b = parseVersion(current);
	return a && b && *a > *b;
}

std::wstring quoteArgument(std::wstring_view argument)
{
	if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring_view::npos)
		return std::wstring(argument);
	std::wstring quoted = L"\"";
	size_t backslashes = 0;
	for (const wchar_t c : argument) {
		if (c == L'\\') {
			++backslashes;
			continue;
		}
		// Backslashes are only special in front of a quote.
		quoted.append(c == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
		backslashes = 0;
		quoted += c;
	}
	quoted.append(backslashes * 2, L'\\');
	return quoted + L"\"";
}

std::vector<std::wstring> restartArguments(const std::vector<std::wstring> &arguments)
{
	static constexpr std::array<std::wstring_view, 5> kDropped = {L"--startstreaming", L"--startrecording",
								      L"--startreplaybuffer", L"--startvirtualcam",
								      L"--safe-mode"};
	std::vector<std::wstring> kept;
	std::copy_if(arguments.begin(), arguments.end(), std::back_inserter(kept), [](const std::wstring &argument) {
		return std::find(kDropped.begin(), kDropped.end(), argument) == kDropped.end();
	});
	return kept;
}

std::optional<std::string> parseSha256(std::string_view text)
{
	if (text.size() != kSha256HexLength)
		return std::nullopt;
	std::string hex;
	for (const char c : text) {
		const char l = lower(c);
		if (!((l >= '0' && l <= '9') || (l >= 'a' && l <= 'f')))
			return std::nullopt;
		hex += l;
	}
	return hex;
}
