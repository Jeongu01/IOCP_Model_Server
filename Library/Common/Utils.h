#pragma once
#include <cstdint>
#include <chrono>
#include <Windows.h>
#include <stdio.h>
#include <wchar.h>

/*
* 시간
*/

inline uint64_t GetTimeMs()
{
	using namespace std::chrono;
	return (uint64_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

/*
* 경로
*/

// exe폴더\실행파일명\subDir\outDir 로 만듦
inline bool MakeOutputDir(const WCHAR* subDir, WCHAR* outDir)
{
	WCHAR exePath[MAX_PATH];
	DWORD len = GetModuleFileNameW(NULL, exePath, MAX_PATH);
	if (len == 0 || len >= MAX_PATH)
		return false;

	WCHAR* slash = wcsrchr(exePath, L'\\');
	if (slash == nullptr)
		return false;
	*slash = L'\0';
	WCHAR* exeName = slash + 1;

	WCHAR* ext = wcsrchr(exeName, L'.');
	if (ext != nullptr)
		*ext = L'\0';

	WCHAR baseDir[MAX_PATH];
	if (_snwprintf_s(baseDir, MAX_PATH, _TRUNCATE, L"%ls\\%ls\\", exePath, exeName) < 0)
		return false;
	if (CreateDirectoryW(baseDir, nullptr) == FALSE && GetLastError() != ERROR_ALREADY_EXISTS)
		return false;

	if (_snwprintf_s(outDir, MAX_PATH, _TRUNCATE, L"%ls%ls\\", baseDir, subDir) < 0)
		return false;
	if (CreateDirectoryW(outDir, nullptr) == FALSE && GetLastError() != ERROR_ALREADY_EXISTS)
		return false;

	return true;
}