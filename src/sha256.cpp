// SPDX-License-Identifier: GPL-2.0-or-later
#include "sha256.hpp"

#include <bcrypt.h>

#include <array>
#include <vector>

namespace {
constexpr size_t kHashBytes = 32;
constexpr DWORD kReadBytes = 64 * 1024;
} // namespace

std::optional<std::string> sha256OfFile(HANDLE file)
{
	if (!SetFilePointerEx(file, LARGE_INTEGER{}, nullptr, FILE_BEGIN))
		return std::nullopt;

	BCRYPT_HASH_HANDLE hash = nullptr;
	if (!BCRYPT_SUCCESS(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0)))
		return std::nullopt;

	std::vector<UCHAR> buffer(kReadBytes);
	bool ok = true;
	for (;;) {
		DWORD read = 0;
		if (!ReadFile(file, buffer.data(), kReadBytes, &read, nullptr)) {
			ok = false;
			break;
		}
		if (read == 0)
			break;
		if (!BCRYPT_SUCCESS(BCryptHashData(hash, buffer.data(), read, 0))) {
			ok = false;
			break;
		}
	}

	std::array<UCHAR, kHashBytes> digest{};
	ok = ok && BCRYPT_SUCCESS(BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0));
	BCryptDestroyHash(hash);
	if (!ok)
		return std::nullopt;

	static constexpr char kHex[] = "0123456789abcdef";
	std::string hex;
	for (const UCHAR byte : digest) {
		hex += kHex[byte >> 4];
		hex += kHex[byte & 0x0F];
	}
	return hex;
}
