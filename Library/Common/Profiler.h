#pragma once
#include <Windows.h>

#define PROFILE

#ifdef PROFILE
#define PRO_CONCAT_INNER(a, b)	a##b
#define PRO_CONCAT(a, b)		PRO_CONCAT_INNER(a, b)

#define PRO_BEGIN(TagName)	Profiler::Begin(TagName)
#define PRO_END(TagName)	Profiler::End(TagName)
#define PRO_SCOPE(TagName)	Profiler PRO_CONCAT(_proScope, __LINE__)(TagName)
#define PRO_OUT(FileName)	Profiler::Save(FileName)
#define PRO_RESET()			Profiler::Reset()
#else
#define PRO_BEGIN(TagName)	(void)0
#define PRO_END(TagName)	(void)0
#define PRO_SCOPE(TagName)	(void)0
#define PRO_OUT(FileName)	(void)0
#define PRO_RESET()			(void)0
#endif

class Profiler
{
public:
	Profiler(const WCHAR* name) : _name(name) { Begin(_name); }
	~Profiler() { End(_name); }

	Profiler(const Profiler&) = delete;
	Profiler& operator=(const Profiler&) = delete;

	static void Begin(const WCHAR* name);
	static void End(const WCHAR* name);
	static bool Save(const WCHAR* fileName);
	static void Reset();

private:
	const WCHAR* _name;
};