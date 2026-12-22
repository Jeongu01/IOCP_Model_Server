#include "DBExecutor.h"
#include "IDBJob.h"
#include <process.h>
#include <stdio.h>

DBExecutor::DBExecutor() : _hIocp(nullptr), _hThread(nullptr), _isRunning(false), _log(L"DBExec"), _queueSize(0)
{
}

DBExecutor::~DBExecutor()
{
	Stop();
}

bool DBExecutor::Start(const DBInfo& info)
{
	if (_isRunning)
		return false;

	_info = info;

	if (_db.Connect(_info) == false)
		return false;

	_hIocp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
	if (_hIocp == nullptr)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"CreateIoCompletionPort failed. Error Code:%u", GetLastError());
		_db.Disconnect();
		return false;
	}

	_hThread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, DBThread, this, 0, nullptr));
	if (_hThread == nullptr)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"DB thread create failed. Error Code:%d", errno);
		CloseHandle(_hIocp);
		_hIocp = nullptr;
		_db.Disconnect();
		return false;
	}
	
	_log.Log(LogLevel::LEVEL_SYSTEM, L"DB thread Start. host:%hs port:%u db:%hs", _info.host.c_str(), _info.port, _info.database.c_str());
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

	_log.Log(LogLevel::LEVEL_SYSTEM, L"DB thread Stop. remaining queue:%ld", _queueSize);

	_db.Disconnect();
}

bool DBExecutor::PostJob(IDBJob* job)
{
	InterlockedIncrement(&_queueSize);

	if (!PostQueuedCompletionStatus(_hIocp, 0, KEY_JOB, reinterpret_cast<LPOVERLAPPED>(job)))
	{
		InterlockedDecrement(&_queueSize);
		_log.Log(LogLevel::LEVEL_ERROR, L"PQCS failed. Error Code:%u", GetLastError());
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
			_log.Log(LogLevel::LEVEL_ERROR, L"GQCS failed. Error Code:%u", GetLastError());
			break;
		}

		if (key == KEY_QUIT)
			break;

		InterlockedDecrement(&_queueSize);

		IDBJob* job = reinterpret_cast<IDBJob*>(overlapped);

		bool isConnected = _db.Ping();
		if (!isConnected)
		{
			_db.Disconnect();
			isConnected = _db.Connect(_info);
		}

		if (!isConnected)
		{
			_log.Log(LogLevel::LEVEL_ERROR, L"job dropped. DB not connected");
		}
		else if (!job->Exec(_db))
		{
			_log.Log(LogLevel::LEVEL_ERROR, L"job failed. Error Code:%u %hs SQL:%hs", _db.ErrorNo(), _db.Error(), _db.LastQuery());
		}

		delete job;
	}

	mysql_thread_end();
}