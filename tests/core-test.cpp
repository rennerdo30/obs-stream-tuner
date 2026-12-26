// SPDX-License-Identifier: GPL-2.0-or-later
#include "core.hpp"
#include "sha256.hpp"

#include <cstdio>

static int failures = 0;

#define CHECK(condition)                                                          \
	do {                                                                      \
		if (!(condition)) {                                               \
			std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
			++failures;                                               \
		}                                                                 \
	} while (0)

static void testIni()
{
	const std::string obs = "\xEF\xBB\xBF[General]\r\nA=1\r\n\r\n[Video]\r\nadapteridx=2\r\nRenderer=Direct3D 11\r\n";
	CHECK(setIniValue(obs, "Video", "AdapterIdx", "0") ==
	      "\xEF\xBB\xBF[General]\r\nA=1\r\n\r\n[Video]\r\nAdapterIdx=0\r\nRenderer=Direct3D 11\r\n");
	// The first section follows the byte order mark directly.
	CHECK(setIniValue("\xEF\xBB\xBF[Video]\nAdapterIdx=1\n", "Video", "AdapterIdx", "0") ==
	      "\xEF\xBB\xBF[Video]\nAdapterIdx=0\n");
	CHECK(setIniValue("[A]\nx=1", "Video", "AdapterIdx", "0") == "[A]\nx=1\n[Video]\nAdapterIdx=0\n");
	CHECK(setIniValue("", "Video", "AdapterIdx", "0") == "[Video]\nAdapterIdx=0\n");
	// The same key in another section stays.
	CHECK(setIniValue("[A]\nAdapterIdx=7\n[Video]\n", "Video", "AdapterIdx", "0") ==
	      "[A]\nAdapterIdx=7\n[Video]\nAdapterIdx=0\n");

	CHECK(removeIniSection("[A]\nx=1\n[ObsGpuSelect]\nGpu=z\n[B]\ny=2\n", "ObsGpuSelect") == "[A]\nx=1\n[B]\ny=2\n");
	CHECK(removeIniSection("\xEF\xBB\xBF[ObsGpuSelect]\nGpu=z\n[B]\n", "ObsGpuSelect") == "\xEF\xBB\xBF[B]\n");
	CHECK(removeIniSection("[A]\nx=1\n", "ObsGpuSelect") == "[A]\nx=1\n");
}

static void testGpus()
{
	std::vector<Gpu> gpus;
	for (uint32_t i = 0; i < 3; ++i) {
		Gpu gpu;
		gpu.index = i;
		gpu.luid = 100 + i;
		gpu.id = makeGpuId(0x10de, i == 0 ? 0x1111 : 0x2222, 0xabcd, gpus);
		gpus.push_back(gpu);
	}
	CHECK(gpus[0].id == "10de-1111-0000abcd-0");
	CHECK(gpus[1].id != gpus[2].id); // identical cards stay distinct
	CHECK(findGpuById(gpus, gpus[2].id)->index == 2);
	CHECK(findGpuById(gpus, "gone") == nullptr);
	CHECK(findGpuByLuid(gpus, 101)->index == 1);
	CHECK(findGpuByLuid(gpus, 5) == nullptr);
}

static void testVersions()
{
	CHECK(isNewerVersion("1.0.1", "1.0.0"));
	CHECK(isNewerVersion("1.10.0", "1.9.9"));
	CHECK(!isNewerVersion("1.0.0", "1.0.0"));
	CHECK(!isNewerVersion("0.9.0", "1.0.0"));
	CHECK(!isNewerVersion("2.0.0-beta.1", "1.0.0"));
	CHECK(!isNewerVersion("nonsense", "1.0.0"));
	CHECK(!isNewerVersion("", "1.0.0"));
	CHECK(isVersion("1.20.3"));
	CHECK(!isVersion("1.2"));
	CHECK(!isVersion("1.2.3/../../evil"));
}

static void testArguments()
{
	CHECK(quoteArgument(L"--portable") == L"--portable");
	CHECK(quoteArgument(L"") == L"\"\"");
	CHECK(quoteArgument(L"My Profile") == L"\"My Profile\"");
	CHECK(quoteArgument(L"C:\\a b\\") == L"\"C:\\a b\\\\\"");
	CHECK(quoteArgument(L"a\"b") == L"\"a\\\"b\"");
	const std::vector<std::wstring> kept =
		restartArguments({L"--profile", L"x", L"--startstreaming", L"--portable"});
	CHECK((kept == std::vector<std::wstring>{L"--profile", L"x", L"--portable"}));
}

static void testDigest()
{
	const std::string hex(64, 'A');
	CHECK(parseSha256(hex) == std::string(64, 'a'));
	CHECK(!parseSha256("abc"));
	CHECK(!parseSha256(""));
	CHECK(!parseSha256(std::string(64, 'g')));

	wchar_t dir[MAX_PATH], path[MAX_PATH];
	GetTempPathW(MAX_PATH, dir);
	GetTempFileNameW(dir, L"ogs", 0, path);
	HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
				  FILE_FLAG_DELETE_ON_CLOSE, nullptr);
	DWORD written = 0;
	WriteFile(file, "abc", 3, &written, nullptr);
	CHECK(sha256OfFile(file) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	CloseHandle(file);
}

int main()
{
	testIni();
	testGpus();
	testVersions();
	testArguments();
	testDigest();
	if (failures == 0)
		std::printf("all tests passed\n");
	return failures == 0 ? 0 : 1;
}
