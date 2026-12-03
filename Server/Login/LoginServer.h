#pragma once
#include "RedisClient.h"
#include "DBClient.h"
#include "CNetServer.h"
#include "CommonProtocol.h"
#include "LoginDBJob.h"
#include "LockFreeMemoryPoolTLS.h"
#include <Windows.h>
#include <unordered_map>
#include <mutex>
#include <shared_mutex>

#define LOGIN_TIMEOUT			40000	// 타임아웃 시간 40초
#define TIMEOUT_CHECK_INTERVAL	20000	// 타임아웃 검사 주기 20초
#define TICKET_TTL_SEC			30		// 티켓 만료 시간 30초

using AccountDB = DBClient<DBType::Account>;
using AuthRedis = RedisClient<RedisType::Auth>;

class SRWLock
{
public:
	SRWLock() { InitializeSRWLock(&_lock); }
	SRWLock(const SRWLock&) = delete;
	SRWLock& operator=(const SRWLock&) = delete;

	void lock() { AcquireSRWLockExclusive(&_lock); }
	void unlock() { ReleaseSRWLockExclusive(&_lock); }
	bool try_lock() { return TryAcquireSRWLockExclusive(&_lock) != 0; }
	void lock_shared() { AcquireSRWLockShared(&_lock); }
	void unlock_shared() { ReleaseSRWLockShared(&_lock); }
private:
	SRWLOCK _lock;
};

struct ServerInfo
{
	WCHAR ip[16];
	USHORT port;
};

struct LoginSession
{
	enum State : LONG
	{
		STATE_WAIT_REQ,		// accept만 함
		STATE_REQUESTED,	// 로그인 요청 받음
		STATE_COMPLETED,	// 로그인 응답 전송 완료
	};

	DWORD64 sessionID;
	ULONGLONG acceptTime;
	LONG state;

	void Init(DWORD64 id, ULONGLONG now)
	{
		sessionID = id;
		acceptTime = now;
		state = STATE_WAIT_REQ;
	}
};

class LoginServer : public CNetServer
{
public:
	bool Start(const CHAR* ip, SHORT port, DWORD workerCount, DWORD activeCount, BOOL nagle, DWORD maxSessionCount,
		const DBInfo& dbInfo, const RedisInfo& redisInfo, const ServerInfo& chatServerInfo);
	void Stop();

	enum DisconnectType
	{
		DISCONN_TIMEOUT,

		DISCONN_LOGIN_ALREADY,
		DISCONN_LOGIN_BAD_LENGTH,

		DISCONN_UNKNOWN_TYPE,

		DISCONN_TYPE_MAX
	};

	LONG64	GetLoginTotal() const { return _loginTotal; }
	LONG64	GetLoginSuccessTotal() const { return _loginSuccessTotal; }
	LONG	GetLoginWaitCount() const { return _loginWaitCount; }
	LONG64	GetCompleteTimeSum() const { return _completeTimeSum; }
	LONG64	GetDisconnectCount(DisconnectType type) const { return _disconnectCount[type]; }
	LONG64	GetSessionPoolUseCount() const { return _sessionPool.GetUseCount(); }
	DWORD	GetSessionPoolCapacity() const { return _sessionPool.GetCapacityCount(); }

private:
	// 가상함수 오버라이딩
	virtual bool OnConnectionRequest(char* ip, SHORT port) override;
	virtual void OnAccept(DWORD64 sessionID) override;
	virtual void OnRelease(DWORD64 sessionID) override;
	virtual void OnRecv(DWORD64 sessionID, Packet* packet) override;
	virtual void OnError(int errorCode, std::wstring errorMsg) override;

	// 타이머 스레드
	static unsigned int WINAPI TimerThread(LPVOID arg);
	void TimerThreadMain();

	void ProcessTimeout();

	// 패킷 처리
	void PacketProcLogin(LoginSession* session, Packet* packet);
	void mpResLogin(Packet* packet, BYTE status, INT64 accountNo, const WCHAR* id, const WCHAR* nickname);

	LoginSession* FindSession(DWORD64 sessionID);
	void DisconnectSession(DWORD64 sessionID, DisconnectType type);

private:
	ServerInfo _chatServerInfo = {};
	ServerInfo _gameServerInfo = {};

	std::unordered_map<DWORD64, LoginSession*> _sessionMap;
	SRWLock _sessionMapLock;
	jeongu::LockFreeMemoryPoolTLS<LoginSession> _sessionPool{ false, 5000, 0 };

	HANDLE _timerThread = NULL;
	bool _isRunning = false;

	alignas(64) volatile LONG64 _loginTotal = 0;
	alignas(64) volatile LONG64 _loginSuccessTotal = 0;
	alignas(64) volatile LONG	_loginWaitCount = 0;
	alignas(64) volatile LONG64 _completeTimeSum= 0;
	alignas(64) volatile LONG64 _disconnectCount[DISCONN_TYPE_MAX] = {};
};

