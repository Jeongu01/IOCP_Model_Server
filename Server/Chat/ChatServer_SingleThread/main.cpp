#include "ChatServer.h"
#include <conio.h>
#include <cstdio>
#include "CrashDump.h"

static const char* g_netDisconnNames[] = { "BadCode", "BadLength", "BadChecksum" };
static const char* g_disconnNames[] = {
	"Timeout",
	"Login_Already", "Login_BadLength", "Login_Duplicate",
	"Move_NotLogin", "Move_BadLength", "Move_AccountMismatch", "Move_OutOfRange", //"Move_SameSector",
	"Msg_NotLogin", "Msg_NoSector", "Msg_BadLength", "Msg_AccountMismatch", "Msg_BadMsgLength",
	"UnknownType",
};

struct MonitorSnapshot
{
	ULONGLONG time;
	LONG64 accept;
	LONG64 recvMessage;
	LONG64 sendMessage;
	LONG64 wsaRecv;
	LONG64 wsaSend;
	LONG64 update;
	LONG64 updateType[ChatServer::UPDATE_TYPE_MAX];
	LONG64 netDisconn[CNetServer::NET_DISCONN_TYPE_MAX];
	LONG64 disconn[ChatServer::DISCONN_TYPE_MAX];
};

static void TakeSnapshot(ChatServer& server, MonitorSnapshot& snap)
{
	snap.time = GetTickCount64();
	snap.accept = server.GetAcceptTotal();
	snap.recvMessage = server.GetRecvMessageTotal();
	snap.sendMessage = server.GetSendMessageTotal();
	snap.wsaRecv = server.GetWSARecvTotal();
	snap.wsaSend = server.GetWSASendTotal();
	snap.update = server.GetUpdateTotal();
	for (int i = 0; i < ChatServer::UPDATE_TYPE_MAX; i++)
		snap.updateType[i] = server.GetUpdateCount((ChatServer::UpdateType)i);
	for (int i = 0; i < CNetServer::NET_DISCONN_TYPE_MAX; i++)
		snap.netDisconn[i] = server.GetNetDisconnectCount((CNetServer::NetDisconnectType)i);
	for (int i = 0; i < ChatServer::DISCONN_TYPE_MAX; i++)
		snap.disconn[i] = server.GetDisconnectCount((ChatServer::DisconnectType)i);
}

// 1초 간격 두 누적 값의 차이 → 초당 횟수 (Sleep 오차는 실제 경과 시간으로 보정)
static LONG64 CalcTPS(LONG64 cur, LONG64 prev, ULONGLONG elapsedMs)
{
	if (elapsedMs == 0)
		return 0;
	return (cur - prev) * 1000 / (LONG64)elapsedMs;
}
static void PrintMonitor(ChatServer& server, const MonitorSnapshot& cur, const MonitorSnapshot& prev)
{
	ULONGLONG elapsed = cur.time - prev.time;
	const LONG64* ct = cur.updateType;
	const LONG64* pt = prev.updateType;

	printf("==================================================\n\n");
	printf("SessionNum                    : %10d sessions\n", server.GetSessionCount());
	printf("PacketPool (Use/Cap)          : %10lld / %lu packets\n", Packet::GetUseCount(), Packet::GetCapacityCount());
	printf("\n");
	printf("PlayerData_Pool (Use/Cap)     : %10lld / %lu players\n", server.GetPlayerPoolUseCount(), server.GetPlayerPoolCapacity());
	printf("Player Count                  : %10ld players\n", server.GetPlayerCount());
	printf("\n");
	printf("Accept Total                  : %10lld times\n", cur.accept);
	printf("Accept TPS                    : %10lld /s\n", CalcTPS(cur.accept, prev.accept, elapsed));
	printf("Update TPS (Total)            : %10lld /s\n", CalcTPS(cur.update, prev.update, elapsed));
	printf("  Accept                      : %10lld /s\n", CalcTPS(ct[ChatServer::UPDATE_ACCEPT], pt[ChatServer::UPDATE_ACCEPT], elapsed));
	printf("  Release                     : %10lld /s\n", CalcTPS(ct[ChatServer::UPDATE_RELEASE], pt[ChatServer::UPDATE_RELEASE], elapsed));
	printf("  Login                       : %10lld /s\n", CalcTPS(ct[ChatServer::UPDATE_LOGIN], pt[ChatServer::UPDATE_LOGIN], elapsed));
	printf("  SectorMove                  : %10lld /s\n", CalcTPS(ct[ChatServer::UPDATE_SECTOR_MOVE], pt[ChatServer::UPDATE_SECTOR_MOVE], elapsed));
	printf("  Message                     : %10lld /s\n", CalcTPS(ct[ChatServer::UPDATE_MESSAGE], pt[ChatServer::UPDATE_MESSAGE], elapsed));
	printf("  Heartbeat                   : %10lld /s\n", CalcTPS(ct[ChatServer::UPDATE_HEARTBEAT], pt[ChatServer::UPDATE_HEARTBEAT], elapsed));
	printf("  Timeout                     : %10lld /s\n", CalcTPS(ct[ChatServer::UPDATE_TIMEOUT], pt[ChatServer::UPDATE_TIMEOUT], elapsed));
	printf("\n");
	LONG64 netTotal = 0, contentsTotal = 0;
	for (int i = 0; i < CNetServer::NET_DISCONN_TYPE_MAX; i++)  netTotal += cur.netDisconn[i];
	for (int i = 0; i < ChatServer::DISCONN_TYPE_MAX; i++)      contentsTotal += cur.disconn[i];

	printf("Server Disconnect (Library)   : %10lld times\n", netTotal);
	for (int i = 0; i < CNetServer::NET_DISCONN_TYPE_MAX; i++)
		printf("  %-28s: %10lld times\n", g_netDisconnNames[i], cur.netDisconn[i]);
	printf("\n");

	printf("Server Disconnect (Contents)  : %10lld times\n", contentsTotal);
	for (int i = 0; i < ChatServer::DISCONN_TYPE_MAX; i++)
		printf("  %-28s: %10lld times\n", g_disconnNames[i], cur.disconn[i]);
	printf("\n");

	printf("RecvMessageTPS                : %10lld /s\n", CalcTPS(cur.recvMessage, prev.recvMessage, elapsed));
	printf("SendMessageTPS                : %10lld /s\n", CalcTPS(cur.sendMessage, prev.sendMessage, elapsed));
	printf("WSARecvTPS                    : %10lld /s\n", CalcTPS(cur.wsaRecv, prev.wsaRecv, elapsed));
	printf("WSASendTPS                    : %10lld /s\n", CalcTPS(cur.wsaSend, prev.wsaSend, elapsed));
	printf("\n");
}

#define SERVER_IP			"0.0.0.0"
#define SERVER_PORT			20907

jeongu::CrashDump g_crashDump;

int main()
{
	ChatServer server;

	if (!server.Start(
		SERVER_IP,
		SERVER_PORT,
		5,
		3,
		FALSE,
		20000))
	{
		printf("Server start failed. WSAGetLastError = %d\n", WSAGetLastError());
		server.Stop();
		return 1;
	}

	printf("ChatServer started. [Q] quit\n");
	printf("  IP / Port    : %s : %d\n", SERVER_IP, SERVER_PORT);

	MonitorSnapshot prev, cur;
	TakeSnapshot(server, prev);

	while (true)
	{
		Sleep(1000);

		if (_kbhit())
		{
			int key = _getch();
			if (key == 'q' || key == 'Q')
				break;
		}

		TakeSnapshot(server, cur);
		PrintMonitor(server, cur, prev);
		prev = cur;
	}

	server.Stop();
	printf("ChatServer stopped.\n");
	return 0;
}