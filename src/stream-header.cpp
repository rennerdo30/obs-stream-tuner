// SPDX-License-Identifier: GPL-2.0-or-later
#include "stream-header.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace {

constexpr uint8_t kTypeMask = 0x1F;
constexpr uint8_t kSequenceParameters = 7;
constexpr uint32_t kExtendedAspectRatio = 255;
constexpr uint32_t kMaximumCount = 256; // of anything that is counted in the header

using Bytes = std::vector<uint8_t>;

// Splits at the start codes 00 00 01 and 00 00 00 01.
std::vector<Bytes> splitUnits(const Bytes &data)
{
	std::vector<Bytes> units;
	size_t start = 0;
	bool inside = false;
	const auto finish = [&](size_t end) {
		while (end > start && data[end - 1] == 0)
			--end;
		if (inside && end > start)
			units.emplace_back(data.begin() + static_cast<std::ptrdiff_t>(start),
					   data.begin() + static_cast<std::ptrdiff_t>(end));
	};
	for (size_t i = 0; i + 2 < data.size(); ++i) {
		if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
			finish(i);
			start = i + 3;
			inside = true;
			i += 2;
		}
	}
	finish(data.size());
	return units;
}

// Reads the values of a sequence parameter set (H.264, 7.3.2.1.1 and annex E).
class Reader {
public:
	explicit Reader(const Bytes &unit)
	{
		// 00 00 03 stands for 00 00, so that no start code appears in the data.
		size_t zeros = 0;
		for (size_t i = 1; i < unit.size(); ++i) {
			if (zeros >= 2 && unit[i] == 3) {
				zeros = 0;
				continue;
			}
			zeros = unit[i] == 0 ? zeros + 1 : 0;
			data.push_back(unit[i]);
		}
	}

	bool good() const { return !failed; }
	std::vector<uint32_t> values;

	uint32_t bits(int count, bool keep = true)
	{
		uint32_t value = 0;
		for (int i = 0; i < count; ++i)
			value = value << 1 | bit();
		if (keep)
			values.push_back(value);
		return value;
	}
	uint32_t number(bool keep = true) // ue(v), and se(v) without its sign rule
	{
		int zeros = 0;
		while (!failed && bit() == 0) {
			if (++zeros > 31)
				failed = true;
		}
		const uint32_t value = failed ? 0 : (1u << zeros) - 1 + bits(zeros, false);
		if (keep)
			values.push_back(value);
		return value;
	}
	uint32_t count()
	{
		const uint32_t value = number();
		if (value > kMaximumCount)
			failed = true;
		return failed ? 0 : value;
	}

private:
	uint32_t bit()
	{
		if (position / 8 >= data.size()) {
			failed = true;
			return 0;
		}
		const uint32_t value = data[position / 8] >> (7 - position % 8) & 1;
		++position;
		return value;
	}

	Bytes data;
	size_t position = 0;
	bool failed = false;
};

void readScalingList(Reader &reader, int size)
{
	// The signed difference is needed here to know where the list ends.
	int last = 8, next = 8;
	for (int i = 0; i < size && reader.good(); ++i) {
		if (next != 0) {
			const uint32_t code = reader.number();
			const int difference = code % 2 ? static_cast<int>(code / 2 + 1) : -static_cast<int>(code / 2);
			next = (last + difference + 256) % 256;
		}
		last = next == 0 ? last : next;
	}
}

// Everything but the numbers for bitrate and buffer.
void readBitrates(Reader &reader)
{
	const uint32_t schedules = reader.count() + 1;
	reader.bits(4, false); // bit_rate_scale
	reader.bits(4, false); // cpb_size_scale
	for (uint32_t i = 0; i < schedules && reader.good(); ++i) {
		reader.number(false); // bit_rate_value_minus1
		reader.number(false); // cpb_size_value_minus1
		reader.bits(1);
	}
	reader.bits(20); // four lengths
}

void readVideoUsability(Reader &reader)
{
	if (reader.bits(1) && reader.bits(8) == kExtendedAspectRatio)
		reader.bits(32);
	if (reader.bits(1))
		reader.bits(1);
	if (reader.bits(1)) {
		reader.bits(4);
		if (reader.bits(1))
			reader.bits(24);
	}
	if (reader.bits(1)) {
		reader.number();
		reader.number();
	}
	if (reader.bits(1)) {
		reader.bits(32);
		reader.bits(32);
		reader.bits(1);
	}
	const bool nal = reader.bits(1);
	if (nal)
		readBitrates(reader);
	const bool vcl = reader.bits(1);
	if (vcl)
		readBitrates(reader);
	if (nal || vcl)
		reader.bits(1);
	reader.bits(1);
	if (reader.bits(1)) {
		reader.bits(1);
		for (int i = 0; i < 6; ++i)
			reader.number();
	}
}

bool usesChromaFormat(uint32_t profile)
{
	constexpr std::array<uint32_t, 13> kProfiles = {100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135};
	return std::find(kProfiles.begin(), kProfiles.end(), profile) != kProfiles.end();
}

void readSequenceParameters(Reader &reader)
{
	const uint32_t profile = reader.bits(8);
	reader.bits(16); // constraints and level
	reader.number();
	if (usesChromaFormat(profile)) {
		const uint32_t chroma = reader.number();
		if (chroma == 3)
			reader.bits(1);
		reader.number();
		reader.number();
		reader.bits(1);
		if (reader.bits(1)) {
			for (int i = 0; i < (chroma == 3 ? 12 : 8) && reader.good(); ++i) {
				if (reader.bits(1))
					readScalingList(reader, i < 6 ? 16 : 64);
			}
		}
	}
	reader.number();
	const uint32_t order = reader.number();
	if (order == 0) {
		reader.number();
	} else if (order == 1) {
		reader.bits(1);
		reader.number();
		reader.number();
		for (uint32_t i = reader.count(); i > 0 && reader.good(); --i)
			reader.number();
	}
	reader.number(); // reference frames
	reader.bits(1);
	reader.number();
	reader.number();
	if (!reader.bits(1))
		reader.bits(1);
	reader.bits(1);
	if (reader.bits(1)) {
		for (int i = 0; i < 4; ++i)
			reader.number();
	}
	if (reader.bits(1))
		readVideoUsability(reader);
}

bool sameSequence(const Bytes &unit, const Bytes &other)
{
	Reader first(unit), second(other);
	readSequenceParameters(first);
	readSequenceParameters(second);
	return first.good() && second.good() && first.values == second.values;
}

} // namespace

bool fitsIntoStream(const Bytes &header, const Bytes &other, bool h264)
{
	if (header == other)
		return true;
	if (!h264)
		return false;
	const std::vector<Bytes> units = splitUnits(header), others = splitUnits(other);
	if (units.empty() || units.size() != others.size())
		return false;
	for (size_t i = 0; i < units.size(); ++i) {
		if (units[i] == others[i])
			continue;
		const bool sequences = (units[i][0] & kTypeMask) == kSequenceParameters && units[i][0] == others[i][0];
		if (!sequences || !sameSequence(units[i], others[i]))
			return false;
	}
	return true;
}
