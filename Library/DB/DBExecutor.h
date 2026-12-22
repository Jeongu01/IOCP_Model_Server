#pragma once
#include <WinSock2.h>
#include <Windows.h>
#include "DBConnection.h"
#include "Logger.h"

class IDBJob;

/*
* IDBJob을 순서대로 처리하는 DB 전용 스레드
*/
class DBExecutor
{
public:
	DBExecutor();
	~DBExecutor();

	DBExecutor(const DBExecutor&) = delete;
	DBExecutor& operator=(const DBExecutor&) = delete;

	bool Start(const DBInfo& info);
	void Stop();

	bool PostJob(IDBJob* job);

	LONG GetQueueSize() const { return _queueSize; }

private:
	static unsigned int WINAPI DBThread(PVOID args);
	void DBThreadMain();

private:
	enum : ULONG_PTR
	{
		KEY_JOB = 1,
		KEY_QUIT = 2,
	};

	DBConnection _db;
	HANDLE _hIocp;
	HANDLE _hThread;
	bool _isRunning;

	DBInfo _info;

	Logger _log;

	alignas(64) volatile LONG _queueSize;
};

