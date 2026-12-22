#pragma once

#pragma comment(lib, "ws2_32")
#include <WinSock2.h>
#include "PacketBuffer.h"
#include <string>
#include <vector>
#include "LockFreeStack.h"
#include "NetSession.h"
#include "Logger.h"
#include "IocpCore.h"
#include "MonitorClient.h"
#include "PerformanceMonitor.h"
#include <memory>

class CNetServer : private IIocpHandler
{
public:
	CNetServer();
	virtual ~CNetServer();

	/**
	 * @brief 서버 시작
	 * @param (iocp)실행 중인 IocpCore (ip)오픈IP (port)포트 (nagle)나글옵션 (maxSessionCount)최대접속자 수
	 * @return (bool)성공 여부
	 */
	bool Start(IocpCore& iocp, const CHAR* ip, SHORT port, BOOL nagle, DWORD maxSessionCount);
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

	/**
	 * @brief 그룹 등록
	 */
	void RegisterGroup(CGroup* group, DWORD frameInterval);

	/**
	 * @brief 세션을 다른 그룹으로 이동 요청 (지연 처리)
	 * @param (caller) 라이브러리 내부용. 직접 넘기지 말 것
	 */
	bool MoveGroup(DWORD64 sessionID, CGroup* target, CGroup* caller = NONE_GROUP);

	/**
	 * @brief 모니터링 서버 설정.
	 */
	void SetMonitor(const MonitorConfig& config);

	virtual bool OnConnectionRequest(char* ip, USHORT port) = 0; // accept 직후 호출
	virtual void OnAccept(DWORD64 sessionID) = 0; // (Client 정보 / SessionID / 기타등등) = 0; // Accept 후 접속처리 완료 후 호출
	virtual void OnRelease(DWORD64 sessionID) = 0; // Release 후 호출
	virtual void OnRecv(DWORD64 sessionID, Packet* packet) = 0; // 패킷 수신 완료 후 호출
	virtual void OnError(int errorCode, std::wstring errorMsg) = 0;
	virtual void OnMonitor(MonitorCollector& collector, PerformanceMonitor& performance) = 0;	// 보낼 항목을 collector에 담으면 라이브러리에서 전송

	// 모니터링
	LONG64 GetAcceptTotal() const { return _acceptTotal; }				// accpet 성공 횟수 
	LONG64 GetRecvMessageTotal() const { return _recvMessageTotal; }	// 
	LONG64 GetSendMessageTotal() const { return _sendMessageTotal; }	//
	LONG64 GetWSARecvTotal() const { return _WSARecvTotal; }			// WSARecv 호출 횟수
	LONG64 GetWSASendTotal() const { return _WSASendTotal; }			// WSASend 호출 횟수
	LONG64 GetNetDisconnectCount(NetDisconnectType type) const 			// Disconnect 종류별 호출 횟수
	{ 
		return _netDisconnCount[type]; 
	}

private:
	// 스레드 진입점
	static unsigned int WINAPI AcceptThread(LPVOID arg);
	static unsigned int WINAPI FrameThread(LPVOID arg);

	void AcceptThreadMain();
	void FrameThreadMain();

	// IIocpHandler
	virtual void OnCompletion(OVERLAPPED* overlapped, DWORD transferred, DWORD error) override;

	// 세션
	NetSession* AcquireSession(DWORD64 sessionID);
	void ReturnSession(NetSession* session);
	void ReleaseSession(NetSession* session);
	bool DisconnectSession(NetSession* session);

	// 그룹
	void RequestGroupExec(CGroup* group);
	void GroupProc(CGroup* group);

	void EnterGroup(NetSession* session);

	// 송수신
	void RecvProc(NetSession* session, DWORD cbTransferred);
	void SendProc(NetSession* session, DWORD cbTransferred);

	void RecvPost(NetSession* session);
	void SendPost(NetSession* session);

	bool ParsePacket(NetSession* session, Packet*& packet);
	
	// 모니터링
	void RequestMonitor();
	void MonitorProc();

private:
	IocpCore* _iocp;
	SOCKET _listenSock;
	volatile bool _isRunning;

	HANDLE _acceptThread;
	HANDLE _frameThread;

	NetSession* _sessions;
	LockFreeStack<DWORD> _indexStack;
	volatile LONG _sessionCount;
	DWORD64 _sessionIDGenerator;

	std::vector<CGroup*> _groups;

	MonitorClient _monitorClient;
	std::unique_ptr<PerformanceMonitor> _performanceMonitor;

	Logger _log;

	// 설정 옵션 보관
	DWORD _maxSessionCount;
	BOOL _nagle;

	// 모니터링
	alignas(64) volatile LONG64 _acceptTotal;
	alignas(64) volatile LONG64 _recvMessageTotal;
	alignas(64) volatile LONG64 _sendMessageTotal;
	alignas(64) volatile LONG64 _WSARecvTotal;
	alignas(64) volatile LONG64 _WSASendTotal;
	alignas(64) volatile LONG64 _netDisconnCount[NetDisconnectType::NET_DISCONN_TYPE_MAX] = {};
};