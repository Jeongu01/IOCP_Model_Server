#pragma once
#include "DBConnection.h"
#include <memory>
#include <string>

struct DBInfo
{
	std::string host;
	std::string user;
	std::string password;
	std::string database;
	unsigned int port;
};

enum class DBType
{
	Account,	// 회원 DB
};

/*
* 스레드 단위 MySQL 초기화 + 정리
*/
class MySQLThreadContext
{
public:
	static void EnsureInitialized() { thread_local MySQLThreadContext context; }

private:
	MySQLThreadContext() { mysql_thread_init(); }
	~MySQLThreadContext() { mysql_thread_end(); }

	MySQLThreadContext(const MySQLThreadContext&) = delete;
	MySQLThreadContext& operator=(const MySQLThreadContext&) = delete;
};

/*
* 스레드마다 DB 종류별로 DBConnection을 하나씩 가짐
* 처음 GetInstance에서 생성
* 매번 ping으로 확인 후 끊겼으면 재연결
*/
template<DBType Type>
class DBClient
{
public:
	static void SetConnectInfo(const DBInfo& info) { _info = info; }

	static DBConnection* GetInstance()
	{
		MySQLThreadContext::EnsureInitialized();
		thread_local std::unique_ptr<DBConnection> t_conn;

		// 연결 확인. 끊겼으면 리셋 후 재연결
		if (t_conn != nullptr && t_conn->Ping() == false)
			t_conn.reset();

		// 연결 없으면 연결
		if (t_conn == nullptr)
		{
			std::unique_ptr<DBConnection> conn(new DBConnection());
			if (false == conn->Connect(_info.host.c_str(), _info.user.c_str(), _info.password.c_str(), _info.database.c_str(), _info.port))
				return nullptr;

			t_conn = std::move(conn);
		}

		return t_conn.get();
	}

private:
	static DBInfo _info;
};

template<DBType Type>
DBInfo DBClient<Type>::_info;