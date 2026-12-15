#pragma once
#include "RedisClient.h"
#include "CNetServer.h"
#include "Player.h"
#include "CommonProtocol.h"
#include <unordered_map>
#include <vector>
#include "LockFreeQueue.h"
#include "LockFreeMemoryPoolTLS.h"
#include "SRWLock.h"

#define SECTOR_MAX_X		50
#define SECTOR_MAX_Y		50

#define TIMEOUT_CHECK_INTERVAL	20000	// 타임아웃 검사 주기 (20초)
#define TIMEOUT_THRESHOLD		40000	// 타임아웃 판정 시간 (40초)

using AuthRedis = RedisClient<RedisType::Auth>;

class ChatServer : public CNetServer
{
public:
	bool Start(const CHAR* ip, SHORT port, DWORD workerCount, DWORD activeCount, BOOL nagle, DWORD maxSessionCount,
		const RedisInfo& redisInfo);
	void Stop();

	enum class TicketResult
	{
		OK,
		NOT_FOUND,
		MISMATCH,
		CONSUMED,
	};

	enum UpdateType
	{
		UPDATE_ACCEPT,
		UPDATE_RELEASE,
		UPDATE_LOGIN,
		UPDATE_SECTOR_MOVE,
		UPDATE_MESSAGE,
		UPDATE_HEARTBEAT,
		UPDATE_TIMEOUT,
		UPDATE_TYPE_MAX,
	};

	enum DisconnectType
	{
		DISCONN_TIMEOUT,					// 타임 아웃

		DISCONN_LOGIN_ALREADY,				// 로그인
		DISCONN_LOGIN_BAD_LENGTH,
		DISCONN_LOGIN_DUPLICATE,
		DISCONN_LOGIN_TICKET_NOT_FOUND,
		DISCONN_LOGIN_TICKET_MISMATCH,
		DISCONN_LOGIN_TICKET_CONSUMED,

		DISCONN_MOVE_NOT_LOGIN,				// 섹터 이동
		DISCONN_MOVE_BAD_LENGTH,
		DISCONN_MOVE_ACCOUNT_MISMATCH,
		DISCONN_MOVE_OUT_OF_RANGE,
		//DISCONN_MOVE_SAME_SECTOR,

		DISCONN_MSG_NOT_LOGIN,			// 채팅
		DISCONN_MSG_NO_SECTOR,
		DISCONN_MSG_BAD_LENGTH,
		DISCONN_MSG_ACCOUNT_MISMATCH,
		DISCONN_MSG_BAD_MSG_LENGTH,

		DISCONN_UNKNOWN_TYPE,

		DISCONN_TYPE_MAX
	};

	LONG64 GetUpdateTotal() const { return _updateTotal; }
	LONG64 GetUpdateCount(UpdateType type) const { return _updateCount[type]; }
	LONG GetPlayerCount() const { return _playerCount; }
	LONG64 GetPlayerPoolUseCount() const { return _playerPool.GetUseCount(); }
	DWORD GetPlayerPoolCapacity() const { return _playerPool.GetCapacityCount(); }
	LONG64 GetDisconnectCount(DisconnectType type) const { return _disconnectCount[type]; }

private:
	struct Sector
	{
		std::vector<Player*> _players;
		SRWLock _lock;
	};

	struct AccountInfo
	{
		DWORD64 ownerSessionID = INVALID_SESSION;
		DWORD64 pendingSessionID = INVALID_SESSION;
	};

private:
	static unsigned int WINAPI TimerThread(LPVOID arg);
	void TimerThreadMain();

	// 가상함수 오버라이딩
	virtual bool OnConnectionRequest(char* ip, SHORT port) override;
	virtual void OnAccept(DWORD64 sessionID) override;
	virtual void OnRelease(DWORD64 sessionID) override;
	virtual void OnRecv(DWORD64 sessionID, Packet* packet) override;
	virtual void OnError(int errorCode, std::wstring errorMsg) override;

	void ProcessAccept(DWORD64 sessionID);
	void ProcessRelease(DWORD64 sessionID);
	void ProcessRecv(DWORD64 sessionID, Packet* packet);
	void ProcessTimeout();

	// 패킷 처리
	void PacketProcLogin(Player* player, Packet* packet);
	void PacketProcSectorMove(Player* player, Packet* packet);
	void PacketProcMessage(Player* player, Packet* packet);
	void PacketProcHeartbeat(Player* player, Packet* packet);

	// 응답 패킷
	void mpResLogin(Packet* packet, BYTE status, INT64 accountNo);
	void mpResSectorMove(Packet* packet, INT64 accountNo, WORD sectorX, WORD sectorY);
	void mpResMessage(Packet* packet, INT64 accountNo, const WCHAR* id, const WCHAR* nickname, WORD msgLen, const WCHAR* message);

	void ResumeLogin(DWORD64 sessionID);
	Player* FindPlayer(DWORD64 sessionID);
	Player* FindPlayerNoLock(DWORD64 sessionID);
	void DisconnectPlayer(Player* player, DisconnectType type);
	void DisconnectSession(DWORD64 sessionID, DisconnectType type);

	/**
	 * @brief 로그인 티켓 소비 ("ticket:" + accountNo 형식)
	 * @param (accountNo)계정 번호 (sessionKey)세션키
	 * @return (TicketResult)시도 결과
	 */
	TicketResult ConsumeTicket(INT64 accountNo, const char* sessionKey);

private:
	std::unordered_map<DWORD64, Player*> _sessionMap;
	std::unordered_map<INT64, AccountInfo> _accountMap;
	Sector _sectors[SECTOR_MAX_Y][SECTOR_MAX_X];
	SRWLock _sessionMapLock;
	SRWLock _accountMapLock;

	HANDLE _timerThread = NULL;
	bool _isRunning = false;

	jeongu::LockFreeMemoryPoolTLS<Player> _playerPool{ false, 10000, 0 };

	alignas(64) volatile LONG64 _updateTotal = 0;
	alignas(64) volatile LONG64 _updateCount[UPDATE_TYPE_MAX] = {};
	alignas(64) volatile LONG _playerCount = 0;
	alignas(64) volatile LONG64 _disconnectCount[DISCONN_TYPE_MAX] = {};
};

