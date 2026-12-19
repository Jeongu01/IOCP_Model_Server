#include "Profiler.h"
#include <stdio.h>
#include <map>
#include <string>
#include "CrashDump.h"
#include "Utils.h"

namespace
{
	constexpr int MAX_THREADS = 64;
	constexpr int MAX_TAGS = 128;
	constexpr int MAX_NAME_LEN = 64;

	struct Info
	{
		bool			isRunning;			// 프로파일의 사용 여부
		WCHAR			name[MAX_NAME_LEN];	// 프로파일 샘플 이름
		LARGE_INTEGER	startTime;			// 프로파일 샘플 실행 시간
		__int64			totalTime;			// 전체 사용 시간
		__int64			minTime;			// 최소 사용 시간
		__int64			maxTime;			// 최대 사용 시간
		__int64			secondMaxTime;		// 2번째 최대 사용 시간
		__int64			callCount;			// 누적 호출 횟수
	};

	struct Total
	{
		__int64	totalTime = 0;			// 전체 사용 시간
		__int64	callCount = 0;			// 누적 호출 횟수
		__int64	avgTime = 0;			// 평균 계산용 시간 (스레드별 최소, 최대 제외)
		__int64	avgCallCount = 0;		// 평균 계산용 호출 수
		__int64	minTime = LLONG_MAX;	// 최소 사용 시간
		__int64	maxTime = 0;			// 최대 사용 시간
		__int64	secondMaxTime = 0;		// 2번째 최대 사용 시간
	};

	using TotalMap = std::map<std::wstring, Total>;

	Info				s_profiles[MAX_THREADS][MAX_TAGS];	// 스레드별 프로파일링 배열
	volatile int		s_profileCount[MAX_THREADS];		// 스레드별 프로파일링 수
	volatile LONG		s_resetRequested[MAX_THREADS];		// 스레드별 초기화 요청
	volatile LONG		s_threadCount = 0;
	thread_local int	t_threadIndex = -1;					// 현재 스레드의 프로파일링 배열 인덱스
}

static void ResetInfo(Info& info)
{
	info.totalTime = 0;
	info.minTime = LLONG_MAX;
	info.maxTime = 0;
	info.secondMaxTime = 0;
	info.callCount = 0;
}

static int Find(const WCHAR* name)
{
	const Info* profiles = s_profiles[t_threadIndex];
	int count = s_profileCount[t_threadIndex];
	for (int i = 0; i < count; i++)
	{
		if (wcscmp(profiles[i].name, name) == 0)
			return i;
	}
	return -1;
}

static bool MakeSavePath(const WCHAR* fileName, WCHAR *path)
{
	WCHAR profileDir[MAX_PATH];
	if (MakeOutputDir(L"Profile", profileDir) == false)
		return false;

	SYSTEMTIME st;
	GetLocalTime(&st);
	if (_snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%ls%02d%02d%02d_%02d%02d%02d_%ls.csv",
		profileDir,
		st.wYear % 100, st.wMonth, st.wDay,
		st.wHour, st.wMinute, st.wSecond,
		fileName) < 0)
		return false;

	return true;
}

static void Collect(TotalMap& totals)
{
	int threadCount = s_threadCount;
	if (threadCount > MAX_THREADS)
		threadCount = MAX_THREADS;

	for (int t = 0; t < threadCount; t++)
	{
		bool resetPending = s_resetRequested[t] != 0;
		int profileCount = s_profileCount[t];

		for (int p = 0; p < profileCount; p++)
		{
			const Info& info = s_profiles[t][p];

			Total& total = totals[info.name];
			if (resetPending)
				continue;

			__int64 totalTime = info.totalTime;
			__int64 minTime = info.minTime;
			__int64 maxTime = info.maxTime;
			__int64 secondMaxTime = info.secondMaxTime;
			__int64 callCount = info.callCount;
			if (callCount == 0 || minTime == LLONG_MAX)
				continue;

			total.minTime = min(minTime, total.minTime);
			total.maxTime = max(maxTime, total.maxTime);
			total.secondMaxTime = max(secondMaxTime, total.secondMaxTime);

			total.totalTime += totalTime;
			total.callCount += callCount;

			if (callCount > 2)
			{
				total.avgCallCount += callCount - 2;
				total.avgTime += totalTime - minTime - maxTime;
			}
		}
	}
}

static bool Write(const WCHAR* path, const TotalMap& totals)
{
	FILE* fp = nullptr;
	if (_wfopen_s(&fp, path, L"wt, ccs=UTF-8") != 0 || fp == nullptr)
		return false;

	LARGE_INTEGER freq;
	QueryPerformanceFrequency(&freq);
	const double dFreq = (double)freq.QuadPart;
	auto toUs = [dFreq](__int64 ticks) { return ticks * 1'000'000.0 / dFreq; };

	fwprintf(fp, L"Name,Total(us),Average(us),Min(us),Max(us),Max2nd(us),Call\n");

	for (auto& pair : totals)
	{
		const Total& total = pair.second;

		if (total.callCount == 0)
		{
			fwprintf(fp, L"%ls,0,,,,,0\n", pair.first.c_str());
			continue;
		}

		double avgUs = (total.avgCallCount > 0)
			? toUs(total.avgTime) / total.avgCallCount
			: toUs(total.totalTime) / total.callCount;

		fwprintf(fp, L"%ls,%.4f,%.4f,%.4f,%.4f,%.4f,%lld\n",
			pair.first.c_str(),
			toUs(total.totalTime),
			avgUs,
			toUs(total.minTime),
			toUs(total.maxTime),
			toUs(total.secondMaxTime),
			total.callCount);
	}

	return fclose(fp) == 0;
}

void Profiler::Begin(const WCHAR* name)
{
	if (t_threadIndex == -1)
	{
		t_threadIndex = InterlockedIncrement(&s_threadCount) - 1;
		if (t_threadIndex >= MAX_THREADS)
			jeongu::CrashDump::Crash();
	}

	Info* profiles = s_profiles[t_threadIndex];

	// 리셋
	if (s_resetRequested[t_threadIndex] != 0
		&& InterlockedCompareExchange(&s_resetRequested[t_threadIndex], 0, 1) == 1)
	{
		int count = s_profileCount[t_threadIndex];
		for (int i = 0; i < count; i++)
			ResetInfo(profiles[i]);
	}

	// 찾기 및 생성
	int idx = Find(name);
	if (idx == -1)
	{
		idx = s_profileCount[t_threadIndex];
		if (idx >= MAX_TAGS)
			return;

		// 이름이 길거나 ',' 가 들어간 경우
		if (wcslen(name) >= MAX_NAME_LEN || wcschr(name, L',') != nullptr)
			jeongu::CrashDump::Crash();

		wcscpy_s(profiles[idx].name, name);
		ResetInfo(profiles[idx]);

		s_profileCount[t_threadIndex]++;
	}

	Info& info = profiles[idx];
	if (info.isRunning == true) 
		return;

	info.isRunning = true;
	QueryPerformanceCounter(&info.startTime);
}

void Profiler::End(const WCHAR* name)
{
	if (t_threadIndex == -1)
		return;

	LARGE_INTEGER endTime;
	QueryPerformanceCounter(&endTime);

	int idx = Find(name);
	if (idx == -1) 
		return;

	Info& info = s_profiles[t_threadIndex][idx];
	if (info.isRunning == false)
		return;

	__int64 runTime = endTime.QuadPart - info.startTime.QuadPart;
	info.isRunning = false;
	info.totalTime += runTime;
	
	info.minTime = min(runTime, info.minTime);
	if (runTime > info.maxTime)
	{
		info.secondMaxTime = info.maxTime;
		info.maxTime = runTime;
	}
	else if (runTime > info.secondMaxTime)
	{
		info.secondMaxTime = runTime;
	}

	info.callCount++;
}

bool Profiler::Save(const WCHAR* fileName)
{
	WCHAR path[MAX_PATH];
	if (MakeSavePath(fileName, path) == false)
		return false;

	TotalMap totals;
	Collect(totals);
	return Write(path, totals);
}

void Profiler::Reset(void)
{
	int threadCount = s_threadCount;
	if (threadCount > MAX_THREADS)
		threadCount = MAX_THREADS;

	for (int t = 0; t < threadCount; t++)
		InterlockedExchange(&s_resetRequested[t], 1);
}