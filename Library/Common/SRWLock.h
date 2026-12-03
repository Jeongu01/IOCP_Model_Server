#pragma once
#include <Windows.h>

/*
* SRWLOCK 래퍼
*/
class SRWLock
{
public:
	SRWLock() { InitializeSRWLock(&_lock); }
	SRWLock(const SRWLock&) = delete;
	SRWLock& operator=(const SRWLock&) = delete;

	void lock() { AcquireSRWLockExclusive(&_lock); }
	void unlock() { ReleaseSRWLockExclusive(&_lock); }
	bool try_lock() { return TryAcquireSRWLockExclusive(&_lock) != 0; }
	void lock_shared() { AcquireSRWLockShared(&_lock); }
	void unlock_shared() { ReleaseSRWLockShared(&_lock); }
private:
	SRWLOCK _lock;
};

/*
* 쓰기 락 가드
*/
class WriteSRWLock
{
public:
	WriteSRWLock(SRWLock& lock) : _lock(lock) { _lock.lock(); }
	~WriteSRWLock() { _lock.unlock(); }

	WriteSRWLock(const WriteSRWLock&) = delete;
	WriteSRWLock& operator=(const WriteSRWLock&) = delete;
private:
	SRWLock& _lock;
};

/*
* 읽기 락 가드
*/
class ReadSRWLock
{
public:
	ReadSRWLock(SRWLock& lock) : _lock(lock) { _lock.lock_shared(); }
	~ReadSRWLock() { _lock.unlock_shared(); }

	ReadSRWLock(const ReadSRWLock&) = delete;
	ReadSRWLock& operator=(const ReadSRWLock&) = delete;
private:
	SRWLock& _lock;
};

