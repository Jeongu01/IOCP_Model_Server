#include "DBExecutor.h"
#include "IDBJob.h"
#include <process.h>
#include <stdio.h>

DBExecutor::DBExecutor() : _hIocp(nullptr), _hThread(nullptr), _isRunning(false), _queueSize(0)
{
}

DBExecutor::~DBExecutor()
{
	Stop();
}

bool DBExecutor::Start(const char* host, const char* user, const char* passwd, const char* db, unsigned int port)
{
	if (_isRunning)
		return false;

	if (_db.Connect(host, user, passwd, db, port) == false)
		return false;

	_hIocp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
	if (_hIocp == nullptr)
	{
		printf("[DB] CreateIoCompletionPort failed: %lu\n", GetLastError());
		_db.Disconnect();
		return false;
	}

	_hThread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, DBThread, this, 0, nullptr));
	if (_hThread == nullptr)
	{
		printf("[DB] _beginthreadex failed\n");
		CloseHandle(_hIocp);
		_hIocp = nullptr;
		_db.Disconnect();
		return false;
	}
	
	_isRunning = true;
	return true;
}

void DBExecutor::Stop()
{
	if (!_isRunning)
		return;

	_isRunning = false;

	PostQueuedCompletionStatus(_hIocp, 0, KEY_QUIT, nullptr);
	WaitForSingleObject(_hThread, INFINITE);

	CloseHandle(_hThread);
	CloseHandle(_hIocp);
	_hThread = nullptr;
	_hIocp = nullptr;

	printf("[DB] stopped. remaining queue: %ld\n", _queueSize);

	_db.Disconnect();
}

bool DBExecutor::PostJob(IDBJob* job)
{
	InterlockedIncrement(&_queueSize);

	if (!PostQueuedCompletionStatus(_hIocp, 0, KEY_JOB, reinterpret_cast<LPOVERLAPPED>(job)))
	{
		InterlockedDecrement(&_queueSize);
		printf("[DB] PQCS failed: %lu\n", GetLastError());
		delete job;
		return false;
	}

	return true;
}

unsigned int __stdcall DBExecutor::DBThread(PVOID args)
{
	static_cast<DBExecutor*>(args)->DBThreadMain();
	return 0;
}

void DBExecutor::DBThreadMain()
{
	mysql_thread_init();

	for (;;)
	{
		DWORD bytes = 0;
		ULONG_PTR key = 0;
		LPOVERLAPPED overlapped = nullptr;

		if (!GetQueuedCompletionStatus(_hIocp, &bytes, &key, &overlapped, INFINITE))
		{
			printf("[DB] GQCS failed: %lu\n", GetLastError());
			break;
		}

		if (key == KEY_QUIT)
			break;

		InterlockedDecrement(&_queueSize);

		IDBJob* job = reinterpret_cast<IDBJob*>(overlapped);
		if (!job->Exec(_db))
		{
			printf("[DB] job failed (errno %u: %s)\n  SQL: %s\n", _db.ErrorNo(), _db.Error(), _db.LastQuery());
		}

		delete job;
	}

	mysql_thread_end();
}
