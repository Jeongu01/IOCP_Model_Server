#pragma once
#include <Windows.h>
#include "SRWLock.h"

enum class LogLevel : int
{
	LEVEL_DEBUG = 0,
	LEVEL_ERROR,
	LEVEL_SYSTEM,
};

class Logger
{
public:
	static constexpr int MAX_NAME_LEN = 32;
	static constexpr int MAX_MSG_LEN = 512;
	static constexpr int MAX_HEX_LEN = 2048;

	Logger(const WCHAR* name);
	~Logger();

	Logger(const Logger&) = delete;
	Logger& operator=(const Logger&) = delete;

	void Log(LogLevel level, const WCHAR* format, ...);
	void LogHex(LogLevel level, const BYTE* data, int len, const WCHAR* format, ...);

	static void SetDirectory();
	static void SetLevel(LogLevel level) { s_level = level; }

private:
	void Write(LogLevel level, const WCHAR* body, const char* hex);

private:
	WCHAR			_name[MAX_NAME_LEN];
	SRWLock			_lock;

	static WCHAR	s_dir[MAX_PATH];
	static LogLevel s_level;
	static LONG64	s_counter;
};