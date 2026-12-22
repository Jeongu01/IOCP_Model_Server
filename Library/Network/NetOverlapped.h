#pragma once

#include <Winsock2.h>

enum class NetCompletionType
{
	RECV,			// WSARecv 완료
	SEND,			// WSASend 완료
	SEND_REQ,		// PQCS : 송신 요청
	GROUP_EXEC,		// PQCS : 그룹 실행 요청
	MONITOR,		// PQCS : 모니터링 요청
};

struct NetOverlapped
{
	OVERLAPPED overlapped;
	NetCompletionType type;

	NetOverlapped(NetCompletionType type) : type(type)
	{
		ZeroMemory(&overlapped, sizeof(overlapped));
	}
};