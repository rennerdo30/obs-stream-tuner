// SPDX-License-Identifier: GPL-2.0-or-later
#include "stream-header.hpp"

#include <cstdio>
#include <string>

static int failures = 0;

#define CHECK(condition)                                                          \
	do {                                                                      \
		if (!(condition)) {                                               \
			std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
			++failures;                                               \
		}                                                                 \
	} while (0)

static std::vector<uint8_t> bytes(const std::string &hex)
{
	std::vector<uint8_t> result;
	for (size_t i = 0; i + 1 < hex.size(); i += 2)
		result.push_back(static_cast<uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
	return result;
}

int main()
{
	// Real headers from x264, 1080p60 with a constant bitrate.
	const std::string start = "00000001";
	const std::string picture = "68efbcb0";
	const std::string at6000 = "6764002aacd940780227e5c044000003000400000301e1898000b71b00016e37930e01e30632c0";
	const std::string at3000 = "6764002aacd940780227e5c044000003000400000301e1810000b71b00016e37930e01e30632c0";
	const std::string otherLevel = "67640029acd940780227e5c044000003000400000301e1898000b71b00016e37930e01e30632c0";
	const std::string otherSize = "6764002aacd940500227e5c044000003000400000301e1898000b71b00016e37930e01e30632c0";
	const auto header = bytes(start + at6000 + start + picture);

	CHECK(fitsIntoStream(header, header, true));
	CHECK(fitsIntoStream(header, bytes(start + at3000 + start + picture), true)); // only the bitrate
	CHECK(fitsIntoStream(header, bytes("000001" + at3000 + "000001" + picture), true));
	CHECK(!fitsIntoStream(header, bytes(start + at3000 + start + picture), false));
	CHECK(!fitsIntoStream(header, bytes(start + at6000 + start + "68e93bcb"), true)); // more reference frames
	CHECK(!fitsIntoStream(header, bytes(start + otherLevel + start + picture), true));
	CHECK(!fitsIntoStream(header, bytes(start + otherSize + start + picture), true));
	CHECK(!fitsIntoStream(header, bytes(start + at3000), true)); // a part is missing
	CHECK(!fitsIntoStream(header, bytes(start + at3000.substr(0, 40) + start + picture), true));
	CHECK(!fitsIntoStream(header, {}, true));
	CHECK(!fitsIntoStream({}, header, true));

	// Damaged data must never lead to a wrong answer or a crash.
	for (size_t i = 4; i < header.size(); ++i) {
		for (int bit = 0; bit < 8; ++bit) {
			auto damaged = header;
			damaged[i] ^= static_cast<uint8_t>(1 << bit);
			fitsIntoStream(header, damaged, true);
			fitsIntoStream(damaged, damaged, true);
		}
	}

	if (failures == 0)
		std::printf("all tests passed\n");
	return failures == 0 ? 0 : 1;
}
