#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include "LanServer.h"
#include <process.h>
#include "Profiler.h"
#include "CrashDump.h"

LanServer::LanServer() :
	_iocp(nullptr), _listenSock(INVALID_SOCKET), _isRunning(false),
	_acceptThread(NULL),
	_sessions(nullptr), _sessionCount(0), _sessionIDGenerator(0), _log(L"LanServer"),
	_maxSessionCount(0), _nagle(TRUE), _acceptTotal(0), _recvMessageTotal(0),
	_sendMessageTotal(0)
{
}

LanServer::~LanServer()
{
	if (_isRunning)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"~LanServer called while running");
		jeongu::CrashDump::Crash();
	}
}

bool LanServer::Start(IocpCore& iocp, const CHAR* ip, USHORT port, BOOL nagle, DWORD maxSessionCount)
{
	if (maxSessionCount == 0 || maxSessionCount > LanSession::INDEX_MASK + 1)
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
		_log.Log(LogLevel::LEVEL_ERROR, L"bind failed. ip:%hs port:%u Error Code:%d", ip, port, WSAGetLastError());
		return false;
	}

	// listen
	if (listen(_listenSock, SOMAXCONN) == SOCKET_ERROR)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"listen failed. Error Code:%d", WSAGetLastError());
		return false;
	}

	// LanSession 배열 세팅
	_sessions = new LanSession[_maxSessionCount];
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

	_log.Log(LogLevel::LEVEL_SYSTEM,
		L"LanServer Start. ip:%hs port:%u nagle:%d maxSession:%u",
		ip, port, nagle, maxSessionCount);
	return true;
}

void LanServer::Stop()
{
	if (_isRunning == false)
		return;

	_isRunning = false;
	_log.Log(LogLevel::LEVEL_SYSTEM, L"LanServer Stop Begin.");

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

	// 남은 세션 끊기
	for (DWORD i = 0; i < _maxSessionCount; i++)
		Disconnect(_sessions[i].sessionID);

	while (_sessionCount > 0)
		Sleep(1);

	// 자원 정리
	delete[] _sessions;
	_sessions = nullptr;

	_iocp = nullptr;

	WSACleanup();
	_log.Log(LogLevel::LEVEL_SYSTEM, L"LanServer Stop End.");
}

int LanServer::GetSessionCount()
{
	return _sessionCount;
}

bool LanServer::Disconnect(DWORD64 sessionID)
{
	LanSession* session = AcquireSession(sessionID);
	if (session == nullptr)
		return false;

	bool isFirst = DisconnectSession(session);

	ReturnSession(session);
	return isFirst;
}

bool LanServer::SendPacket(DWORD64 sessionID, Packet* packet)
{
	LanSession* session = AcquireSession(sessionID);
	if (session == nullptr)
		return false;

	packet->SetLanHeader();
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

unsigned int __stdcall LanServer::AcceptThread(LPVOID arg)
{
	LanServer* server = (LanServer*)arg;
	server->AcceptThreadMain();
	return 0;
}

void LanServer::AcceptThreadMain()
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
			_log.Log(LogLevel::LEVEL_ERROR, L"accept rejected. session full. ip:%hs port:%u", ipStr, port);
			closesocket(client_sock);
			continue;
		}

		// IP 필터링
		if (OnConnectionRequest(ipStr, port) == false)
		{
			_log.Log(LogLevel::LEVEL_ERROR, L"accept rejected by OnConnectionRequest. ip:%hs port:%u", ipStr, port);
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

		LanSession* session = &_sessions[index];
		DWORD64 sessionID = (++_sessionIDGenerator << LanSession::INDEX_BITS) | index;
		session->Init(client_sock, sessionID, ipStr, port);

		InterlockedIncrement(&session->ioCount);	// Accept 몫 참조 카운트
		InterlockedAnd(&session->ioCount, ~LanSession::RELEASE_FLAG);
		InterlockedIncrement(&_sessionCount);

		if (_iocp->RegisterHandle((HANDLE)client_sock, this) == false)
		{
			_log.Log(LogLevel::LEVEL_ERROR, L"Register Handle failed. sessionID:%llu ip:%hs port:%u",
				sessionID, ipStr, port);
			jeongu::CrashDump::Crash();
		}

		_log.Log(LogLevel::LEVEL_SYSTEM, L"Accepted. sessionID:%llu ip:%hs port:%u", sessionID, ipStr, port);
		OnAccept(sessionID);

		// 첫 WSARecv
		RecvPost(session);

		ReturnSession(session);
	}
}

void LanServer::OnCompletion(OVERLAPPED* overlapped, DWORD transferred, DWORD error)
{
	LanOverlapped* lanOverlapped = (LanOverlapped*)overlapped;
	LanSession* session;

	switch (lanOverlapped->type)
	{
	case LanCompletionType::RECV:
		session = CONTAINING_RECORD(lanOverlapped, LanSession, recvOverlapped);
		if (error != 0 || transferred == 0)	// 에러 및 끊김 처리
			ReturnSession(session);
		else
		{
			PRO_SCOPE(L"LanServer - RecvProc");
			RecvProc(session, transferred);
		}
		break;
	case LanCompletionType::SEND:
		session = CONTAINING_RECORD(lanOverlapped, LanSession, sendOverlapped);
		if (error != 0 || transferred == 0)	// 에러 및 끊김 처리
			ReturnSession(session);
		else
		{
			PRO_SCOPE(L"LanServer - SendProc");
			SendProc(session, transferred);
		}
		break;
	case LanCompletionType::SEND_REQ:
	{
		PRO_SCOPE(L"LanServer - SendReq");
		session = CONTAINING_RECORD(lanOverlapped, LanSession, sendReqOverlapped);
		SendPost(session);
		ReturnSession(session);	// SendPacket에서 쥔 참조 반납
		break;
	}
	default:
		_log.Log(LogLevel::LEVEL_ERROR, L"Unknown completion type:%d", (int)lanOverlapped->type);
		jeongu::CrashDump::Crash();
		break;
	}
}

LanSession* LanServer::AcquireSession(DWORD64 sessionID)
{
	DWORD index = (DWORD)(sessionID & LanSession::INDEX_MASK);
	if (index >= _maxSessionCount)
		return nullptr;

	LanSession* session = &_sessions[index];

	LONG ioCount = InterlockedIncrement(&session->ioCount);

	if ((ioCount & LanSession::RELEASE_FLAG) != 0 || session->sessionID != sessionID)
	{
		ReturnSession(session);
		return nullptr;
	}

	return session;
}

void LanServer::ReturnSession(LanSession* session)
{
	if (InterlockedDecrement(&session->ioCount) == 0)
		ReleaseSession(session);
}

void LanServer::ReleaseSession(LanSession* session)
{
	if (InterlockedCompareExchange(&session->ioCount, LanSession::RELEASE_FLAG, 0) != 0)
		return;

	closesocket(session->sock);

	for (int i = 0; i < session->sendingCount; i++)
		Packet::Free(session->sendingPackets[i]);
	session->sendingCount = 0;

	Packet* packet;
	while (session->sendQ.Dequeue(packet))
		Packet::Free(packet);

	InterlockedDecrement(&_sessionCount);

	_log.Log(LogLevel::LEVEL_SYSTEM, L"Released. sessionID:%llu ip:%hs port:%u",
		session->sessionID, session->ip, session->port);
	OnRelease(session->sessionID);

	_indexStack.Push((DWORD)(session - _sessions));
}

bool LanServer::DisconnectSession(LanSession* session)
{
	if (InterlockedExchange(&session->isDisconnecting, TRUE) == TRUE)
		return false;

	CancelIoEx((HANDLE)session->sock, nullptr);
	return true;
}

/*
* 송수신
*/

void LanServer::RecvProc(LanSession* session, DWORD cbTransferred)
{
	session->recvBuffer.MoveRear(cbTransferred);

	LONG64 recvCount = 0;
	Packet* packet;

	while (ParsePacket(session, packet) == true)
	{
		{
			PRO_SCOPE(L"LanServer - OnRecv");
			OnRecv(session->sessionID, packet);
		}
		Packet::Free(packet);
		recvCount++;
	}

	InterlockedAdd64(&_recvMessageTotal, recvCount);
	RecvPost(session);
	ReturnSession(session);
}

void LanServer::SendProc(LanSession* session, DWORD cbTransferred)
{
	InterlockedAdd64(&_sendMessageTotal, session->sendingCount);

	for (int i = 0; i < session->sendingCount; i++)
		Packet::Free(session->sendingPackets[i]);
	session->sendingCount = 0;

	SendPost(session);

	ReturnSession(session);
}

void LanServer::RecvPost(LanSession* session)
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

void LanServer::SendPost(LanSession* session)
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

	WSABUF wsabuf[LanSession::MAX_SEND_PACKET];
	int count = 0;
	Packet* packet;
	while (count < LanSession::MAX_SEND_PACKET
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

bool LanServer::ParsePacket(LanSession* session, Packet*& packet)
{
	int useSize = session->recvBuffer.GetUseSize();
	if (useSize < sizeof(LanServerHeader))
		return false;

	LanServerHeader header;
	session->recvBuffer.Peek((char*)&header, sizeof(header));

	// 수신 길이 초과
	if (header._len > Packet::eBUFFER_DEFAULT)
	{
		if (DisconnectSession(session))
		{
			InterlockedIncrement64(&_lanDisconnCount[LanDisconnectType::LAN_DISCONN_BAD_LENGTH]);

			char dump[LanSession::RECV_BUFFER_SIZE];
			int dumpLen = session->recvBuffer.Peek(dump, useSize);
			_log.LogHex(LogLevel::LEVEL_ERROR, (BYTE*)dump, dumpLen,
				L"Bad packet length:%u (max:%d) sessionID:%llu ip:%hs",
				header._len, Packet::eBUFFER_DEFAULT, session->sessionID, session->ip);
		}
		return false;
	}

	// 아직 다 받지 못함
	if (useSize < sizeof(header) + header._len)
		return false;

	session->recvBuffer.MoveFront(sizeof(header));

	Packet* recvPacket = Packet::Alloc();
	session->recvBuffer.Dequeue(recvPacket->GetWritePtr(), header._len);
	recvPacket->MoveWritePos(header._len);

	packet = recvPacket;
	return true;
}
