#pragma once

/*
* DB 작업 인터페이스
*/

class IDBJob
{
public:
	virtual ~IDBJob() {}
	virtual bool Exec(class DBConnection& db) = 0;
};
