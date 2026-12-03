#pragma once

#pragma comment(lib, "ws2_32")
#include <WinSock2.h>
#include "PacketBuffer.h"
#include <string>
#include <vector>
#include "LockFreeStack.h"
#include "Session.h"

class CNetServer
{
public:
	CNetServer();
	virtual ~CNetServer();

	/**
	 * @brief 서버 시작
	 * @param (ip)오픈IP (port)포트 (worketCount)워커스레드 생성수 (activeCount)워커스레드 러닝수 (nagle)나글옵션 (maxSessionCount)최대접속자 수
	 * @return (bool)성공 여부
	 */
	bool Start(const CHAR* ip, SHORT port, DWORD workerCount, DWORD activeCount, BOOL nagle, DWORD maxSessionCount);
	void Stop();

	/**
	 * @brief 현재 세션 수 얻기
	 * @param 없음
	 * @return (int)현재 세션 수
	 */
	int GetSessionCount();

	enum NetDisconnectType
	{
		NET_DISCONN_BAD_CODE,		// 패킷 코드 불일치
		NET_DISCONN_BAD_LENGTH,		// 수신 길이 초과
		NET_DISCONN_BAD_CHECKSUM,	// 체크섬 불일치
		NET_DISCONN_TYPE_MAX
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

	virtual bool OnConnectionRequest(char* ip, SHORT port) = 0; // accept 직후 호출
	virtual void OnAccept(DWORD64 sessionID) = 0; // (Client 정보 / SessionID / 기타등등) = 0; // Accept 후 접속처리 완료 후 호출
	virtual void OnRelease(DWORD64 sessionID) = 0; // Release 후 호출
	virtual void OnRecv(DWORD64 sessionID, Packet* packet) = 0; // 패킷 수신 완료 후 호출
	virtual void OnError(int errorCode, std::wstring errorMsg) = 0;

	/**
	 * @brief 모니터링 누적 값 얻기
	 * @param 없음
	 * @return (LONG64)누적 횟수
	 */
	LONG64 GetAcceptTotal() const { return m_acceptTotal; }				// accpet 성공 횟수 
	LONG64 GetRecvMessageTotal() const { return m_recvMessageTotal; }	// 
	LONG64 GetSendMessageTotal() const { return m_sendMessageTotal; }	//
	LONG64 GetWSARecvTotal() const { return m_WSARecvTotal; }			// WSARecv 호출 횟수
	LONG64 GetWSASendTotal() const { return m_WSASendTotal; }			// WSASend 호출 횟수
	LONG64 GetNetDisconnectCount(NetDisconnectType type) const 			// Disconnect 종류별 호출 횟수
	{ 
		return m_netDisconnCount[type]; 
	}

private:
	// 스레드 진입점
	static unsigned int WINAPI AcceptThread(LPVOID arg);
	static unsigned int WINAPI WorkerThread(LPVOID arg);

	void AcceptThreadMain();
	void WorkerThreadMain();

	//Session* FindSession(DWORD64 sessionID);
	Session* AcquireSession(DWORD64 sessionID);
	void ReturnSession(Session* session);
	void ReleaseSession(Session* session);
	bool DisconnectSession(Session* session);

	void RecvProc(Session* session, DWORD cbTransferred);
	void SendProc(Session* session, DWORD cbTransferred);

	void RecvPost(Session* session);
	void SendPost(Session* session);

private:
	HANDLE m_hcp;
	SOCKET m_listenSock;
	bool m_isRunning;
	std::vector<HANDLE> m_threads;

	Session* m_sessions;
	LockFreeStack<DWORD> m_indexStack;
	volatile LONG m_sessionCount;

	DWORD64 m_sessionIDGenerator;

	// 설정 옵션 보관
	DWORD m_maxSessionCount;
	BOOL m_nagle;

	// 모니터링
	alignas(64) volatile LONG64 m_acceptTotal;
	alignas(64) volatile LONG64 m_recvMessageTotal;
	alignas(64) volatile LONG64 m_sendMessageTotal;
	alignas(64) volatile LONG64 m_WSARecvTotal;
	alignas(64) volatile LONG64 m_WSASendTotal;
	alignas(64) volatile LONG64 m_netDisconnCount[NetDisconnectType::NET_DISCONN_TYPE_MAX] = {};
};