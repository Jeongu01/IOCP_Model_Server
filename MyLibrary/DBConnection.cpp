#include "DBConnection.h"
#include <stdio.h>
#include <cstdarg>

#pragma comment(lib, "libmysql.lib")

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

bool DBConnection::Connect(const char* host, const char* user, const char* passwd, const char* db, unsigned int port)
{
	if (_connected)
		return true;

	if (mysql_init(&_mysql) == nullptr)
	{
		printf("[DB] mysql_init failed\n");
		return false;
	}

	mysql_options(&_mysql, MYSQL_SET_CHARSET_NAME, "utf8mb4");
	mysql_options(&_mysql, MYSQL_OPT_CONNECT_TIMEOUT, &CONNECT_TIMEOUT_SEC);
	mysql_options(&_mysql, MYSQL_OPT_READ_TIMEOUT, &READ_TIMEOUT_SEC);
	mysql_options(&_mysql, MYSQL_OPT_WRITE_TIMEOUT, &WRITE_TIMEOUT_SEC);

	if (mysql_real_connect(&_mysql, host, user, passwd, db, port, nullptr, CLIENT_MULTI_STATEMENTS) == nullptr)
	{
		printf("[DB] connect error %u: %s\n", mysql_errno(&_mysql), mysql_error(&_mysql));
		mysql_close(&_mysql);
		return false;
	}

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
		printf("[DB] query too long");
		return false;
	}

	if (mysql_real_query(&_mysql, _query, static_cast<unsigned long>(len)) != 0)
	{
		printf("[DB] query error %u: %s\n  SQL: %s\n", mysql_errno(&_mysql), mysql_error(&_mysql), _query);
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
			printf("[DB] multi query error %u: %s\n  SQL: %s\n", mysql_errno(&_mysql), mysql_error(&_mysql), _query);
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
bool DBConnection::Ping() { return mysql_ping(&_mysql) == 0; }

uint64_t DBConnection::AffectedRows() { return mysql_affected_rows(&_mysql); }
unsigned int DBConnection::ErrorNo() { return mysql_errno(&_mysql); }
const char* DBConnection::Error() { return mysql_error(&_mysql); }