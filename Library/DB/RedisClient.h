#pragma once
#include <sw/redis++/redis++.h>	// Windows 헤더보다 먼저 선언되어야함

#ifdef _DEBUG
#pragma comment(lib, "hiredisd.lib")
#else
#pragma comment(lib, "hiredis.lib")
#endif

#pragma comment(lib, "redis++.lib")

struct RedisInfo
{
	std::string host;
	int port;
};

enum class RedisType
{
	Auth,	// 로그인
};

/*
* 스레드마다 Redis 서버 종류별로 RedisClient을 가짐
*/
template<RedisType Type>
class RedisClient
{
public:
	static void SetConnectInfo(const RedisInfo& info) { _info = info; }
	static sw::redis::Redis& GetInstance()
	{
		thread_local std::unique_ptr<sw::redis::Redis> t_redis;
		if (t_redis == nullptr)
		{
			sw::redis::ConnectionOptions connOpts;
			connOpts.host = _info.host;
			connOpts.port = _info.port;
			connOpts.connect_timeout = std::chrono::milliseconds(1000);
			connOpts.socket_timeout = std::chrono::milliseconds(1000);

			sw::redis::ConnectionPoolOptions poolOpts;
			poolOpts.size = 1;

			t_redis = std::make_unique<sw::redis::Redis>(connOpts, poolOpts);
		}
		return *t_redis;
	}

private:
	static RedisInfo _info;
};

template<RedisType Type>
RedisInfo RedisClient<Type>::_info;