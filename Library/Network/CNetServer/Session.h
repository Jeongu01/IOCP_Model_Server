#pragma once

#include <Winsock2.h>
#include "RingBuffer.h"
#include "PacketBuffer.h"
#include "LockFreeQueue.h"
#include "CGroup.h"
#include <cstddef>

enum class CompletionType
{
	RECV,			// WSARecv 완료
	SEND,			// WSASend 완료
	SEND_REQ,		// PQCS : 송신 요청
	GROUP_EXEC,		// PQCS : 그룹 실행 요청
};

struct MyOverlapped
{
	OVERLAPPED overlapped;
	CompletionType type;

	MyOverlapped(CompletionType type) : type(type)
	{
		ZeroMemory(&overlapped, sizeof(overlapped));
	}
};

#define INVALID_SESSION	0

struct Session
{
	enum
	{
		MAX_SEND_PACKET = 100,			// WSASend 1회에 묶는 최대 Packet 수
		RECV_BUFFER_SIZE = 2000,		// RecvQ 크기
		INDEX_BITS = 16,				// sessionID 하위 16bit = 세션 배열 index
		INDEX_MASK = 0xFFFF
	};

	static const LONG RELEASE_FLAG = (LONG)0x8000'0000;		// ioCount 최상위 비트 : Release 플래그

	SOCKET sock;
	DWORD64 sessionID;
	RingBuffer recvBuffer;			// TCP 원시 데이터 수신용
	LockFreeQueue<Packet*> recvQ;	// 완성된 패킷 대기열
	LockFreeQueue<Packet*> sendQ;
	Packet* sendingPackets[MAX_SEND_PACKET];	// 송신 중인 패킷들. 정상 완료 시 전부 Free
	int sendingCount;

	MyOverlapped recvOverlapped;
	MyOverlapped sendOverlapped;
	char ip[16];
	USHORT port;
	LONG ioCount;
	LONG isSending;
	LONG isDisconnecting;

	alignas(16) CGroup* group;	// 소속 그룹
	volatile LONG64 releasing;
	CGroup* targetGroup;	// 이동할 그룹
	int groupIndex;	// 소속 그룹의 세션 배열 내 인덱스

	Session() :
		sock(INVALID_SOCKET),
		sessionID(INVALID_SESSION),
		recvBuffer(RECV_BUFFER_SIZE + 1),
		sendingPackets(),
		sendingCount(0),
		recvOverlapped(CompletionType::RECV),
		sendOverlapped(CompletionType::SEND),
		port(0),
		ioCount(RELEASE_FLAG),
		isSending(FALSE),
		isDisconnecting(TRUE),
		group(NONE_GROUP),
		releasing(0),
		targetGroup(nullptr),
		groupIndex(-1)
	{
		ip[0] = '\0';
	}

	/**
	 * @brief 새 접속용 초기화 (배열 재사용이라 이전 접속의 값을 반드시 지움)
	 * @param (s)소켓 (id)sessionID (ipAddr)IP (portNum)포트
	 * @return 없음
	 */
	void Init(SOCKET s, DWORD64 id, const char* ipAddr, USHORT portNum)
	{
		sock = s;
		strncpy_s(ip, ipAddr, _TRUNCATE);
		port = portNum;
		recvBuffer.ClearBuffer();
		sendingCount = 0;
		isSending = FALSE;
		isDisconnecting = FALSE;
		sessionID = id;
		group = NONE_GROUP;
		releasing = 0;
		targetGroup = nullptr;
		groupIndex = -1;
	}

	/**
	 * @brief 해제 표시(releasing = 1)를 세우고 그 순간의 소속 그룹을 반환
	 */
	CGroup* MarkReleasing()
	{
		LONG64 comparand[2] = { (LONG64)group, 0 };
		while (InterlockedCompareExchange128(
			(volatile LONG64*)&group,
			1,
			comparand[0],
			comparand) == 0)
		{
		}
		return (CGroup*)comparand[0];
	}
};

static_assert(offsetof(Session, releasing) == offsetof(Session, group) + 8,
	"CAS128: releasing은 group 바로 뒤에 있어야함");

static_assert(offsetof(Session, group) % 16 == 0,
	"CAS128: group은 16바이트 경계에 있어야 함");
