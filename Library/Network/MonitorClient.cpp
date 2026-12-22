#include "MonitorClient.h"
#include "CrashDump.h"
#include "CommonProtocol.h"
#include <time.h>

/*
* MonitorCollector
*/

MonitorCollector::MonitorCollector() :
	_datas(), _dataCount(0), _timeStamp(0), 
	_interval(1000), _prevTotals()
{
}

void MonitorCollector::Add(BYTE dataType, int value)
{
	if (_dataCount >= MAX_DATA)
	{
		jeongu::CrashDump::Crash();
		return;
	}

	_datas[_dataCount].dataType = dataType;
	_datas[_dataCount].value = value;
	_dataCount++;
}

void MonitorCollector::AddTPS(BYTE dataType, LONG64 total)
{
	Add(dataType, (int)((total - _prevTotals[dataType]) * 1000 / _interval));
	_prevTotals[dataType] = total;
}

void MonitorCollector::Begin(DWORD interval)
{
	_dataCount = 0;
	_timeStamp = (int)time(NULL);
	_interval = interval;
}

/*
* MonitorClient
*/

MonitorClient::MonitorClient() : 
	_monitorOverlapped(NetCompletionType::MONITOR), _nextCollectTick(0),
	_isCollecting(FALSE), _isLoginSent(FALSE), _log(L"MonitorClient")
{
}

bool MonitorClient::Start(IocpCore& iocp)
{
	if (_config.ip == nullptr || _config.port == 0
		|| _config.serverNo <= 0 || _config.serverNo > 255
		|| _config.interval == 0)
	{
		_log.Log(LogLevel::LEVEL_ERROR, L"Start failed. Invalid config");
		return false;
	}

	return LanClient::Start(iocp, _config.ip, _config.port, TRUE);
}

void MonitorClient::Stop()
{
	while (_isCollecting)
		Sleep(1);
	
	LanClient::Stop();
}

void MonitorClient::UpdateTick(DWORD64 now)
{
	_nextCollectTick += _config.interval;
	if (_nextCollectTick <= now)
		_nextCollectTick = now + _config.interval;
}

MonitorCollector& MonitorClient::BeginCollect()
{
	_collector.Begin(_config.interval);
	return _collector;
}

void MonitorClient::EndCollect()
{
	if (SendData() == false)
		Connect();

	InterlockedExchange(&_isCollecting, FALSE);
}

bool MonitorClient::SendData()
{
	if (_isLoginSent == FALSE)
		return false;

	for (int i = 0; i < _collector._dataCount; i++)
	{
		const MonitorCollector::Data& data = _collector._datas[i];

		Packet* packet = Packet::Alloc();
		(*packet) << (WORD)en_PACKET_SS_MONITOR_DATA_UPDATE
			<< data.dataType << data.value << _collector._timeStamp;
		bool isSent = SendPacket(packet);
		Packet::Free(packet);

		if (isSent == false)
			return false;
	}

	return true;
}

void MonitorClient::OnConnect()
{
	Packet* packet = Packet::Alloc();
	(*packet) << (WORD)en_PACKET_SS_MONITOR_LOGIN << _config.serverNo;
	bool isSent = SendPacket(packet);
	Packet::Free(packet);

	if (isSent == true)
		InterlockedExchange(&_isLoginSent, TRUE);
}

void MonitorClient::OnDisconnect()
{
	InterlockedExchange(&_isLoginSent, FALSE);
}

void MonitorClient::OnRecv(Packet* packet)
{
	// 모니터링 서버는 응답을 보내지 않음
}

void MonitorClient::OnConnectFail(DWORD errorCode)
{
	// 로그는 LanClient에서 남기고, 재접속은 NetServer::MonitorProc 에서
}
