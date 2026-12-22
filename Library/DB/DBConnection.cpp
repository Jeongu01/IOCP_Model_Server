#include "DBConnection.h"
#include "Logger.h"
#include <stdio.h>
#include <cstdarg>

#pragma comment(lib, "libmysql.lib")

static Logger s_log(L"DB");

namespace 
{
	const unsigned int CONNECT_TIMEOUT_SEC = 5;
	const unsigned int READ_TIMEOUT_SEC = 30;
	const unsigned int WRITE_TIMEOUT_SEC = 30;
}

DBConnection::DBConnection() : _connected(false)
{
	_query[0] = '\0';
}

DBConnection::~DBConnection()
{
	Disconnect();
}

bool DBConnection::Connect(const DBInfo& info)
{
	if (_connected)
		return true;

	if (mysql_init(&_mysql) == nullptr)
	{
		s_log.Log(LogLevel::LEVEL_ERROR, L"mysql_init failed");
		return false;
	}

	mysql_options(&_mysql, MYSQL_SET_CHARSET_NAME, "utf8mb4");
	mysql_options(&_mysql, MYSQL_OPT_CONNECT_TIMEOUT, &CONNECT_TIMEOUT_SEC);
	mysql_options(&_mysql, MYSQL_OPT_READ_TIMEOUT, &READ_TIMEOUT_SEC);
	mysql_options(&_mysql, MYSQL_OPT_WRITE_TIMEOUT, &WRITE_TIMEOUT_SEC);

	if (mysql_real_connect(&_mysql, info.host.c_str(), info.user.c_str(), info.password.c_str(), 
		info.database.c_str(), info.port, nullptr, CLIENT_MULTI_STATEMENTS) == nullptr)
	{
		s_log.Log(LogLevel::LEVEL_ERROR, 
			L"connect failed. host:%hs port:%u db:%hs Error Code:%u %hs",
			info.host.c_str(), info.port, info.database.c_str(), mysql_errno(&_mysql), mysql_error(&_mysql));
		mysql_close(&_mysql);
		return false;
	}

	s_log.Log(LogLevel::LEVEL_SYSTEM, L"DB Connected. host:%hs port:%u db:%hs thread:%u",
		info.host.c_str(), info.port, info.database.c_str(), GetCurrentThreadId());
	_connected = true;
	return true;
}

void DBConnection::Disconnect()
{
	if (!_connected)
		return;

	mysql_close(&_mysql);
	_connected = false;
}

bool DBConnection::Query(const char* format, ...)
{
	va_list args;
	va_start(args, format);
	const int len = vsnprintf(_query, sizeof(_query), format, args);
	va_end(args);

	if (len < 0 || len >= static_cast<int>(sizeof(_query)))
	{
		s_log.Log(LogLevel::LEVEL_ERROR, L"query too long. format:%hs", format);
		return false;
	}

	if (mysql_real_query(&_mysql, _query, static_cast<unsigned long>(len)) != 0)
	{
		s_log.Log(LogLevel::LEVEL_ERROR, L"query failed. Error Code:%u %hs SQL:%hs", mysql_errno(&_mysql), mysql_error(&_mysql), _query);
		return false;
	}

	if (mysql_field_count(&_mysql) == 0 && mysql_more_results(&_mysql))
		return FlushResults();

	return true;
}

MYSQL_RES* DBConnection::StoreResult()
{
	return mysql_store_result(&_mysql);
}

void DBConnection::FreeResult(MYSQL_RES* result)
{
	if (result != nullptr)
		mysql_free_result(result);
}

bool DBConnection::FlushResults()
{
	for (;;)
	{
		const int status = mysql_next_result(&_mysql);	// 0: 다음 결과로 이동
		if (status == -1)	// -1: 끝
			return true;

		if (status > 0)	// >0: 에러
		{
			s_log.Log(LogLevel::LEVEL_ERROR, L"multi query failed. Error Code:%u %hs SQL:%hs",
				mysql_errno(&_mysql), mysql_error(&_mysql), _query);
			return false;
		}

		MYSQL_RES* result = mysql_store_result(&_mysql);
		if (result != nullptr)
			mysql_free_result(result);
	}
}

bool DBConnection::Begin() { return Query("START TRANSACTION"); }
bool DBConnection::Commit() { return mysql_commit(&_mysql) == 0; }
bool DBConnection::Rollback() { return mysql_rollback(&_mysql) == 0; }
bool DBConnection::Ping() 
{ 
	if (!_connected)
		return false;

	if (mysql_ping(&_mysql) == 0)
		return true;

	s_log.Log(LogLevel::LEVEL_SYSTEM, L"ping failed. Error Code:%u %hs thread:%u",
		mysql_errno(&_mysql), mysql_error(&_mysql), GetCurrentThreadId());
	return false;
}

uint64_t DBConnection::AffectedRows() { return mysql_affected_rows(&_mysql); }
unsigned int DBConnection::ErrorNo() { return mysql_errno(&_mysql); }
const char* DBConnection::Error() { return mysql_error(&_mysql); }