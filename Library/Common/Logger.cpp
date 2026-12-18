#include "Logger.h"
#include "CrashDump.h"
#include <stdio.h>
#include <wchar.h>

WCHAR Logger::s_dir[MAX_PATH];
LogLevel Logger::s_level = LogLevel::LEVEL_DEBUG;
LONG64 Logger::s_counter = 0;

Logger::Logger(const WCHAR* name)
{
	wcscpy_s(_name, name);
}

Logger::~Logger()
{
}

void Logger::Log(LogLevel level, const WCHAR* format, ...)
{
	if (s_level > level)
		return;

	WCHAR body[MAX_MSG_LEN];
	va_list args;
	va_start(args, format);
	_vsnwprintf_s(body, MAX_MSG_LEN, _TRUNCATE ,format, args);
	va_end(args);

	Write(level, body, nullptr);
}

void Logger::LogHex(LogLevel level, const BYTE* data, int len, const WCHAR* format, ...)
{
	if (s_level > level)
		return;

	WCHAR body[MAX_MSG_LEN];
	va_list args;
	va_start(args, format);
	_vsnwprintf_s(body, MAX_MSG_LEN, _TRUNCATE, format, args);
	va_end(args);

	if (data == nullptr || len < 0)
		len = 0;
	const int dumpLen = min(len, MAX_HEX_LEN);

	// 16 바이트씩 한 줄
	static const int HEX_BUF_LEN = (MAX_HEX_LEN / 16) * 60 + 1;	// 60 = offset(10) + " XX"(3 * 16) + "\r\n"(2)
	char hex[HEX_BUF_LEN];
	int pos = 0;
	hex[0] = '\0';
	for (int offset = 0; offset < dumpLen; offset += 16)
	{
		pos += sprintf_s(hex + pos, HEX_BUF_LEN - pos, "    %04X |", offset);
		for (int i = offset; i < offset + 16 && i < dumpLen; i++)
			pos += sprintf_s(hex + pos, HEX_BUF_LEN - pos, " %02X", data[i]);
		pos += sprintf_s(hex + pos, HEX_BUF_LEN - pos, "\r\n");
	}

	Write(level, body, hex);
}

void Logger::SetDirectory()
{
	// 프로세스 이름 얻기
	WCHAR exePath[MAX_PATH];
	GetModuleFileNameW(NULL, exePath, MAX_PATH);

	WCHAR* slash = wcsrchr(exePath, L'\\');
	*slash = L'\0';
	WCHAR* exeName = slash + 1;

	WCHAR* ext = wcsrchr(exeName, L'.');
	if (ext != nullptr)
		*ext = L'\0';

	swprintf_s(s_dir, MAX_PATH, L"%s\\%s_Log", exePath, exeName);
	if (CreateDirectoryW(s_dir, nullptr) == FALSE && GetLastError() != ERROR_ALREADY_EXISTS)
		jeongu::CrashDump::Crash();

	// 콘솔 창 클릭 시 출력이 멈춰 로그를 찍던 워커가 블록되는 것을 막음
	HANDLE hInput = GetStdHandle(STD_INPUT_HANDLE);
	DWORD mode;
	if (GetConsoleMode(hInput, &mode))
		SetConsoleMode(hInput, (mode & ~ENABLE_QUICK_EDIT_MODE) | ENABLE_EXTENDED_FLAGS);
}

void Logger::Write(LogLevel level, const WCHAR* body, const char* hex)
{
	static const WCHAR* LEVEL_STR[] = { L"DEBUG", L"ERROR", L"SYSTM" };
	static const int MAX_LINE_LEN = MAX_MSG_LEN + 128;

	if (s_dir[0] == L'\0')
		jeongu::CrashDump::Crash();

	char line[MAX_LINE_LEN * 3];
	{
		WriteSRWLock writeLock(_lock);

		SYSTEMTIME st;
		GetLocalTime(&st);
		LONG64 count = InterlockedIncrement64(&s_counter);

		WCHAR wideLine[MAX_LINE_LEN];
		swprintf_s(wideLine, MAX_LINE_LEN,
			L"[%s] [%04d-%02d-%02d %02d:%02d:%02d / %s / %09lld] %s\r\n",
			_name, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
			LEVEL_STR[(int)level], count, body);
		WideCharToMultiByte(CP_UTF8, 0, wideLine, -1, line, sizeof(line), nullptr, nullptr);

		WCHAR filePath[MAX_PATH + MAX_NAME_LEN + 16];
		swprintf_s(filePath, sizeof(filePath) / sizeof(filePath[0]),
			L"%s\\%04d%02d_%s.txt", s_dir, st.wYear, st.wMonth, _name);

		FILE* fp = nullptr;
		_wfopen_s(&fp, filePath, L"ab");
		if (fp != nullptr)
		{
			fprintf_s(fp, "%s", line);
			if (hex != nullptr)
				fprintf_s(fp, "%s", hex);
			fclose(fp);
		}
	}

	// 콘솔 출력
	printf("%s", line);
}
