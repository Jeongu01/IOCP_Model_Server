#include "PerformanceMonitor.h"
#include <stdio.h>
#include <vector>

PerformanceMonitor::PerformanceMonitor() : 
	_processPrivateBytes(0), _processNonpagedBytes(0), _availableMBytes(0), 
	_nonpagedBytes(0), _networkRecvBytes(0), _networkSendBytes(0)
{

	// 프로세스 이름 얻기
	WCHAR exePath[MAX_PATH];
	GetModuleFileNameW(NULL, exePath, MAX_PATH);

	WCHAR* processName = wcsrchr(exePath, L'\\');
	processName = (processName == nullptr) ? exePath : processName + 1;

	WCHAR* ext = wcsrchr(processName, L'.');
	if (ext != nullptr)
		*ext = L'\0';

	// PDH 쿼리 핸들 생성
	PdhOpenQuery(NULL, NULL, &_query);

	// 프로세스 카운터 경로 만들기
	WCHAR privateBytesPath[MAX_PATH + 64];
	WCHAR nonpagedBytesPath[MAX_PATH + 64];
	swprintf_s(privateBytesPath, L"\\Process(%s)\\Private Bytes", processName);
	swprintf_s(nonpagedBytesPath, L"\\Process(%s)\\Pool Nonpaged Bytes", processName);

	// 카운터 등록
	PdhAddCounter(_query, privateBytesPath, NULL, &_processPrivateBytesCounter);
	PdhAddCounter(_query, nonpagedBytesPath, NULL, &_processNonpagedBytesCounter);
	PdhAddCounter(_query, L"\\Memory\\Available MBytes", NULL, &_availableMBytesCounter);
	PdhAddCounter(_query, L"\\Memory\\Pool Nonpaged Bytes", NULL, &_nonpagedBytesCounter);
	PdhAddCounter(_query, L"\\Network Interface(*)\\Bytes Received/sec", NULL, &_networkRecvBytesCounter);
	PdhAddCounter(_query, L"\\Network Interface(*)\\Bytes Sent/sec", NULL, &_networkSendBytesCounter);

	// 첫 갱신
	PdhCollectQueryData(_query);
}

PerformanceMonitor::~PerformanceMonitor()
{
	PdhCloseQuery(_query);
}

void PerformanceMonitor::Update()
{
	// CPU 사용률 갱신
	_cpu.UpdateCpuTime();

	// PDH 카운터 갱신
	PdhCollectQueryData(_query);

	// 갱신된 값 얻기
	_processPrivateBytes =	GetCounterValue(_processPrivateBytesCounter);
	_processNonpagedBytes = GetCounterValue(_processNonpagedBytesCounter);
	_availableMBytes =		GetCounterValue(_availableMBytesCounter);
	_nonpagedBytes =		GetCounterValue(_nonpagedBytesCounter);
	_networkRecvBytes =		GetCounterArraySum(_networkRecvBytesCounter);
	_networkSendBytes =		GetCounterArraySum(_networkSendBytesCounter);
}

double PerformanceMonitor::GetCounterValue(PDH_HCOUNTER counter)
{
	PDH_FMT_COUNTERVALUE counterVal;
	if (ERROR_SUCCESS != PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE, NULL, &counterVal))
		return 0;
	return counterVal.doubleValue;
}

double PerformanceMonitor::GetCounterArraySum(PDH_HCOUNTER counter)
{
	DWORD bufferSize = 0;
	DWORD itemCount = 0;	// NIC 개수

	// 필요한 버퍼 크기 얻기
	PdhGetFormattedCounterArray(counter, PDH_FMT_DOUBLE, &bufferSize, &itemCount, NULL);

	if (bufferSize == 0)
		return 0;

	// 실제 값 얻기
	std::vector<BYTE> buffer(bufferSize);
	PDH_FMT_COUNTERVALUE_ITEM* items = (PDH_FMT_COUNTERVALUE_ITEM*)buffer.data();

	if (ERROR_SUCCESS != PdhGetFormattedCounterArray(counter, PDH_FMT_DOUBLE, &bufferSize, &itemCount, items))
		return 0;

	double sum = 0;
	for (DWORD i = 0; i < itemCount; i++)
		sum += items[i].FmtValue.doubleValue;

	return sum;
}
