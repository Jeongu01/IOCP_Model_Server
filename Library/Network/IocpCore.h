#pragma once

#include <Winsock2.h>
#include <vector>
#include "Logger.h"

class IIocpHandler
{
public:
	virtual void OnCompletion(OVERLAPPED* overlapped, DWORD transferred, DWORD error) = 0;
};

class IocpCore
{
public:
	IocpCore();
	~IocpCore();

	IocpCore(const IocpCore&) = delete;
	IocpCore& operator=(const IocpCore&) = delete;

	/**
	 * @brief IOCP 생성 및 워커 스레드 시작
	 * @param (worketCount)워커스레드 생성수 (activeCount)워커스레드 러닝수
	 * @return (bool)성공 여부
	 */
	bool Start(DWORD workerCount, DWORD activeCount);
	void Stop();

	/**
	 * @brief 핸들을 IOCP에 등록
	 */
	bool RegisterHandle(HANDLE handle, IIocpHandler* handler);

	/**
	 * @brief PQCS 호출
	 */
	bool Post(IIocpHandler* handler, OVERLAPPED* overlapped, DWORD transferred);

	bool IsRunning() const { return _isRunning; }

private:
	static unsigned int WINAPI WorkerThread(LPVOID arg);
	void WorkerThreadMain();

private:
	HANDLE _hcp;
	std::vector<HANDLE> _threads;
	volatile bool _isRunning;

	Logger _log;
};