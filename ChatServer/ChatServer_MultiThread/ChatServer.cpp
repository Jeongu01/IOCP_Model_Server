#include "ChatServer.h"
#include <process.h>

bool ChatServer::Start(const CHAR* ip, SHORT port, DWORD workerCount, DWORD activeCount, BOOL nagle, DWORD maxSessionCount)
{
	_isRunning = true;

	if (false == CNetServer::Start(ip, port, workerCount, activeCount, nagle, maxSessionCount))
		return false;

	_timerThread = (HANDLE)_beginthreadex(NULL, 0, TimerThread, this, 0, NULL);
	return true;
}

void ChatServer::Stop()
{
	_isRunning = false;
	WaitForSingleObject(_timerThread, INFINITE);
	CloseHandle(_timerThread);

	CNetServer::Stop();
}

unsigned int __stdcall ChatServer::TimerThread(LPVOID arg)
{
	ChatServer* server = (ChatServer*)arg;
	server->TimerThreadMain();
	return 0;
}

void ChatServer::TimerThreadMain()
{
	ULONGLONG prev = GetTickCount64();

	while (_isRunning)
	{
		Sleep(1000);

		ULONGLONG now = GetTickCount64();
		if (now - prev >= TIMEOUT_CHECK_INTERVAL)
		{
			ProcessTimeout();
			prev += TIMEOUT_CHECK_INTERVAL;
		}
	}
}

// 가상함수 오버라이딩
bool ChatServer::OnConnectionRequest(char* ip, SHORT port)
{
	return true;
}

void ChatServer::OnAccept(DWORD64 sessionID)
{
	ProcessAccept(sessionID);
}

void ChatServer::OnRelease(DWORD64 sessionID)
{
	ProcessRelease(sessionID);
}

void ChatServer::OnRecv(DWORD64 sessionID, Packet* packet)
{
	ProcessRecv(sessionID, packet);
}

void ChatServer::OnError(int errorCode, std::wstring errorMsg)
{
}

void ChatServer::ProcessAccept(DWORD64 sessionID)
{
	Player* player = _playerPool.Alloc();
	player->Init(sessionID, GetTickCount64());
	{
		std::lock_guard<SRWLock> writeLock(_sessionMapLock);
		_sessionMap[sessionID] = player;
	}

	InterlockedIncrement64(&_updateCount[UpdateType::UPDATE_ACCEPT]);
}

void ChatServer::ProcessRelease(DWORD64 sessionID)
{
	Player* player = FindPlayer(sessionID);
	if (player == nullptr)
		return;

	if (player->sectorX != INVALID_SECTOR)
	{
		auto& sector = _sectors[player->sectorY][player->sectorX];
		std::lock_guard<SRWLock> writeLock(sector._lock);
		Player* last = sector._players.back();
		sector._players[player->sectorIndex] = last;
		last->sectorIndex = player->sectorIndex;
		sector._players.pop_back();
	}

	if (player->isLogin == TRUE)
	{
		std::lock_guard<SRWLock> writeLock(_accountMapLock);
		auto iter = _accountMap.find(player->accountNo);
		if (iter != _accountMap.end() && iter->second == player)
		{
			_accountMap.erase(iter);
			InterlockedDecrement(&_playerCount);
		}
	}

	{
		std::lock_guard<SRWLock> writeLock(_sessionMapLock);
		_sessionMap.erase(sessionID);
	}
	_playerPool.Free(player);

	InterlockedIncrement64(&_updateCount[UpdateType::UPDATE_RELEASE]);
}

void ChatServer::ProcessTimeout()
{
	ULONGLONG now = GetTickCount64();
	std::vector<DWORD64> disconnectSessionIds;
	{
		std::shared_lock<SRWLock> readLock(_sessionMapLock);
		for (auto& ref : _sessionMap)
		{
			Player* player = ref.second;
			if (now - player->lastRecvTime >= TIMEOUT_THRESHOLD)
				disconnectSessionIds.push_back(player->sessionId);
		}
	}

	for (DWORD64 sid : disconnectSessionIds)
		DisconnectSession(sid, DisconnectType::DISCONN_TIMEOUT);

	InterlockedIncrement64(&_updateCount[UpdateType::UPDATE_TIMEOUT]);
}

void ChatServer::ProcessRecv(DWORD64 sessionID, Packet* packet)
{
	Player* player = FindPlayer(sessionID);
	if (player == nullptr || player->isDisconnecting)
		return;

	player->lastRecvTime = GetTickCount64();

	WORD type;
	(*packet) >> type;

	InterlockedIncrement64(&_updateTotal);

	switch (type)
	{
	case en_PACKET_CS_CHAT_REQ_LOGIN:
		InterlockedIncrement64(&_updateCount[UpdateType::UPDATE_LOGIN]);
		PacketProcLogin(player, packet);
		break;
	case en_PACKET_CS_CHAT_REQ_SECTOR_MOVE:
		InterlockedIncrement64(&_updateCount[UpdateType::UPDATE_SECTOR_MOVE]);
		PacketProcSectorMove(player, packet);
		break;
	case en_PACKET_CS_CHAT_REQ_MESSAGE:
		InterlockedIncrement64(&_updateCount[UpdateType::UPDATE_MESSAGE]);
		PacketProcMessage(player, packet);
		break;
	case en_PACKET_CS_CHAT_REQ_HEARTBEAT:
		InterlockedIncrement64(&_updateCount[UpdateType::UPDATE_HEARTBEAT]);
		PacketProcHeartbeat(player, packet);
		break;
	default:
		DisconnectPlayer(player, DisconnectType::DISCONN_UNKNOWN_TYPE);
		break;
	}
}

// 패킷 처리
void ChatServer::PacketProcLogin(Player* player, Packet* packet)
{
	INT64 accountNo;
	BYTE status = 1;

	// 같은 세션 중복 로그인
	if (player->isLogin == TRUE)
	{
		DisconnectPlayer(player, DisconnectType::DISCONN_LOGIN_ALREADY);
		return;
	}

	// 이상한 패킷
	if (packet->GetDataSize() != sizeof(accountNo) + sizeof(player->id)
		+ sizeof(player->nickname) + sizeof(player->sessionKey))
	{
		DisconnectPlayer(player, DisconnectType::DISCONN_LOGIN_BAD_LENGTH);
		return;
	}

	(*packet) >> accountNo;

	Packet* resPacket = Packet::Alloc();
	mpResLogin(resPacket, status, accountNo);
	SendPacket(player->sessionId, resPacket);
	Packet::Free(resPacket);

	packet->GetData((char*)player->id, sizeof(player->id));
	packet->GetData((char*)player->nickname, sizeof(player->nickname));
	packet->GetData((char*)player->sessionKey, sizeof(player->sessionKey));

	player->accountNo = accountNo;
	player->isLogin = TRUE;
	InterlockedIncrement(&_playerCount);

	// 다른 세션 같은 계정 로그인 -> 기존 계정 끊음
	bool hasOld = false;
	DWORD64 oldSid = 0;
	{
		std::lock_guard<SRWLock> writeLock(_accountMapLock);
		auto iter = _accountMap.find(accountNo);
		if (iter != _accountMap.end())
		{
			hasOld = true;
			oldSid = iter->second->sessionId;
			InterlockedExchange(&iter->second->isLogin, FALSE);
			InterlockedDecrement(&_playerCount);
		}
		_accountMap[accountNo] = player;
	}
	if (hasOld == true)
		DisconnectSession(oldSid, DisconnectType::DISCONN_LOGIN_DUPLICATE);
}

void ChatServer::PacketProcSectorMove(Player* player, Packet* packet)
{
	INT64 accountNo;
	WORD sectorX, sectorY;

	// 로그인 후 이동 가능
	if (player->isLogin == FALSE)
	{
		DisconnectPlayer(player, DisconnectType::DISCONN_MOVE_NOT_LOGIN);
		return;
	}

	// 이상한 패킷
	if (packet->GetDataSize() != sizeof(accountNo) + sizeof(sectorX) + sizeof(sectorY))
	{
		DisconnectPlayer(player, DisconnectType::DISCONN_MOVE_BAD_LENGTH);
		return;
	}

	(*packet) >> accountNo >> sectorX >> sectorY;

	// 패킷의 accountNo와 서버가 관리중인 accountNo가 다름
	if (accountNo != player->accountNo)
	{
		DisconnectPlayer(player, DisconnectType::DISCONN_MOVE_ACCOUNT_MISMATCH);
		return;
	}

	// 섹터 범위 이상
	if (sectorX >= SECTOR_MAX_X || sectorY >= SECTOR_MAX_Y)
	{
		DisconnectPlayer(player, DisconnectType::DISCONN_MOVE_OUT_OF_RANGE);
		return;
	}

	// 같은 섹터 이동 (허용)
	/*if (sectorX == player->sectorX && sectorY == player->sectorY)
	{
		DisconnectPlayer(player, DisconnectType::DISCONN_MOVE_SAME_SECTOR);
		return;
	}*/

	// 이동 처리
	if (sectorX == player->sectorX && sectorY == player->sectorY)	// 같은 섹터 이동
	{
	}
	else if (player->sectorX == INVALID_SECTOR)	// 첫 이동
	{
		Sector& toSector = _sectors[sectorY][sectorX];
		std::lock_guard<SRWLock> writeLock(toSector._lock);
		player->sectorIndex = (DWORD)toSector._players.size();
		toSector._players.push_back(player);
	}
	else
	{
		Sector& fromSector = _sectors[player->sectorY][player->sectorX];
		Sector& toSector = _sectors[sectorY][sectorX];

		bool isFromSectorFirst = (player->sectorY < sectorY)
			|| (player->sectorY == sectorY && player->sectorX < sectorX);
		SRWLock& firstLock = isFromSectorFirst ? fromSector._lock : toSector._lock;
		SRWLock& secondLock = isFromSectorFirst ? toSector._lock : fromSector._lock;

		std::lock_guard<SRWLock> lock1(firstLock);
		std::lock_guard<SRWLock> lock2(secondLock);

		Player* last = fromSector._players.back();
		fromSector._players[player->sectorIndex] = last;
		last->sectorIndex = player->sectorIndex;
		fromSector._players.pop_back();

		player->sectorIndex = (DWORD)toSector._players.size();
		toSector._players.push_back(player);
	}

	player->sectorX = sectorX;
	player->sectorY = sectorY;

	Packet* resPacket = Packet::Alloc();
	mpResSectorMove(resPacket, player->accountNo, player->sectorX, player->sectorY);
	SendPacket(player->sessionId, resPacket);
	Packet::Free(resPacket);
}

void ChatServer::PacketProcMessage(Player* player, Packet* packet)
{
	INT64 accountNo;
	WORD msgLen;
	WCHAR message[512];

	// 로그인 후 채팅 가능
	if (player->isLogin == FALSE)
	{
		DisconnectPlayer(player, DisconnectType::DISCONN_MSG_NOT_LOGIN);
		return;
	}

	// 첫 이동 패킷 이후 채팅 가능
	if (player->sectorX == INVALID_SECTOR)
	{
		DisconnectPlayer(player, DisconnectType::DISCONN_MSG_NO_SECTOR);
		return;
	}

	// 이상한 패킷
	if (packet->GetDataSize() < sizeof(accountNo) + sizeof(msgLen))
	{
		DisconnectPlayer(player, DisconnectType::DISCONN_MSG_BAD_LENGTH);
		return;
	}

	(*packet) >> accountNo >> msgLen;

	// 패킷의 accountNo와 서버가 관리중인 accountNo가 다름
	if (accountNo != player->accountNo)
	{
		DisconnectPlayer(player, DisconnectType::DISCONN_MSG_ACCOUNT_MISMATCH);
		return;
	}

	// 메시지 길이 부적절
	if (msgLen > sizeof(message) || msgLen != packet->GetDataSize())
	{
		DisconnectPlayer(player, DisconnectType::DISCONN_MSG_BAD_MSG_LENGTH);
		return;
	}
	packet->GetData((char*)message, msgLen);

	Packet* resPacket = Packet::Alloc();
	mpResMessage(resPacket, player->accountNo, player->id, player->nickname, msgLen, message);

	int beginX = (player->sectorX == 0) ? 0 : player->sectorX - 1;
	int beginY = (player->sectorY == 0) ? 0 : player->sectorY - 1;
	int endX = (player->sectorX == SECTOR_MAX_X - 1) ? player->sectorX : player->sectorX + 1;
	int endY = (player->sectorY == SECTOR_MAX_Y - 1) ? player->sectorY : player->sectorY + 1;

	std::vector<DWORD64> sendSids;
	int reserveSize = 0;
	{
		std::shared_lock<SRWLock> locks[9];
		int idx = 0;
		for (int y = beginY; y <= endY; y++)
		{
			for (int x = beginX; x <= endX; x++)
			{
				locks[idx++] = std::shared_lock<SRWLock>(_sectors[y][x]._lock);	// rvalue 이동 대입
				reserveSize += (int)_sectors[y][x]._players.size();
			}
		}

		sendSids.reserve(reserveSize);

		for (int y = beginY; y <= endY; y++)
		{
			for (int x = beginX; x <= endX; x++)
			{
				for (Player* target : _sectors[y][x]._players)
				{
					if (target->isLogin == FALSE)
						continue;
					sendSids.push_back(target->sessionId);
				}
			}
		}
	}

	for (DWORD64 sid : sendSids)
		SendPacket(sid, resPacket);

	Packet::Free(resPacket);
}

void ChatServer::PacketProcHeartbeat(Player* player, Packet* packet)
{
	// ProcessRecv 에서 갱신 됨.
}

void ChatServer::mpResLogin(Packet* packet, BYTE status, INT64 accountNo)
{
	(*packet) << (WORD)en_PACKET_CS_CHAT_RES_LOGIN << status << accountNo;
}

void ChatServer::mpResSectorMove(Packet* packet, INT64 accountNo, WORD sectorX, WORD sectorY)
{
	(*packet) << (WORD)en_PACKET_CS_CHAT_RES_SECTOR_MOVE << accountNo << sectorX << sectorY;
}

void ChatServer::mpResMessage(Packet* packet, INT64 accountNo, const WCHAR* id, const WCHAR* nickname, WORD msgLen, const WCHAR* message)
{
	(*packet) << (WORD)en_PACKET_CS_CHAT_RES_MESSAGE << accountNo;
	packet->PutData((char*)id, sizeof(WCHAR) * ID_MAX_SIZE);
	packet->PutData((char*)nickname, sizeof(WCHAR) * NICK_NAME_MAX_SIZE);
	(*packet) << msgLen;
	packet->PutData((char*)message, msgLen);
}

Player* ChatServer::FindPlayer(DWORD64 sessionID)
{
	std::shared_lock<SRWLock> readLock(_sessionMapLock);
	auto iter = _sessionMap.find(sessionID);
	if (iter == _sessionMap.end())
		return nullptr;
	return iter->second;
}

void ChatServer::DisconnectPlayer(Player* player, DisconnectType type)
{
	if (player->isDisconnecting)
		return;
	player->isDisconnecting = TRUE;
	if (Disconnect(player->sessionId))
		InterlockedIncrement64(&_disconnectCount[type]);
}

void ChatServer::DisconnectSession(DWORD64 sessionID, DisconnectType type)
{
	if (Disconnect(sessionID))
		InterlockedIncrement64(&_disconnectCount[type]);
}