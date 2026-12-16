#pragma once

#include <Pdh.h>
#include "CpuUsage.h"

#pragma comment(lib,"Pdh.lib")

class PerformanceMonitor
{
public:
	PerformanceMonitor();
	~PerformanceMonitor();

	void Update();

	// CPU
	float ProcessorTotal()	{ return _cpu.ProcessorTotal(); }
	float ProcessorUser()	{ return _cpu.ProcessorUser(); }
	float ProcessorKernel()	{ return _cpu.ProcessorKernel(); }
	float ProcessTotal()	{ return _cpu.ProcessTotal(); }
	float ProcessUser()		{ return _cpu.ProcessUser(); }
	float ProcessKernel()	{ return _cpu.ProcessKernel(); }

	// 메모리
	double ProcessPrivateBytes() { return _processPrivateBytes; }
	double ProcessNonpagedBytes() { return _processNonpagedBytes; }
	double AvailableMBytes() { return _availableMBytes; }
	double NonpagedBytes() { return _nonpagedBytes; }

	// 네트워크 (모든 NIC 합계)
	double NetworkRecvBytes() { return _networkRecvBytes; }
	double NetworkSendBytes() { return _networkSendBytes; }


private:
	double GetCounterValue(PDH_HCOUNTER counter);
	double GetCounterArraySum(PDH_HCOUNTER counter);

private:
	CpuUsage _cpu;

	PDH_HQUERY _query;

	PDH_HCOUNTER _processPrivateBytesCounter;
	PDH_HCOUNTER _processNonpagedBytesCounter;
	PDH_HCOUNTER _availableMBytesCounter;
	PDH_HCOUNTER _nonpagedBytesCounter;
	PDH_HCOUNTER _networkRecvBytesCounter;
	PDH_HCOUNTER _networkSendBytesCounter;

	double _processPrivateBytes;	// 실제 유저 메모리 사용량
	double _processNonpagedBytes;	// 프로세스 논페이지드 메모리
	double _availableMBytes;		// 사용 가능 메모리
	double _nonpagedBytes;			// 논페이지드 메모리
	double _networkRecvBytes;		// 네트워크 수신량
	double _networkSendBytes;		// 네트워크 송신량
};

