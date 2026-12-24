#include "ConfigFile.h"
#include "CrashDump.h"

ConfigFile::ConfigFile(const WCHAR* fileName)
{
	DWORD len = GetModuleFileNameW(NULL, _path, MAX_PATH);
	WCHAR* slash = wcsrchr(_path, L'\\');
	if (len == 0 || len >= MAX_PATH || slash == nullptr)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Open failed. Invalid exe path");
		jeongu::CrashDump::Crash();
		return;
	}
	
	WCHAR* exeName = slash + 1;
	int maxNameSize = MAX_PATH - (int)(exeName - _path);
	if ((int)wcslen(fileName) >= maxNameSize)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Open failed. Too long path. file:%s", fileName);
		jeongu::CrashDump::Crash();
		return;
	}
	wcscpy_s(exeName, maxNameSize, fileName);

	if (GetFileAttributesW(_path) == INVALID_FILE_ATTRIBUTES)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Open failed. Error Code:%u path:%s", GetLastError(), _path);
		jeongu::CrashDump::Crash();
	}
}

std::string ConfigFile::GetString(const WCHAR* section, const WCHAR* key)
{
	WCHAR value[MAX_VALUE_LEN];
	DWORD len = GetPrivateProfileStringW(section, key, L"", value, MAX_VALUE_LEN, _path);
	if (len == 0 || len >= MAX_VALUE_LEN - 1)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"[%s] %s is missing or too long", section, key);
		jeongu::CrashDump::Crash();
	}

	char result[MAX_VALUE_LEN * 2];
	WideCharToMultiByte(CP_ACP, 0, value, -1, result, sizeof(result), nullptr, nullptr);
	return result;
}

int ConfigFile::GetInt(const WCHAR* section, const WCHAR* key)
{
	std::string str = GetString(section, key);
	char* end = nullptr;
	errno = 0;
	long value = strtol(str.c_str(), &end, 10);
	if (*end != '\0' || errno == ERANGE)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"[%s] %s is invalid. value:%hs", section, key, str.c_str());
		jeongu::CrashDump::Crash();
	}

	return (int)value;
}
