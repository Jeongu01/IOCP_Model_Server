#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include "CNetServer.h"
#include <process.h>
#include "Utils.h"
#include "Profiler.h"
#include "CrashDump.h"

#pragma comment(lib, "winmm")

CNetServer::CNetServer() :
	_iocp(nullptr), _listenSock(INVALID_SOCKET), _isRunning(false), 
	_acceptThread(NULL), _frameThread(NULL),
	_sessions(nullptr), _sessionCount(0), _sessionIDGenerator(0), _log(L"NetServer"),
	_maxSessionCount(0), _nagle(TRUE),_acceptTotal(0), _recvMessageTotal(0), 
	_sendMessageTotal(0), _WSARecvTotal(0), _WSASendTotal(0)
{
}

CNetServer::~CNetServer()
{
	if (_isRunning)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"~CNetServer called while running");
		jeongu::CrashDump::Crash();
	}
}

bool CNetServer::Start(IocpCore& iocp, const CHAR* ip, SHORT port, BOOL nagle, DWORD maxSessionCount)
{
	if (maxSessionCount == 0 || maxSessionCount > NetSession::INDEX_MASK + 1)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Start failed. Invalid maxSessionCount:%u", maxSessionCount);
		return false;
	}

	if (iocp.IsRunning() == false)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Start failed. IocpCore not running");
		return false;
	}
	_iocp = &iocp;

	WSADATA wsa;
	int  wsaErr = WSAStartup(MAKEWORD(2, 2), &wsa);
	if (wsaErr != 0)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"WSAStartup failed. Error Code:%d", wsaErr);
		return false;
	}

	_maxSessionCount = maxSessionCount;
	_nagle = nagle;

	// 리슨 소켓 생성
	_listenSock = socket(AF_INET, SOCK_STREAM, 0);
	if (_listenSock == INVALID_SOCKET) 
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"socket failed. Error Code:%d", WSAGetLastError());
		return false;
	}

	SOCKADDR_IN serveraddr;
	ZeroMemory(&serveraddr, sizeof(serveraddr));
	serveraddr.sin_family = AF_INET;
	serveraddr.sin_addr.s_addr = inet_addr(ip);
	serveraddr.sin_port = htons(port);

	// bind
	if (bind(_listenSock, (SOCKADDR*)&serveraddr, sizeof(serveraddr)) == SOCKET_ERROR)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"bind failed. ip:%hs port:%u Error Code:%d", ip, (USHORT)port, WSAGetLastError());
		return false;
	}

	// listen
	if (listen(_listenSock, SOMAXCONN) == SOCKET_ERROR)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"listen failed. Error Code:%d", WSAGetLastError());
		return false;
	}

	// NetSession 배열 세팅
	_sessions = new NetSession[_maxSessionCount];
	for (int i = (int)_maxSessionCount - 1; i >= 0; i--)
		_indexStack.Push((DWORD)i);

	_isRunning = true;

	// 모니터링 시작
	_performanceMonitor = std::make_unique<PerformanceMonitor>();
	if (_monitorClient.IsEnabled() && _monitorClient.Start(iocp) == false)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Monitor Client start failed.");
		return false;
	}

	// Accept 스레드 생성
	_acceptThread = (HANDLE)_beginthreadex(NULL, 0, AcceptThread, this, 0, NULL);
	if (_acceptThread == NULL) 
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Accept thread create failed. Error Code:%d", errno);
		return false;
	}

	// 프레임 스레드 생성
	timeBeginPeriod(1);
	_frameThread = (HANDLE)_beginthreadex(NULL, 0, FrameThread, this, 0, NULL);
	if (_frameThread == NULL) 
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Frame thread create failed. Error Code:%d", errno);
		return false;
	}

	_log.Log(LogLevel::LEVEL_SYSTEM, 
		L"NetServer Start. ip:%hs port:%u nagle:%d maxSession:%u group:%zu",
		ip, (USHORT)port, nagle, maxSessionCount, _groups.size());
	return true;
}

void CNetServer::Stop()
{
	if (_isRunning == false)
		return;

	_isRunning = false;
	_log.Log(LogLevel::LEVEL_SYSTEM, L"NetServer Stop Begin.");

	// 리슨 소켓 닫기
	if (_listenSock != INVALID_SOCKET)
	{
		closesocket(_listenSock);
		_listenSock = INVALID_SOCKET;
	}
	
	// Accept 스레드 종료
	if (_acceptThread != NULL)
	{
		WaitForSingleObject(_acceptThread, INFINITE);
		CloseHandle(_acceptThread);
		_acceptThread = NULL;
	}

	// 프레임 스레드 종료
	if (_frameThread != NULL)
	{
		WaitForSingleObject(_frameThread, INFINITE);
		CloseHandle(_frameThread);
		_frameThread = NULL;
		timeEndPeriod(1);
	}

	// 모니터링 종료
	_monitorClient.Stop();
	_performanceMonitor.reset();

	// 남은 세션 끊기
	for (DWORD i = 0; i < _maxSessionCount; i++)
		Disconnect(_sessions[i].sessionID);

	while (_sessionCount > 0)
		Sleep(1);

	// 그룹 종료 대기
	bool isAllGroupIdle;
	do
	{
		isAllGroupIdle = true;
		for (CGroup* group : _groups)
		{
			if (group->_state != CGroup::STATE_IDLE)
			{
				isAllGroupIdle = false;
				Sleep(1);
				break;
			}
		}
	} while (!isAllGroupIdle);

	// 자원 정리
	delete[] _sessions;
	_sessions = nullptr;

	_iocp = nullptr;

	WSACleanup();
	_log.Log(LogLevel::LEVEL_SYSTEM, L"NetServer Stop End.");
}

int CNetServer::GetSessionCount()
{
	return _sessionCount;
}

bool CNetServer::Disconnect(DWORD64 sessionID)
{
	NetSession* session = AcquireSession(sessionID);
	if (session == nullptr)
		return false;

	bool isFirst = DisconnectSession(session);

	ReturnSession(session);
	return isFirst;
}

bool CNetServer::SendPacket(DWORD64 sessionID, Packet* packet)
{
	NetSession* session = AcquireSession(sessionID);
	if (session == nullptr)
		return false;

	packet->SetNetHeader();
	packet->AddRef();
	session->sendQ.Enqueue(packet);

	if (InterlockedExchange(&session->isSending, TRUE) == FALSE)
	{
		if (_iocp->Post(this, &session->sendReqOverlapped.overlapped, 0) == false)
		{
			_log.Log(LogLevel::LEVEL_ERROR, L"Post(SEND_REQ) failed. sessionID:%llu", sessionID);
			jeongu::CrashDump::Crash();
		}
		return true;
	}

	ReturnSession(session);
	return true;
}

// 그룹
void CNetServer::RegisterGroup(CGroup* group, DWORD frameInterval)
{
	if (_isRunning)	// 동적 그룹 추가할 때 지우기
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"RegisterGroup called whlile running");
		jeongu::CrashDump::Crash();
	}

	group->_server = this;
	group->_frameInterval = frameInterval;
	if (frameInterval != 0)
	{
		DWORD64 now = GetTimeMs();
		group->_lastUpdateTick = now;
		group->_nextFrameTick = now + frameInterval;
	}
	_groups.push_back(group);
}

bool CNetServer::MoveGroup(DWORD64 sessionID, CGroup* target, CGroup* caller)
{
	NetSession* session = AcquireSession(sessionID);
	if (session == nullptr)
		return false;

	if (target == nullptr					// nullptr로 이동 막음
		|| session->group != caller			// 다른 그룹의 세션 이동 막음
		|| session->targetGroup != nullptr	// 중복 이동 막음
		|| target == session->group)		// 제자리 이동 막음
	{
		ReturnSession(session);
		return false;
	}

	if (caller != NONE_GROUP)
		caller->_moveMembers.push_back(session);
	session->targetGroup = target;

	ReturnSession(session);
	return true;
}

void CNetServer::SetMonitor(const MonitorConfig& config)
{
	if (_isRunning)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"SetMonitor called while running");
		jeongu::CrashDump::Crash();
	}

	_monitorClient.SetConfig(config);
}

unsigned int __stdcall CNetServer::AcceptThread(LPVOID arg)
{
	CNetServer* server = (CNetServer*)arg;
	server->AcceptThreadMain();
	return 0;
}

void CNetServer::AcceptThreadMain()
{
	SOCKET client_sock;
	SOCKADDR_IN clientaddr;
	int addrlen;

	while (_isRunning)
	{
		addrlen = sizeof(clientaddr);
		client_sock = accept(_listenSock, (SOCKADDR*)&clientaddr, &addrlen);
		if (client_sock == INVALID_SOCKET)
		{
			if (_isRunning)
				_log.Log(LogLevel::LEVEL_ERROR, L"accept failed. Accept thread exit. Error Code:%d", WSAGetLastError());
			break;
		}
		_acceptTotal++;

		// IP 및 포트 획득
		char* ipStr = inet_ntoa(clientaddr.sin_addr);
		USHORT port = ntohs(clientaddr.sin_port);

		// 빈 세션 index 획득. 없으면 최대 접속자 수 초과
		DWORD index;
		if (_indexStack.Pop(&index) == false)
		{
			_log.Log(LogLevel::LEVEL_DEBUG, L"accept rejected. session full. ip:%hs port:%u", ipStr, port);
			closesocket(client_sock);
			continue;
		}

		// IP 필터링
		if (OnConnectionRequest(ipStr, port) == false)
		{
			_log.Log(LogLevel::LEVEL_DEBUG, L"accept rejected by OnConnectionRequest. ip:%hs port:%u", ipStr, port);
			_indexStack.Push(index);
			closesocket(client_sock);
			continue;
		}

		// 링거 설정
		LINGER linger;
		linger.l_onoff = 1;
		linger.l_linger = 0;
		setsockopt(client_sock, SOL_SOCKET, SO_LINGER, (const char*)&linger, sizeof(linger));

		// 커널 버퍼 복사 단계를 제거하기 위한 송신 버퍼 크기 0으로 변경
		//int sendBufSize = 0;
		//setsockopt(client_sock, SOL_SOCKET, SO_SNDBUF, (const char*)&sendBufSize, sizeof(sendBufSize));

		// Nagle 설정
		if (_nagle == FALSE)
		{
			int optval = 1;
			setsockopt(client_sock, IPPROTO_TCP, TCP_NODELAY, (const char*)&optval, sizeof(optval));
		}

		NetSession* session = &_sessions[index];
		DWORD64 sessionID = (++_sessionIDGenerator << NetSession::INDEX_BITS) | index;
		session->Init(client_sock, sessionID, ipStr, port);

		InterlockedIncrement(&session->ioCount);	// Accept 몫 참조 카운트
		InterlockedAnd(&session->ioCount, ~NetSession::RELEASE_FLAG);
		InterlockedIncrement(&_sessionCount);

		if (_iocp->RegisterHandle((HANDLE)client_sock, this) == false)
		{
			_log.Log(LogLevel::LEVEL_ERROR, L"Register Handle failed. sessionID:%llu ip:%hs port:%u",
				sessionID, ipStr, port);
			jeongu::CrashDump::Crash();
		}

		OnAccept(sessionID);

		// 첫 WSARecv
		RecvPost(session);

		ReturnSession(session);
	}
}

void CNetServer::OnCompletion(OVERLAPPED* overlapped, DWORD transferred, DWORD error)
{
	NetOverlapped* netOverlapped = (NetOverlapped*)overlapped;
	NetSession* session;

	switch (netOverlapped->type)
	{
	case NetCompletionType::RECV:
		session = CONTAINING_RECORD(netOverlapped, NetSession, recvOverlapped);
		if (error != 0 || transferred == 0)	// 에러 및 끊김 처리
			ReturnSession(session);
		else
		{
			PRO_SCOPE(L"NetServer - RecvProc");
			RecvProc(session, transferred);
		}
		break;
	case NetCompletionType::SEND:
		session = CONTAINING_RECORD(netOverlapped, NetSession, sendOverlapped);
		if (error != 0 || transferred == 0)	// 에러 및 끊김 처리
			ReturnSession(session);
		else
		{
			PRO_SCOPE(L"NetServer - SendProc");
			SendProc(session, transferred);
		}
		break;
	case NetCompletionType::SEND_REQ:
	{
		PRO_SCOPE(L"NetServer - SendReq");
		session = CONTAINING_RECORD(netOverlapped, NetSession, sendReqOverlapped);
		SendPost(session);
		ReturnSession(session);	// SendPacket에서 쥔 참조 반납
		break;
	}
	case NetCompletionType::GROUP_EXEC:
	{
		PRO_SCOPE(L"NetServer - GroupProc");
		GroupProc(CONTAINING_RECORD(netOverlapped, CGroup, _groupExecOverlapped));
		break;
	}
	case NetCompletionType::MONITOR:
	{
		PRO_SCOPE(L"NetServer - MonitorProc");
		MonitorProc();
		break;
	}
	default:
		_log.Log(LogLevel::LEVEL_ERROR, L"Unknown completion type:%d", (int)netOverlapped->type);
		jeongu::CrashDump::Crash();
		break;
	}
}

unsigned int __stdcall CNetServer::FrameThread(LPVOID arg)
{
	CNetServer* server = (CNetServer*)arg;
	server->FrameThreadMain();
	return 0;
}

void CNetServer::FrameThreadMain()
{
	while (_isRunning)
	{
		DWORD64 now = GetTimeMs();
		DWORD64 wait = 100;

		if (_monitorClient.IsEnabled())
		{
			if (now >= _monitorClient._nextCollectTick)
			{
				RequestMonitor();
				_monitorClient.UpdateTick(now);
			}
			wait = min(wait, _monitorClient._nextCollectTick - now);
		}

		for (CGroup* group : _groups)
		{
			if (group->_frameInterval == 0)
				continue;

			DWORD64 next = group->_nextFrameTick;
			if (now >= next)
			{
				if (group->_state == CGroup::STATE_IDLE)	// 쉬는 그룹만 깨움
					RequestGroupExec(group);
				wait = 1;
			}
			else if (wait > next - now)
			{
				wait = next - now;
			}
		}

		Sleep((DWORD)wait);
	}
}

NetSession* CNetServer::AcquireSession(DWORD64 sessionID)
{
	DWORD index = (DWORD)(sessionID & NetSession::INDEX_MASK);
	if (index >= _maxSessionCount)
		return nullptr;

	NetSession* session = &_sessions[index];

	LONG ioCount = InterlockedIncrement(&session->ioCount);

	if ((ioCount & NetSession::RELEASE_FLAG) != 0 || session->sessionID != sessionID)
	{
		ReturnSession(session);
		return nullptr;
	}

	return session;
}

void CNetServer::ReturnSession(NetSession* session)
{
	if (InterlockedDecrement(&session->ioCount) == 0)
		ReleaseSession(session);
}

void CNetServer::ReleaseSession(NetSession* session)
{
	if (InterlockedCompareExchange(&session->ioCount, NetSession::RELEASE_FLAG, 0) != 0)
		return;

	closesocket(session->sock);

	for (int i = 0; i < session->sendingCount; i++)
		Packet::Free(session->sendingPackets[i]);
	session->sendingCount = 0;

	Packet* packet;
	while (session->sendQ.Dequeue(packet))
		Packet::Free(packet);

	if (session->group == NONE_GROUP)	// NONE_GROUP 세션
	{
		InterlockedDecrement(&_sessionCount);
		OnRelease(session->sessionID);
		_indexStack.Push((DWORD)(session - _sessions));
	}
	else	// 그룹 세션 : 그룹 깨우기
	{
		CGroup* group = session->MarkReleasing();
		RequestGroupExec(group);
	}
}

bool CNetServer::DisconnectSession(NetSession* session)
{
	if (InterlockedExchange(&session->isDisconnecting, TRUE) == TRUE)
		return false;

	CancelIoEx((HANDLE)session->sock, nullptr);
	return true;
}

/*
* 그룹
*/

void CNetServer::RequestGroupExec(CGroup* group)
{
	LONG oldState = InterlockedOr(&group->_state, CGroup::STATE_PENDING);

	// Running, Pending 둘 다 없으면 PQCS
	if (0 != (oldState & (CGroup::STATE_PENDING | CGroup::STATE_RUNNING)))
		return;

	if (_iocp->Post(this, &group->_groupExecOverlapped.overlapped, 0) == false)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Post(GROUP_EXEC) failed.");
		jeongu::CrashDump::Crash();
	}
}

void CNetServer::GroupProc(CGroup* group)
{
	while(true)
	{
		InterlockedExchange(&group->_state, CGroup::STATE_RUNNING);

		group->Run();

		// 그룹 이동
		for (NetSession* session : group->_moveMembers)
			EnterGroup(session);
		group->_moveMembers.clear();

		// 세션 반환
		for (NetSession* session : group->_releaseMembers)
		{
			InterlockedDecrement(&_sessionCount);
			_indexStack.Push((DWORD)(session - _sessions));
		}
		group->_releaseMembers.clear();

		// 그룹 실행 되는 동안 요청이 들어왔으면 반복
		if (InterlockedCompareExchange(&group->_state, CGroup::STATE_IDLE, CGroup::STATE_RUNNING)
			== CGroup::STATE_RUNNING)
			break;
	}
}

void CNetServer::EnterGroup(NetSession* session)
{
	CGroup* target = session->targetGroup;
	session->targetGroup = nullptr;
	session->group = target;

	target->_enterQ.Enqueue(session);
	RequestGroupExec(target);
}

/*
* 송수신
*/

void CNetServer::RecvProc(NetSession* session, DWORD cbTransferred)
{
	session->recvBuffer.MoveRear(cbTransferred);

	LONG64 recvCount = 0;
	Packet* packet;

	if (session->group == NONE_GROUP)	// NONE_GROUP 세션 : 바로 OnRecv
	{
		while (ParsePacket(session, packet) == true)
		{
			// 그룹 이동 발생 시 이후 패킷 폐기
			if (session->targetGroup == nullptr)
			{
				PRO_SCOPE(L"None Group - OnRecv");
				OnRecv(session->sessionID, packet);
			}
			Packet::Free(packet);
			recvCount++;
		}

		if (session->targetGroup != nullptr)
			EnterGroup(session);
	}
	else	// 그룹 세션 : 큐에 넣고 그룹 깨우기
	{
		while (ParsePacket(session, packet) == true)
		{
			session->recvQ.Enqueue(packet);
			recvCount++;
		}

		if (recvCount > 0)
			RequestGroupExec(session->group);
	}

	InterlockedAdd64(&_recvMessageTotal, recvCount);
	RecvPost(session);
	ReturnSession(session);
}

void CNetServer::SendProc(NetSession* session, DWORD cbTransferred)
{
	InterlockedAdd64(&_sendMessageTotal, session->sendingCount);

	for (int i = 0; i < session->sendingCount; i++)
		Packet::Free(session->sendingPackets[i]);
	session->sendingCount = 0;

	SendPost(session);

	ReturnSession(session);
}

void CNetServer::RecvPost(NetSession* session)
{
	WSABUF wsabuf[2];
	DWORD flags = 0;
	int recvQFreeSize = session->recvBuffer.GetFreeSize();
	int recvQDirectSize = session->recvBuffer.DirectEnqueueSize();

	wsabuf[0].buf = session->recvBuffer.GetRearBufferPtr();
	wsabuf[0].len = recvQDirectSize;
	int bufCount = 1;

	if (recvQFreeSize > recvQDirectSize)
	{
		wsabuf[1].buf = session->recvBuffer.GetBufferPtr();
		wsabuf[1].len = recvQFreeSize - recvQDirectSize;
		bufCount = 2;
	}

	if (session->isDisconnecting == TRUE)
		return;

	InterlockedIncrement(&session->ioCount);

	ZeroMemory(&session->recvOverlapped.overlapped, sizeof(OVERLAPPED));
	int retval = WSARecv(session->sock, wsabuf, bufCount, NULL, &flags, (OVERLAPPED*)&session->recvOverlapped, NULL);
	InterlockedIncrement64(&_WSARecvTotal);
	if (retval == SOCKET_ERROR)
	{
		int errCode = WSAGetLastError();
		if (errCode != WSA_IO_PENDING)
		{
			if (session->isDisconnecting == FALSE
				&& errCode != WSAECONNRESET)
			{
				_log.Log(LogLevel::LEVEL_ERROR, L"WSARecv failed. Error Code:%d sessionID:%llu ip:%hs", errCode, session->sessionID, session->ip);
				jeongu::CrashDump::Crash();
			}
			ReturnSession(session);
			return;
		}
	}

	if (session->isDisconnecting == TRUE)
		CancelIoEx((HANDLE)session->sock, (LPOVERLAPPED)&session->recvOverlapped);
}

void CNetServer::SendPost(NetSession* session)
{
	while (true)
	{
		if (session->sendQ.GetSize() > 0)
			break;

		InterlockedExchange(&session->isSending, FALSE);
		if (session->sendQ.GetSize() == 0)
			return;

		if (InterlockedExchange(&session->isSending, TRUE) == TRUE)
			return;
	}

	WSABUF wsabuf[NetSession::MAX_SEND_PACKET];
	int count = 0;
	Packet* packet;
	while (count < NetSession::MAX_SEND_PACKET
		&& session->sendQ.Dequeue(packet))
	{
		session->sendingPackets[count] = packet;
		wsabuf[count].buf = packet->GetSendPtr();
		wsabuf[count].len = (ULONG)packet->GetSendSize();
		count++;
	}
	session->sendingCount = count;

	if (session->isDisconnecting == TRUE)
		return;

	InterlockedIncrement(&session->ioCount);
	ZeroMemory(&session->sendOverlapped.overlapped, sizeof(OVERLAPPED));
	int retval = WSASend(session->sock, wsabuf, count, NULL, 0, (OVERLAPPED*)&session->sendOverlapped, NULL);
	InterlockedIncrement64(&_WSASendTotal);
	if (retval == SOCKET_ERROR)
	{
		int errCode = WSAGetLastError();
		if (errCode != WSA_IO_PENDING)
		{
			if (session->isDisconnecting == FALSE
				&& errCode != WSAECONNRESET 
				&& errCode != WSAECONNABORTED)
			{
				_log.Log(LogLevel::LEVEL_ERROR, L"WSASend failed. Error Code:%d sessionID:%llu ip:%hs", errCode, session->sessionID, session->ip);
				jeongu::CrashDump::Crash();
			}
			ReturnSession(session);
			return;
		}
	}

	if (session->isDisconnecting == TRUE)
		CancelIoEx((HANDLE)session->sock, (LPOVERLAPPED)&session->sendOverlapped);
}

bool CNetServer::ParsePacket(NetSession* session, Packet*& packet)
{
	int useSize = session->recvBuffer.GetUseSize();
	if (useSize < sizeof(NetServerHeader))
		return false;

	NetServerHeader header;
	session->recvBuffer.Peek((char*)&header, sizeof(header));

	// 패킷 코드 불일치
	if (header._byteCode != Packet::PACKET_CODE)
	{
		if (DisconnectSession(session))
		{
			InterlockedIncrement64(&_netDisconnCount[NetDisconnectType::NET_DISCONN_BAD_CODE]);

			char dump[NetSession::RECV_BUFFER_SIZE];
			int dumpLen = session->recvBuffer.Peek(dump, useSize);
			_log.LogHex(LogLevel::LEVEL_DEBUG, (BYTE*)dump, dumpLen,
				L"Bad packet code:0x%02X sessionID:%llu ip:%hs", 
				header._byteCode, session->sessionID, session->ip);
		}
		return false;
	}

	// 수신 길이 초과
	if (header._len > Packet::eBUFFER_DEFAULT)
	{
		if (DisconnectSession(session))
		{
			InterlockedIncrement64(&_netDisconnCount[NetDisconnectType::NET_DISCONN_BAD_LENGTH]);

			char dump[NetSession::RECV_BUFFER_SIZE];
			int dumpLen = session->recvBuffer.Peek(dump, useSize);
			_log.LogHex(LogLevel::LEVEL_DEBUG, (BYTE*)dump, dumpLen,
				L"Bad packet length:%u (max:%d) sessionID:%llu ip:%hs",
				header._len, Packet::eBUFFER_DEFAULT, session->sessionID, session->ip);
		}
		return false;
	}

	// 아직 다 받지 못함
	if (useSize < sizeof(header) + header._len)
		return false;

	Packet* recvPacket = Packet::Alloc();
	session->recvBuffer.Dequeue(recvPacket->GetBufferPtr(), sizeof(header) + header._len);
	recvPacket->MoveWritePos(header._len);

	// checksum 불일치
	if (recvPacket->Decode() == false)
	{
		if (DisconnectSession(session))
		{
			InterlockedIncrement64(&_netDisconnCount[NetDisconnectType::NET_DISCONN_BAD_CHECKSUM]);

			_log.LogHex(LogLevel::LEVEL_DEBUG, (BYTE*)recvPacket->GetBufferPtr(), (int)(sizeof(header) + header._len),
				L"Bad checksum. sessionID:%llu ip:%hs", session->sessionID, session->ip);
		}
		Packet::Free(recvPacket);
		return false;
	}

	packet = recvPacket;
	return true;
}

// 모니터링
void CNetServer::RequestMonitor()
{
	if (InterlockedExchange(&_monitorClient._isCollecting, TRUE) == TRUE)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Monitor skipped. Previous MonitorProc not finished");
		return;
	}

	if (_iocp->Post(this, &_monitorClient._monitorOverlapped.overlapped, 0) == false)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Post(MONITOR) failed.");
		jeongu::CrashDump::Crash();
	}
}

void CNetServer::MonitorProc()
{
	_performanceMonitor->Update();
	MonitorCollector& collector = _monitorClient.BeginCollect();
	OnMonitor(collector, *_performanceMonitor);
	_monitorClient.EndCollect();

}
