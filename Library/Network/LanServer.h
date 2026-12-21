#pragma once

#pragma comment(lib, "ws2_32")
#include <WinSock2.h>
#include "PacketBuffer.h"
#include <string>
#include "LockFreeStack.h"
#include "LanSession.h"
#include "Logger.h"
#include "IocpCore.h"

class LanServer : private IIocpHandler
{
public:
	LanServer();
	virtual ~LanServer();

	/**
	 * @brief 서버 시작
	 * @param (iocp)실행 중인 IocpCore (ip)오픈IP (port)포트 (nagle)나글옵션 (maxSessionCount)최대접속자 수
	 * @return (bool)성공 여부
	 */
	bool Start(IocpCore& iocp, const CHAR* ip, USHORT port, BOOL nagle, DWORD maxSessionCount);
	void Stop();

	/**
	 * @brief 현재 세션 수 얻기
	 * @param 없음
	 * @return (int)현재 세션 수
	 */
	int GetSessionCount();

	enum LanDisconnectType
	{
		LAN_DISCONN_BAD_LENGTH,		// 수신 길이 초과
		LAN_DISCONN_TYPE_MAX
	};

	/**
	 * @brief 세션 연결 끊기
	 * @param (sessionID)대상 세션ID
	 * @return (bool)끊기 시작했으면 true 이미 끊는 중이거나 없는 세션이면 false
	 */
	bool Disconnect(DWORD64 sessionID);

	/**
	 * @brief 패킷 전송
	 * @param (sessionID)대상 세션ID (packet)전송할 패킷
	 * @return (bool)성공 여부
	 */
	bool SendPacket(DWORD64 sessionID, Packet* packet);

	virtual bool OnConnectionRequest(char* ip, USHORT port) = 0; // accept 직후 호출
	virtual void OnAccept(DWORD64 sessionID) = 0; // (Client 정보 / SessionID / 기타등등) = 0; // Accept 후 접속처리 완료 후 호출
	virtual void OnRelease(DWORD64 sessionID) = 0; // Release 후 호출
	virtual void OnRecv(DWORD64 sessionID, Packet* packet) = 0; // 패킷 수신 완료 후 호출
	virtual void OnError(int errorCode, std::wstring errorMsg) = 0;

	// 모니터링
	LONG64 GetAcceptTotal() const { return _acceptTotal; }				// accpet 성공 횟수 
	LONG64 GetRecvMessageTotal() const { return _recvMessageTotal; }	// 
	LONG64 GetSendMessageTotal() const { return _sendMessageTotal; }	//
	LONG64 GetLanDisconnectCount(LanDisconnectType type) const 			// Disconnect 종류별 호출 횟수
	{
		return _lanDisconnCount[type];
	}

private:
	// 스레드 진입점
	static unsigned int WINAPI AcceptThread(LPVOID arg);
	void AcceptThreadMain();

	// IIocpHandler
	virtual void OnCompletion(OVERLAPPED* overlapped, DWORD transferred, DWORD error) override;

	// 세션
	LanSession* AcquireSession(DWORD64 sessionID);
	void ReturnSession(LanSession* session);
	void ReleaseSession(LanSession* session);
	bool DisconnectSession(LanSession* session);

	// 송수신
	void RecvProc(LanSession* session, DWORD cbTransferred);
	void SendProc(LanSession* session, DWORD cbTransferred);

	void RecvPost(LanSession* session);
	void SendPost(LanSession* session);

	bool ParsePacket(LanSession* session, Packet*& packet);

private:
	IocpCore* _iocp;
	SOCKET _listenSock;
	volatile bool _isRunning;

	HANDLE _acceptThread;

	LanSession* _sessions;
	LockFreeStack<DWORD> _indexStack;
	volatile LONG _sessionCount;
	DWORD64 _sessionIDGenerator;

	Logger _log;

	// 설정 옵션 보관
	DWORD _maxSessionCount;
	BOOL _nagle;

	// 모니터링
	alignas(64) volatile LONG64 _acceptTotal;
	alignas(64) volatile LONG64 _recvMessageTotal;
	alignas(64) volatile LONG64 _sendMessageTotal;
	alignas(64) volatile LONG64 _lanDisconnCount[LanDisconnectType::LAN_DISCONN_TYPE_MAX] = {};
};