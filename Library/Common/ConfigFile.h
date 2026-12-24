#pragma once
#include <Windows.h>
#include <string>
#include "Logger.h"

/*
* 서버 설정 파일(INI)을 읽는 클래스
*/
class ConfigFile
{
public:
	ConfigFile(const WCHAR* fileName);
	
	ConfigFile(const ConfigFile&) = delete;
	ConfigFile& operator=(const ConfigFile&) = delete;

	std::string GetString(const WCHAR* section, const WCHAR* key);
	int GetInt(const WCHAR* section, const WCHAR* key);

private:
	static constexpr int MAX_VALUE_LEN = 256;

	WCHAR _path[MAX_PATH] = {};

	Logger _log{ L"Config" };
};