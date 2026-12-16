#include "LoginServer.h"
#include "CrashDump.h"
#include <process.h>
#include <stdio.h>
#include <vector>
#include <string>

bool LoginServer::Start(const CHAR* ip, SHORT port, DWORD workerCount, DWORD activeCount, BOOL nagle, DWORD maxSessionCount,
	const DBInfo& dbInfo, const RedisInfo& redisInfo, const ServerInfo& chatServerInfo)
{
	AccountDB::SetConnectInfo(dbInfo);
	AuthRedis::SetConnectInfo(redisInfo);
	_chatServerInfo = chatServerInfo;

	// DB 테스트 접속
	{
		DBConnection testDB;
		if (false == testDB.Connect(dbInfo.host.c_str(), dbInfo.user.c_str(), dbInfo.password.c_str(),
			dbInfo.database.c_str(), dbInfo.port))
		{
			printf("[Login] DB Connect test failed\n");
			return false;
		}
	}

	// Redis 테스트 접속
	AuthRedis::GetInstance().ping();

	_isRunning = true;

	if (false == CNetServer::Start(ip, port, workerCount, activeCount, nagle, maxSessionCount))
		return false;

	_timerThread = (HANDLE)_beginthreadex(NULL, 0, TimerThread, this, 0, NULL);
	return true;
}

void LoginServer::Stop()
{
	_isRunning = false;
	if (_timerThread != NULL)
	{
		WaitForSingleObject(_timerThread, INFINITE);
		CloseHandle(_timerThread);
		_timerThread = NULL;
	}

	CNetServer::Stop();

	WriteSRWLock writeLock(_sessionMapLock);
	for (auto& session : _sessionMap)
		_sessionPool.Free(session.second);
}


bool LoginServer::OnConnectionRequest(char* ip, SHORT port)
{
	return true;
}

void LoginServer::OnAccept(DWORD64 sessionID)
{
	LoginSession* session = _sessionPool.Alloc();
	session->Init(sessionID, GetTickCount64());

	WriteSRWLock writeLock(_sessionMapLock);
	_sessionMap[sessionID] = session;

	InterlockedIncrement(&_loginWaitCount);
}

void LoginServer::OnRelease(DWORD64 sessionID)
{
	LoginSession* session = nullptr;
	{
		WriteSRWLock writeLock(_sessionMapLock);
		auto iter = _sessionMap.find(sessionID);
		if (iter == _sessionMap.end())
			return;
		session = iter->second;
		_sessionMap.erase(iter);
	}

	// 응답 받지 못하고 끊긴 세션
	if (session->state != LoginSession::STATE_COMPLETED)
		InterlockedDecrement(&_loginWaitCount);

	_sessionPool.Free(session);
}

void LoginServer::OnRecv(DWORD64 sessionID, Packet* packet)
{
	LoginSession* session = FindSession(sessionID);
	if (session == nullptr)
		return;

	WORD type;
	(*packet) >> type;
	if (packet->IsFail())
	{
		DisconnectSession(sessionID, DISCONN_BAD_PACKET);
		return;
	}

	if (type == en_PACKET_CS_LOGIN_REQ_LOGIN) PacketProcLogin(session, packet);
	else DisconnectSession(sessionID, DISCONN_UNKNOWN_TYPE);
}

void LoginServer::OnError(int errorCode, std::wstring errorMsg)
{
}

unsigned int __stdcall LoginServer::TimerThread(LPVOID arg)
{
	static_cast<LoginServer*>(arg)->TimerThreadMain();
	return 0;
}

void LoginServer::TimerThreadMain()
{
	while (_isRunning)
	{
		Sleep(TIMEOUT_CHECK_INTERVAL);
		ProcessTimeout();
	}
}

void LoginServer::ProcessTimeout()
{
	ULONGLONG now = GetTickCount64();
	std::vector<DWORD64> disconnectSessionIds;
	{
		ReadSRWLock readLock(_sessionMapLock);
		for (auto& ref : _sessionMap)
		{
			LoginSession* session = ref.second;
			if (now - session->acceptTime >= LOGIN_TIMEOUT)
				disconnectSessionIds.push_back(session->sessionID);
		}
	}

	for (DWORD64 sid : disconnectSessionIds)
		DisconnectSession(sid, DisconnectType::DISCONN_TIMEOUT);
}

void LoginServer::PacketProcLogin(LoginSession* session, Packet* packet)
{
	// 중복 로그인 요청
	if (session->state != LoginSession::STATE_WAIT_REQ)
	{
		DisconnectSession(session->sessionID, DISCONN_LOGIN_ALREADY);
		return;
	}
	session->state = LoginSession::STATE_REQUESTED;

	INT64 accountNo;
	char sessionKey[SESSION_KEY_SIZE];	

	(*packet) >> accountNo;
	packet->GetData(sessionKey, sizeof(sessionKey));

	// 이상한 패킷
	if (packet->IsFail() || packet->GetDataSize() != 0)
	{
		DisconnectSession(session->sessionID, DISCONN_BAD_PACKET);
		return;
	}

	BYTE status = dfLOGIN_STATUS_FAIL;

	// 계정 인증
	DBSelectAccount selectAccount(accountNo, sessionKey);
	DBConnection* db = AccountDB::GetInstance();
	if (db == nullptr)
	{
		jeongu::CrashDump::Crash();
		return;
	}

	if (selectAccount.Exec(*db))
	{
		AuthRedis::GetInstance().set("ticket:" + std::to_string(accountNo), std::string(sessionKey, SESSION_KEY_SIZE),
			std::chrono::seconds(TICKET_TTL_SEC));
		status = dfLOGIN_STATUS_OK;
	}
	else if (db->ErrorNo() != 0)
	{
		jeongu::CrashDump::Crash();
		return;
	}

	Packet* resPacket = Packet::Alloc();
	mpResLogin(resPacket, status, accountNo, selectAccount.GetId(), selectAccount.GetNickname());
	SendPacket(session->sessionID, resPacket);
	Packet::Free(resPacket);

	session->state = LoginSession::STATE_COMPLETED;
	InterlockedDecrement(&_loginWaitCount);
	InterlockedAdd64(&_completeTimeSum, (LONG64)(GetTickCount64() - session->acceptTime));
	InterlockedIncrement64(&_loginTotal);
	if (status == dfLOGIN_STATUS_OK)
		InterlockedIncrement64(&_loginSuccessTotal);
}

void LoginServer::mpResLogin(Packet* packet, BYTE status, INT64 accountNo, const WCHAR* id, const WCHAR* nickname)
{
	(*packet) << (WORD)en_PACKET_CS_LOGIN_RES_LOGIN << accountNo << status;
	packet->PutData((char*)id, sizeof(WCHAR) * ID_MAX_SIZE);
	packet->PutData((char*)nickname, sizeof(WCHAR) * NICK_NAME_MAX_SIZE);
	packet->PutData((char*)_gameServerInfo.ip, sizeof(_gameServerInfo.ip));
	(*packet) << _gameServerInfo.port;
	packet->PutData((char*)_chatServerInfo.ip, sizeof(_chatServerInfo.ip));
	(*packet) << _chatServerInfo.port;
}

LoginSession* LoginServer::FindSession(DWORD64 sessionID)
{
	ReadSRWLock readLock(_sessionMapLock);
	auto iter = _sessionMap.find(sessionID);
	if (iter == _sessionMap.end())
		return nullptr;
	return iter->second;
}

void LoginServer::DisconnectSession(DWORD64 sessionID, DisconnectType type)
{
	if (Disconnect(sessionID))
		InterlockedIncrement64(&_disconnectCount[type]);
}
