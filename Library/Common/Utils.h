#pragma once
#include <cstdint>
#include <chrono>

/*
* 시간
*/

inline uint64_t GetTimeMs()
{
	using namespace std::chrono;
	return (uint64_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

