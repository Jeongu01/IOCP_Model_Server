#pragma once

#include "LanClient.h"
#include "NetOverlapped.h"
#include "Logger.h"

/*
* 모니터링 서버 접속 정보
*/
struct MonitorConfig
{
	const char* ip = nullptr;
	USHORT port = 0;
	int serverNo = 0;
	DWORD interval = 1000;	// 수집 주기(ms)
};

/*
* 모니터링 값을 모으는 클래스
*/
class MonitorCollector
{
	friend class MonitorClient;
public:
	MonitorCollector();
	~MonitorCollector() = default;

	MonitorCollector(const MonitorCollector&) = delete;
	MonitorCollector& operator=(const MonitorCollector&) = delete;

	void Add(BYTE dataType, int value);
	void AddTPS(BYTE dataType, LONG64 total);

private:
	void Begin(DWORD interval);	// 새 수집 시작

private:
	static constexpr int MAX_DATA = 64;
	static constexpr int MAX_TYPE = 256;

	struct Data
	{
		BYTE dataType;
		int value;
	};

	Data _datas[MAX_DATA];
	int _dataCount;
	int _timeStamp;

	// TPS 계산용
	DWORD _interval;
	LONG64 _prevTotals[MAX_TYPE];
};

/*
* 모니터링 클라이언트
*/
class MonitorClient : public LanClient
{
	friend class CNetServer;
public:
	MonitorClient();

	void SetConfig(const MonitorConfig& config) { _config = config; }
	bool IsEnabled() const { return _config.ip != nullptr; }

	bool Start(IocpCore& iocp);
	void Stop();

	void UpdateTick(DWORD64 now);
	MonitorCollector& BeginCollect();
	void EndCollect();

private:
	bool SendData();

	// 가상함수 오버라이딩
	virtual void OnConnect() override;
	virtual void OnDisconnect() override;
	virtual void OnRecv(Packet* packet) override;
	virtual void OnConnectFail(DWORD errorCode) override;

private:
	MonitorConfig _config;
	MonitorCollector _collector;

	NetOverlapped _monitorOverlapped;
	DWORD64 _nextCollectTick;
	volatile LONG _isCollecting;
	volatile LONG _isLoginSent;

	Logger _log;
};