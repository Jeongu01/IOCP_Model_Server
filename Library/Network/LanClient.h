#pragma once

#pragma comment(lib, "ws2_32")
#include <WinSock2.h>
#include <MSWSock.h>
#include "IocpCore.h"
#include "PacketBuffer.h"
#include "LanSession.h"
#include "Logger.h"

class LanClient : private IIocpHandler
{
public:
	enum State : LONG
	{
		STATE_DISCONNECTED = 0,
		STATE_CONNECTING,
		STATE_CONNECTED
	};

	LanClient();
	virtual ~LanClient();

	LanClient(const LanClient&) = delete;
	LanClient& operator=(const LanClient&) = delete;

	/**
	 * @brief 클라이언트 시작
	 * @param (iocp)실행 중인 IocpCore (ip)서버IP (port)서버포트 (nagle)나글옵션
	 * @return (bool)성공 여부
	 */
	bool Start(IocpCore& iocp, const CHAR* ip, USHORT port, BOOL nagle);
	void Stop();

	/**
	 * @brief 비동기 접속 시도 (결과는 OnConnect / OnConnectFail)
	 * @return (bool)시도를 시작했으면 true, (접속 중/이미 연결됨/릴리즈 중)이면 false
	 */
	bool Connect();

	/**
	 * @brief 연결 끊기
	 * @return (bool)끊기 시작했으면 true, 이미 끊는 중이거나 연결이 없으면 false
	 */
	bool Disconnect();

	/**
	 * @brief 패킷 전송
	 * @param (packet)전송할 패킷
	 * @return (bool)성공 여부
	 */
	bool SendPacket(Packet* packet);

	bool IsConnected() const { return _connectState == STATE_CONNECTED; }

protected:
	virtual void OnConnect() = 0;				// 접속 완료 후
	virtual void OnDisconnect() = 0;			// 연결 Release 후
	virtual void OnRecv(Packet* packet) = 0;	// 패킷 수신 완료 후
	virtual void OnConnectFail(DWORD errorCode) = 0;

private:
	// IIocpHandler
	virtual void OnCompletion(OVERLAPPED* overlapped, DWORD transferred, DWORD error) override;

	// 세션
	bool AcquireSession();
	void ReturnSession();
	void ReleaseSession();
	bool DisconnectSession();

	// 접속, 송수신
	void RecvProc(DWORD cbTransferred);
	void SendProc(DWORD cbTransferred);
	void ConnectProc(DWORD error);

	void RecvPost();
	void SendPost();
	void ConnectPost();

	bool ParsePacket(Packet*& packet);

private:
	IocpCore* _iocp;
	LPFN_CONNECTEX _connectEx;
	volatile LONG _connectState;
	volatile bool _isRunning;
	bool _wasConnected;
	
	LanSession _session;
	DWORD64 _connectCount;

	// 설정 옵션 보관
	SOCKADDR_IN _bindAddr;
	SOCKADDR_IN _serverAddr;
	char _serverIP[16];
	USHORT _serverPort;
	BOOL _nagle;

	Logger _log;
};