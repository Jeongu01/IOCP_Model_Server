#pragma once
#include <WinSock2.h>
#include "LockFreeQueue.h"
#include <vector>
#include "PacketBuffer.h"
#include "NetOverlapped.h"

class CNetServer;
struct NetSession;

#define NONE_GROUP	0

class CGroup
{
	friend class CNetServer;

public:
	CGroup();
	virtual ~CGroup() {}

	// 컨텐츠 콜백
	virtual void OnEnter(DWORD64 sessionID) = 0;
	virtual void OnLeave(DWORD64 sessionID) = 0;
	virtual void OnRecv(DWORD64 sessionID, Packet* packet) = 0;
	virtual void OnRelease(DWORD64 sessionID) = 0;
	virtual void OnUpdate(DWORD64 deltaMs) = 0;

protected:
	// 컨텐츠 API
	bool SendPacket(DWORD64 sessionID, Packet* packet);
	bool Disconnect(DWORD64 sessionID);
	bool MoveGroup(DWORD64 sessionID, CGroup* target);

private:
	// 그룹 처리
	void Run();

	void ProcessEnters();
	void ProcessMembers();
	void ProcessFrame();
	void ProcessMoves();

	// 세션 관리
	void AddMember(NetSession* session);
	void RemoveMember(NetSession* session);
	void ReleaseMember(NetSession* session);

	void DrainRecvQ(NetSession* session, bool callOnRecv);

private:
	static const LONG STATE_IDLE	= 0;
	static const LONG STATE_RUNNING	= 1;
	static const LONG STATE_PENDING = 1 << 1;

private:
	CNetServer* _server;
	volatile LONG _state;

	// 세션 관리
	LockFreeQueue<NetSession*> _enterQ;
	std::vector<NetSession*> _members;
	std::vector<NetSession*> _moveMembers;
	std::vector<NetSession*> _releaseMembers;

	NetOverlapped _groupExecOverlapped;

	// 프레임 관리
	DWORD _frameInterval;
	DWORD64 _lastUpdateTick;
	volatile DWORD64 _nextFrameTick;
};