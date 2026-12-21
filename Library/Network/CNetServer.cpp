#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include "CNetServer.h"
#include <process.h>
#include "Utils.h"
#include "Profiler.h"

#pragma comment(lib, "winmm")

static MyOverlapped s_sendRequestedOverlapped(CompletionType::SEND_REQ);
static MyOverlapped s_groupExecOverlapped(CompletionType::GROUP_EXEC);

CNetServer::CNetServer() :
	_hcp(NULL), _listenSock(INVALID_SOCKET), _isRunning(false), 
	_acceptThread(NULL), _frameThread(NULL),
	_sessions(nullptr), _sessionCount(0), _sessionIDGenerator(0), 
	_maxSessionCount(0), _nagle(TRUE),_acceptTotal(0), _recvMessageTotal(0), 
	_sendMessageTotal(0), _WSARecvTotal(0), _WSASendTotal(0), _log(L"NetLib")
{
}

CNetServer::~CNetServer()
{
	if (_isRunning)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"~CNetServer called while running");
		__debugbreak();
	}
}

bool CNetServer::Start(const CHAR* ip, SHORT port, DWORD workerCount, DWORD activeCount, BOOL nagle, DWORD maxSessionCount)
{
	if (maxSessionCount == 0 || maxSessionCount > NetSession::INDEX_MASK + 1)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Start failed. Invalid maxSessionCount:%u", maxSessionCount);
		return false;
	}

	WSADATA wsa;
	int  wsaErr = WSAStartup(MAKEWORD(2, 2), &wsa);
	if (wsaErr != 0)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"WSAStartup failed. Error Code:%d", wsaErr);
		return false;
	}

	_maxSessionCount = maxSessionCount;
	_nagle = nagle;

	// IOCP 생성
	_hcp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, activeCount);
	if (_hcp == NULL) 
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"CreateIoCompletionPort failed. Error Code:%d", GetLastError());
		return false;
	}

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

	// Accept 스레드 생성
	_acceptThread = (HANDLE)_beginthreadex(NULL, 0, AcceptThread, this, 0, NULL);
	if (_acceptThread == NULL) 
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Accept thread create failed. Error Code:%d", errno);
		return false;
	}

	// 워커 스레드 생성
	for (unsigned int i = 0; i < workerCount; i++)
	{
		HANDLE hWorkerThread = (HANDLE)_beginthreadex(NULL, 0, WorkerThread, this, 0, NULL);
		if (hWorkerThread == NULL) 
		{
			_log.Log(LogLevel::LEVEL_ERROR, L"Worker thread create failed. index:%d Error Code:%d", i, errno);
			return false;
		}
		_threads.push_back(hWorkerThread);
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
		L"NetServer Start. ip:%hs port:%u worker:%u active:%u nagle:%d maxSession:%u group:%zu",
		ip, (USHORT)port, workerCount, activeCount, nagle, maxSessionCount, _groups.size());
	return true;
}

void CNetServer::Stop()
{
	if (_isRunning == false)
		return;

	_isRunning = false;
	_log.Log(LogLevel::LEVEL_SYSTEM, L"Stop Begin.");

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

	// 남은 세션 끊기
	for (DWORD i = 0; i < _maxSessionCount; i++)
		Disconnect(_sessions[i].sessionID);

	while (_sessionCount > 0)
		Sleep(1);

	// 워커 스레드 종료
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

	for (int i = 0; i < _threads.size(); i++)
		PostQueuedCompletionStatus(_hcp, 0, 0, 0);
	WaitForMultipleObjects((DWORD)_threads.size(), _threads.data(), TRUE, INFINITE);
	for (HANDLE hThread : _threads)
		CloseHandle(hThread);
	_threads.clear();

	// 자원 정리
	delete[] _sessions;
	_sessions = nullptr;

	if (_hcp != NULL)
	{
		CloseHandle(_hcp);
		_hcp = NULL;
	}

	WSACleanup();
	_log.Log(LogLevel::LEVEL_SYSTEM, L"Stop End.");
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
		if (FALSE == PostQueuedCompletionStatus(_hcp, 0, (ULONG_PTR)session, (LPOVERLAPPED)&s_sendRequestedOverlapped))
		{
			DWORD errCode = GetLastError();
			_log.Log(LogLevel::LEVEL_ERROR, L"PQCS(SEND_REQ) failed. Error Code:%d sessionID:%llu", errCode, sessionID);
			__debugbreak();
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
		__debugbreak();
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
		SHORT port = ntohs(clientaddr.sin_port);

		// 빈 세션 index 획득. 없으면 최대 접속자 수 초과
		DWORD index;
		if (_indexStack.Pop(&index) == false)
		{
			_log.Log(LogLevel::LEVEL_DEBUG, L"accept rejected. session full. ip:%hs port:%u", ipStr, (USHORT)port);
			closesocket(client_sock);
			continue;
		}

		// IP 필터링
		if (OnConnectionRequest(ipStr, port) == false)
		{
			_log.Log(LogLevel::LEVEL_DEBUG, L"accept rejected by OnConnectionRequest. ip:%hs port:%u", ipStr, (USHORT)port);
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

		CreateIoCompletionPort((HANDLE)client_sock, _hcp, sessionID, 0);

		OnAccept(sessionID);

		// 첫 WSARecv
		RecvPost(session);

		ReturnSession(session);
	}
}

unsigned int __stdcall CNetServer::WorkerThread(LPVOID arg)
{
	CNetServer* server = (CNetServer*)arg;
	server->WorkerThreadMain();
	return 0;
}

void CNetServer::WorkerThreadMain()
{
	int retval;

	while (1)
	{
		DWORD cbTransferred = -1;
		DWORD64 CompletionKey = -1;
		MyOverlapped* overlapped;
		retval = GetQueuedCompletionStatus(_hcp, &cbTransferred, (PULONG_PTR)&CompletionKey, (LPOVERLAPPED*)&overlapped, INFINITE);

		// 종료 처리
		if (cbTransferred == 0 && CompletionKey == 0 && overlapped == 0)
		{
			break;
		}

		if (overlapped == NULL)
		{
			_log.Log(LogLevel::LEVEL_ERROR, L"GQCS failed. Error Code:%d", GetLastError());
			__debugbreak();
			continue;
		}

		Session* session;
		switch (overlapped->type)
		{
		case CompletionType::RECV:
			session = CONTAINING_RECORD(overlapped, Session, recvOverlapped);
			if (retval == FALSE || cbTransferred == 0)	// 에러 및 끊김 처리
				ReturnSession(session);
			else
			{
				PRO_SCOPE(L"Worker - RecvProc");
				RecvProc(session, cbTransferred);
			}
			break;
		case CompletionType::SEND:
			session = CONTAINING_RECORD(overlapped, Session, sendOverlapped);
			if (retval == FALSE || cbTransferred == 0)	// 에러 및 끊김 처리
				ReturnSession(session);
			else
			{
				PRO_SCOPE(L"Worker - SendProc");
				SendProc(session, cbTransferred);
			}
			break;
		case CompletionType::SEND_REQ:
		{
			PRO_SCOPE(L"Worker - SendReq");
			session = (Session*)CompletionKey;
			SendPost(session);
			ReturnSession(session);
			break;
		}
		case CompletionType::GROUP_EXEC:
		{
			PRO_SCOPE(L"Worker - GroupProc");
			GroupProc((CGroup*)CompletionKey);
			break;
		}
		default:
			_log.Log(LogLevel::LEVEL_ERROR, L"Unknown completion type:%d", (int)overlapped->type);
			__debugbreak();
			break;
		}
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

	if (FALSE == PostQueuedCompletionStatus(_hcp, 0, (ULONG_PTR)group, (LPOVERLAPPED)&s_groupExecOverlapped))
	{
		DWORD errCode = GetLastError();
		_log.Log(LogLevel::LEVEL_ERROR, L"PQCS(GROUP_EXEC) failed. Error Code:%d", errCode);
		__debugbreak();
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
				__debugbreak();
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
				__debugbreak();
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
