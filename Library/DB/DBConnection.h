#pragma once
#include <WinSock2.h>
#include <mysql.h>
#include <string>

/*
* DB 접속 정보
*/
struct DBInfo
{
	std::string host;
	std::string user;
	std::string password;
	std::string database;
	unsigned int port = 0;
};

/*
* MySQL C API를 래핑하여 DB 연결, 쿼리 실행을 관리하는 클래스
*/
class DBConnection
{
public:
	DBConnection();
	~DBConnection();

	DBConnection(const DBConnection&) = delete;
	DBConnection& operator=(const DBConnection&) = delete;

	bool Connect(const DBInfo& info);
	void Disconnect();

	bool Query(const char* format, ...);
	MYSQL_RES* StoreResult();
	void FreeResult(MYSQL_RES* result);

	bool Begin();
	bool Commit();
	bool Rollback();
	bool Ping();
	
	uint64_t AffectedRows();
	unsigned int ErrorNo();
	const char* Error();
	const char* LastQuery() const { return _query; }

private:

	bool FlushResults();

	MYSQL _mysql;
	bool _connected;
	char _query[4096];
};

