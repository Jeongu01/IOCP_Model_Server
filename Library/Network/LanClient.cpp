#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include "LanClient.h"
#include "Profiler.h"
#include "CrashDump.h"
#include "Logger.h"

LanClient::LanClient() :
	_iocp(nullptr), _connectEx(nullptr), _connectState(STATE_DISCONNECTED), _isRunning(false), 
	_wasConnected(false), _log(L"LanClient"), _connectCount(0), _serverPort(0), _nagle(TRUE)
{
	ZeroMemory(&_bindAddr, sizeof(_bindAddr));
	ZeroMemory(&_serverAddr, sizeof(_serverAddr));
	_serverIP[0] = '\0';
}

LanClient::~LanClient()
{
	if (_isRunning)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"~LanClient called while running");
		jeongu::CrashDump::Crash();
	}
}

bool LanClient::Start(IocpCore& iocp, const CHAR* ip, USHORT port, BOOL nagle)
{
	if (iocp.IsRunning() == false)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Start failed. IocpCore not running");
		return false;
	}
	_iocp = &iocp;

	// 주소 검사
	ULONG serverAddr = inet_addr(ip);
	if (serverAddr == INADDR_NONE)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Start failed. Invalid server IP:%hs", ip);
		return false;
	}

	WSADATA wsa;
	int  wsaErr = WSAStartup(MAKEWORD(2, 2), &wsa);
	if (wsaErr != 0)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"WSAStartup failed. Error Code:%d", wsaErr);
		return false;
	}

	// ConnectEX 함수 포인터 얻기
	SOCKET tempSocket = socket(AF_INET, SOCK_STREAM, 0);
	if (tempSocket == INVALID_SOCKET)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"socket failed. Error Code:%d", WSAGetLastError());
		return false;
	}

	GUID guid = WSAID_CONNECTEX;
	DWORD bytes = 0;
	int retval = WSAIoctl(tempSocket, SIO_GET_EXTENSION_FUNCTION_POINTER, &guid, sizeof(guid),
		&_connectEx, sizeof(_connectEx), &bytes, NULL, NULL);
	int ioctlErr = WSAGetLastError();
	closesocket(tempSocket);
	if (retval == SOCKET_ERROR)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"WSAIoctl(ConnectEx) failed. Error Code:%d", ioctlErr);
		return false;
	}

	_bindAddr.sin_family = AF_INET;
	_bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
	_bindAddr.sin_port = 0;

	_serverAddr.sin_family = AF_INET;
	_serverAddr.sin_addr.s_addr = serverAddr;
	_serverAddr.sin_port = htons(port);

	strncpy_s(_serverIP, ip, _TRUNCATE);
	_serverPort = port;
	_nagle = nagle;
	
	_isRunning = true;

	_log.Log(LogLevel::LEVEL_SYSTEM,
		L"LanClient Start. ip:%hs port:%u nagle:%d", ip, (USHORT)port, nagle);
	return true;
}

void LanClient::Stop()
{
	if (_isRunning == false)
		return;

	_isRunning = false;
	_log.Log(LogLevel::LEVEL_SYSTEM, L"LanClient Stop Begin.");

	// 연결 끊기
	while (_connectState != STATE_DISCONNECTED)
	{
		Disconnect();
		Sleep(1);
	}

	_iocp = nullptr;

	WSACleanup();
	_log.Log(LogLevel::LEVEL_SYSTEM, L"LanClient Stop End.");
}

bool LanClient::Connect()
{
	if (InterlockedCompareExchange(&_connectState, STATE_CONNECTING, STATE_DISCONNECTED) != STATE_DISCONNECTED)
		return false;

	if (_isRunning == false)
	{
		InterlockedExchange(&_connectState, STATE_DISCONNECTED);
		return false;
	}

	SOCKET sock = socket(AF_INET, SOCK_STREAM, 0);
	if (sock == INVALID_SOCKET)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"socket failed. Error Code:%d", WSAGetLastError());
		InterlockedExchange(&_connectState, STATE_DISCONNECTED);
		return false;
	}
	
	// bind
	if (bind(sock, (SOCKADDR*)&_bindAddr, sizeof(_bindAddr)) == SOCKET_ERROR)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"bind failed. Error Code:%d", WSAGetLastError());
		closesocket(sock);
		InterlockedExchange(&_connectState, STATE_DISCONNECTED);
		return false;
	}

	// 링거 설정
	LINGER linger;
	linger.l_onoff = 1;
	linger.l_linger = 0;
	setsockopt(sock, SOL_SOCKET, SO_LINGER, (const char*)&linger, sizeof(linger));

	// Nagle 설정
	if (_nagle == FALSE)
	{
		int optval = 1;
		setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (const char*)&optval, sizeof(optval));
	}

	// IOCP 등록
	if (_iocp->RegisterHandle((HANDLE)sock, this) == false)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Register Handle failed. ip:%hs port:%u", _serverIP, _serverPort);
		jeongu::CrashDump::Crash();
	}

	_wasConnected = false;
	_session.Init(sock, ++_connectCount, _serverIP, _serverPort);

	InterlockedIncrement(&_session.ioCount);	// Connect 몫 참조 카운트
	InterlockedAnd(&_session.ioCount, ~LanSession::RELEASE_FLAG);

	ConnectPost();

	ReturnSession();
	
	return true;
}

bool LanClient::Disconnect()
{
	if (AcquireSession() == false)
		return false;

	bool isFirst = DisconnectSession();

	ReturnSession();
	return isFirst;
}

bool LanClient::SendPacket(Packet* packet)
{
	if (AcquireSession() == false)
		return false;

	if (_connectState != STATE_CONNECTED)
	{
		ReturnSession();
		return false;
	}

	packet->SetLanHeader();
	packet->AddRef();
	_session.sendQ.Enqueue(packet);

	if (InterlockedExchange(&_session.isSending, TRUE) == FALSE)
	{
		if (_iocp->Post(this, &_session.sendReqOverlapped.overlapped, 0) == false)
		{
			_log.Log(LogLevel::LEVEL_ERROR, L"Post(SEND_REQ) failed. sessionID:%llu", _session.sessionID);
			jeongu::CrashDump::Crash();
		}
		return true;
	}

	ReturnSession();
	return true;
}

void LanClient::OnCompletion(OVERLAPPED* overlapped, DWORD transferred, DWORD error)
{
	LanOverlapped* lanOverlapped = (LanOverlapped*)overlapped;

	switch (lanOverlapped->type)
	{
	case LanCompletionType::RECV:
		if (error != 0 || transferred == 0)	// 에러 및 끊김 처리
			ReturnSession();
		else
		{
			PRO_SCOPE(L"LanClient - RecvProc");
			RecvProc(transferred);
		}
		break;
	case LanCompletionType::SEND:
		if (error != 0 || transferred == 0)	// 에러 및 끊김 처리
			ReturnSession();
		else
		{
			PRO_SCOPE(L"LanClient - SendProc");
			SendProc(transferred);
		}
		break;
	case LanCompletionType::SEND_REQ:
	{
		PRO_SCOPE(L"LanClient - SendReq");
		SendPost();
		ReturnSession();	// SendPacket에서 쥔 참조 반납
		break;
	}
	case LanCompletionType::CONNECT:
	{
		PRO_SCOPE(L"LanClient - Connect");
		ConnectProc(error);
		break;
	}
	default:
		_log.Log(LogLevel::LEVEL_ERROR, L"Unknown completion type:%d", (int)lanOverlapped->type);
		jeongu::CrashDump::Crash();
		break;
	}
}

bool LanClient::AcquireSession()
{
	LONG ioCount = InterlockedIncrement(&_session.ioCount);

	if ((ioCount & LanSession::RELEASE_FLAG) != 0)
	{
		ReturnSession();
		return false;
	}

	return true;
}

void LanClient::ReturnSession()
{
	if (InterlockedDecrement(&_session.ioCount) == 0)
		ReleaseSession();
}

void LanClient::ReleaseSession()
{
	if (InterlockedCompareExchange(&_session.ioCount, LanSession::RELEASE_FLAG, 0) != 0)
		return;

	closesocket(_session.sock);

	for (int i = 0; i < _session.sendingCount; i++)
		Packet::Free(_session.sendingPackets[i]);
	_session.sendingCount = 0;

	Packet* packet;
	while (_session.sendQ.Dequeue(packet))
		Packet::Free(packet);

	if (_wasConnected)
		OnDisconnect();

	InterlockedExchange(&_connectState, STATE_DISCONNECTED);
} 

bool LanClient::DisconnectSession()
{
	if (InterlockedExchange(&_session.isDisconnecting, TRUE) == TRUE)
		return false;

	CancelIoEx((HANDLE)_session.sock, nullptr);
	return true;

}

// 접속, 송수신
void LanClient::RecvProc(DWORD cbTransferred)
{
	_session.recvBuffer.MoveRear(cbTransferred);

	Packet* packet;
	while (ParsePacket(packet) == true)
	{
		{
			PRO_SCOPE(L"LanClient - OnRecv");
			OnRecv(packet);
		}
		Packet::Free(packet);
	}

	RecvPost();
	ReturnSession();
}

void LanClient::SendProc(DWORD cbTransferred)
{
	for (int i = 0; i < _session.sendingCount; i++)
		Packet::Free(_session.sendingPackets[i]);
	_session.sendingCount = 0;

	SendPost();

	ReturnSession();
}

void LanClient::ConnectProc(DWORD error)
{
	if (error != 0)
	{
		_log.Log(LogLevel::LEVEL_DEBUG, L"Connect faield. Error Code:%u sessionID:%llu server:%hs:%u",
			error, _session.sessionID, _session.ip, _session.port);
		OnConnectFail(error);
		ReturnSession();
		return;
	}

	// ConnectEx 후 소켓 연결 컨텍스트 갱신을 해줘야함.
	if (setsockopt(_session.sock, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, NULL, 0) == SOCKET_ERROR)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"SO_UPDATE_CONNECT_CONTEXT failed. Error Code:%d", WSAGetLastError());
		jeongu::CrashDump::Crash();
	}

	SOCKADDR_IN localAddr;
	int addrlen = sizeof(localAddr);
	if (getsockname(_session.sock, (SOCKADDR*)&localAddr, &addrlen) == SOCKET_ERROR)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"getsockname failed. Error Code:%d sessionID:%llu",
			WSAGetLastError(), _session.sessionID);
		jeongu::CrashDump::Crash();
	}

	char localIP[16] = "";
	strcpy_s(localIP, inet_ntoa(localAddr.sin_addr));
	USHORT localPort = ntohs(localAddr.sin_port);
	
	_wasConnected = true;
	InterlockedExchange(&_connectState, STATE_CONNECTED);

	_log.Log(LogLevel::LEVEL_SYSTEM, L"Connected. sessionID:%llu local:%hs:%u server:%hs:%u",
		_session.sessionID, localIP, localPort, _session.ip, _session.port);
	OnConnect();

	RecvPost();

	ReturnSession();
}

void LanClient::RecvPost()
{
	WSABUF wsabuf[2];
	DWORD flags = 0;
	int recvQFreeSize = _session.recvBuffer.GetFreeSize();
	int recvQDirectSize = _session.recvBuffer.DirectEnqueueSize();

	wsabuf[0].buf = _session.recvBuffer.GetRearBufferPtr();
	wsabuf[0].len = recvQDirectSize;
	int bufCount = 1;

	if (recvQFreeSize > recvQDirectSize)
	{
		wsabuf[1].buf = _session.recvBuffer.GetBufferPtr();
		wsabuf[1].len = recvQFreeSize - recvQDirectSize;
		bufCount = 2;
	}

	if (_session.isDisconnecting == TRUE)
		return;

	InterlockedIncrement(&_session.ioCount);

	ZeroMemory(&_session.recvOverlapped.overlapped, sizeof(OVERLAPPED));
	int retval = WSARecv(_session.sock, wsabuf, bufCount, NULL, &flags, (OVERLAPPED*)&_session.recvOverlapped, NULL);
	if (retval == SOCKET_ERROR)
	{
		int errCode = WSAGetLastError();
		if (errCode != WSA_IO_PENDING)
		{
			if (_session.isDisconnecting == FALSE
				&& errCode != WSAECONNRESET)
			{
				_log.Log(LogLevel::LEVEL_ERROR, L"WSARecv failed. Error Code:%d sessionID:%llu ip:%hs", errCode, _session.sessionID, _session.ip);
				jeongu::CrashDump::Crash();
			}
			ReturnSession();
			return;
		}
	}

	if (_session.isDisconnecting == TRUE)
		CancelIoEx((HANDLE)_session.sock, (LPOVERLAPPED)&_session.recvOverlapped);
}

void LanClient::SendPost()
{
	while (true)
	{
		if (_session.sendQ.GetSize() > 0)
			break;

		InterlockedExchange(&_session.isSending, FALSE);
		if (_session.sendQ.GetSize() == 0)
			return;

		if (InterlockedExchange(&_session.isSending, TRUE) == TRUE)
			return;
	}

	WSABUF wsabuf[LanSession::MAX_SEND_PACKET];
	int count = 0;
	Packet* packet;
	while (count < LanSession::MAX_SEND_PACKET
		&& _session.sendQ.Dequeue(packet))
	{
		_session.sendingPackets[count] = packet;
		wsabuf[count].buf = packet->GetSendPtr();
		wsabuf[count].len = (ULONG)packet->GetSendSize();
		count++;
	}
	_session.sendingCount = count;

	if (_session.isDisconnecting == TRUE)
		return;

	InterlockedIncrement(&_session.ioCount);
	ZeroMemory(&_session.sendOverlapped.overlapped, sizeof(OVERLAPPED));
	int retval = WSASend(_session.sock, wsabuf, count, NULL, 0, (OVERLAPPED*)&_session.sendOverlapped, NULL);
	if (retval == SOCKET_ERROR)
	{
		int errCode = WSAGetLastError();
		if (errCode != WSA_IO_PENDING)
		{
			if (_session.isDisconnecting == FALSE
				&& errCode != WSAECONNRESET
				&& errCode != WSAECONNABORTED)
			{
				_log.Log(LogLevel::LEVEL_ERROR, L"WSASend failed. Error Code:%d sessionID:%llu ip:%hs", errCode, _session.sessionID, _session.ip);
				jeongu::CrashDump::Crash();
			}
			ReturnSession();
			return;
		}
	}

	if (_session.isDisconnecting == TRUE)
		CancelIoEx((HANDLE)_session.sock, (LPOVERLAPPED)&_session.sendOverlapped);
}

void LanClient::ConnectPost()
{
	if (_session.isDisconnecting == TRUE)
		return;

	InterlockedIncrement(&_session.ioCount);
	ZeroMemory(&_session.connectOverlapped.overlapped, sizeof(OVERLAPPED));
	BOOL retval = _connectEx(_session.sock, (SOCKADDR*)&_serverAddr, sizeof(_serverAddr),
		NULL, 0, NULL, &_session.connectOverlapped.overlapped);
	if (retval == FALSE)
	{
		int errCode = WSAGetLastError();
		if (errCode != WSA_IO_PENDING)
		{
			_log.Log(LogLevel::LEVEL_DEBUG, L"ConnectEx failed. Error Code:%d sessionID:%llu server:%hs:%u",
				errCode, _session.sessionID, _session.ip, _session.port);
			OnConnectFail(errCode);
			ReturnSession();
			return;
		}
	}

	if (_session.isDisconnecting == TRUE)
		CancelIoEx((HANDLE)_session.sock, &_session.connectOverlapped.overlapped);
}

bool LanClient::ParsePacket(Packet*& packet)
{
	int useSize = _session.recvBuffer.GetUseSize();
	if (useSize < sizeof(LanServerHeader))
		return false;

	LanServerHeader header;
	_session.recvBuffer.Peek((char*)&header, sizeof(header));

	// 수신 길이 초과
	if (header._len > Packet::eBUFFER_DEFAULT)
	{
		if (DisconnectSession())
		{
			char dump[LanSession::RECV_BUFFER_SIZE];
			int dumpLen = _session.recvBuffer.Peek(dump, useSize);
			_log.LogHex(LogLevel::LEVEL_ERROR, (BYTE*)dump, dumpLen,
				L"Bad packet length:%u (max:%d) sessionID:%llu ip:%hs",
				header._len, Packet::eBUFFER_DEFAULT, _session.sessionID, _session.ip);
		}
		return false;
	}

	// 아직 다 받지 못함
	if (useSize < sizeof(header) + header._len)
		return false;

	_session.recvBuffer.MoveFront(sizeof(header));

	Packet* recvPacket = Packet::Alloc();
	_session.recvBuffer.Dequeue(recvPacket->GetWritePtr(), header._len);
	recvPacket->MoveWritePos(header._len);

	packet = recvPacket;
	return true;
}