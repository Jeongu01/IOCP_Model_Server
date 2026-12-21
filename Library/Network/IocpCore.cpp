#include "IocpCore.h"
#include "CrashDump.h"
#include <process.h>

IocpCore::IocpCore() : _hcp(NULL), _isRunning(false), _log(L"IocpCore")
{
}

IocpCore::~IocpCore()
{
	if (_isRunning)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"~IocpCore called while running");
		jeongu::CrashDump::Crash();
	}
}

bool IocpCore::Start(DWORD workerCount, DWORD activeCount)
{
	if (_isRunning)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Start failed. Already running");
		return false;
	}

	if (workerCount == 0)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Start failed. Invalid workerCount:%u", workerCount);
		return false;
	}

	// IOCP 생성
	_hcp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, activeCount);
	if (_hcp == NULL)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"CreateIoCompletionPort failed. Error Code:%d", GetLastError());
		return false;
	}

	_isRunning = true;

	// 워커 스레드 생성
	for (unsigned int i = 0; i < workerCount; i++)
	{
		HANDLE hWorkerThread = (HANDLE)_beginthreadex(NULL, 0, WorkerThread, this, 0, NULL);
		if (hWorkerThread == NULL)
		{
			_log.Log(LogLevel::LEVEL_ERROR, L"Worker thread create failed. index:%d Error Code:%d", i, errno);
			Stop();
			return false;
		}
		_threads.push_back(hWorkerThread);
	}

	_log.Log(LogLevel::LEVEL_SYSTEM, L"IocpCore Start. worker:%u active:%u", workerCount, activeCount);
	return true;
}

void IocpCore::Stop()
{
	if (_isRunning == false)
		return;

	_isRunning = false;

	for (int i = 0; i < _threads.size(); i++)
	{
		if (FALSE == PostQueuedCompletionStatus(_hcp, 0, 0, 0))
		{
			_log.Log(LogLevel::LEVEL_ERROR, L"PQCS(QUIT) failed. Error Code:%u", GetLastError());
			jeongu::CrashDump::Crash();
		}
	}

	WaitForMultipleObjects((DWORD)_threads.size(), _threads.data(), TRUE, INFINITE);
	for (HANDLE hThread : _threads)
		CloseHandle(hThread);
	_threads.clear();

	CloseHandle(_hcp);
	_hcp = NULL;

	_log.Log(LogLevel::LEVEL_SYSTEM, L"IocpCore Stop");
}

bool IocpCore::RegisterHandle(HANDLE handle, IIocpHandler* handler)
{
	if (_isRunning == false)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Register Handle failed. Not running");
		return false;
	}

	if (handler == nullptr)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Register Handle failed. handler is nullptr");
		return false;
	}

	if (CreateIoCompletionPort(handle, _hcp, (ULONG_PTR)handler, 0) == NULL)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Register Handle failed. Error Code:%u", GetLastError());
		return false;
	}

	return true;
}

bool IocpCore::Post(IIocpHandler* handler, OVERLAPPED* overlapped, DWORD transferred)
{
	if (handler == nullptr || overlapped == nullptr)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Post failed. handler or overlapped is nullptr");
		return false;
	}

	if (FALSE == PostQueuedCompletionStatus(_hcp, transferred, (ULONG_PTR)handler, overlapped))
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"PQCS failed. Error Code:%u", GetLastError());
		return false;
	}

	return true;
}

unsigned int __stdcall IocpCore::WorkerThread(LPVOID arg)
{
	IocpCore* core = (IocpCore*)arg;
	core->WorkerThreadMain();
	return 0;
}

void IocpCore::WorkerThreadMain()
{
	BOOL retval;

	while (1)
	{
		DWORD error = 0;

		DWORD cbTransferred = 0;
		ULONG_PTR CompletionKey = 0;
		OVERLAPPED* overlapped = nullptr;
		retval = GetQueuedCompletionStatus(_hcp, &cbTransferred, &CompletionKey, &overlapped, INFINITE);
		if (retval == FALSE)
			error = GetLastError();

		// 종료 처리
		if (retval == TRUE && cbTransferred == 0 && CompletionKey == 0 && overlapped == 0)
			break;

		if (overlapped == nullptr)
		{
			_log.Log(LogLevel::LEVEL_ERROR, L"GQCS failed. Error Code:%u", error);
			jeongu::CrashDump::Crash();
			continue;
		}

		if (CompletionKey == 0)
		{
			_log.Log(LogLevel::LEVEL_ERROR, L"Completion without handler. Error Code:%u", error);
			jeongu::CrashDump::Crash();
			continue;
		}

		IIocpHandler* handler = (IIocpHandler*)CompletionKey;
		handler->OnCompletion(overlapped, cbTransferred, error);
	}
}