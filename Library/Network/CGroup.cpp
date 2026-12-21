#include "CGroup.h"
#include "CNetServer.h"
#include <algorithm>
#include "Utils.h"
#include "NetSession.h"

CGroup::CGroup()
	: _server(nullptr), _state(STATE_IDLE), _groupExecOverlapped(NetCompletionType::GROUP_EXEC),
	_frameInterval(0), _nextFrameTick(0), _lastUpdateTick(0)
{

}

bool CGroup::SendPacket(DWORD64 sessionID, Packet* packet)
{ 
	return _server->SendPacket(sessionID, packet); 
}

bool CGroup::Disconnect(DWORD64 sessionID)
{
	return _server->Disconnect(sessionID); 
}

bool CGroup::MoveGroup(DWORD64 sessionID, CGroup* target)
{ 
	return _server->MoveGroup(sessionID, target, this); 
}

// 그룹 처리
void CGroup::Run()
{
	ProcessEnters();	// 1. EnterQ 비우기
	ProcessMembers();	// 2. 세션 순회
	ProcessFrame();		// 3. 프레임 처리
	ProcessMoves();		// 4. 그룹 이동 처리
}

void CGroup::ProcessEnters()
{
	NetSession* session;
	while (_enterQ.Dequeue(session))
	{
		AddMember(session);
		OnEnter(session->sessionID);
	}
}

void CGroup::ProcessMembers()
{
	int i = 0;
	int size = (int)_members.size();
	while (i < size)
	{
		NetSession* session = _members[i];

		// 세션 릴리즈
		if (session->releasing && session->targetGroup == nullptr)
		{
			ReleaseMember(session);
			size--;
			continue;	// i 자리에 마지막 원소가 옮겨와서 i 유지
		}

		// 패킷 처리
		DrainRecvQ(session, true);
		i++;
	}
}

void CGroup::ProcessFrame()
{
	if (_frameInterval == 0)
		return;

	DWORD64 now = GetTimeMs();
	if (now < _nextFrameTick)
		return;

	DWORD64 deltaMs = now - _lastUpdateTick;
	_lastUpdateTick = now;
	OnUpdate(deltaMs);

	_nextFrameTick += _frameInterval;
	if (now >= _nextFrameTick)	// 밀린 주기만큼 건너뛰기
		_nextFrameTick += ((now - _nextFrameTick) / _frameInterval + 1) * _frameInterval;
}

void CGroup::ProcessMoves()
{
	for (int i = 0; i < _moveMembers.size(); i++)
	{
		NetSession* session = _moveMembers[i];
		if (session->targetGroup == nullptr)
			__debugbreak();

		OnLeave(session->sessionID);

		DrainRecvQ(session, false);	// 이동 시 남은 패킷 폐기

		RemoveMember(session);	// 멤버에서 제거
	}
}

void CGroup::AddMember(NetSession* session)
{
	session->groupIndex = (int)_members.size();
	_members.push_back(session);
}

void CGroup::RemoveMember(NetSession* session)
{
	int index = session->groupIndex;
	if (index != _members.size() - 1)
	{
		std::swap(_members[index], _members.back());
		_members[index]->groupIndex = index;
	}
	_members.pop_back();

	session->groupIndex = -1;
}

void CGroup::ReleaseMember(NetSession* session)
{
	DrainRecvQ(session, true);

	OnRelease(session->sessionID);

	RemoveMember(session);

	_releaseMembers.push_back(session);
}

// recvQ를 끝까지 비움
void CGroup::DrainRecvQ(NetSession* session, bool callOnRecv)
{
	Packet* packet;
	while (session->recvQ.Dequeue(packet))
	{
		if (callOnRecv && session->targetGroup == nullptr)		// 이동 요청 시 남은 패킷 폐기
			OnRecv(session->sessionID, packet);
		Packet::Free(packet);
	}
}