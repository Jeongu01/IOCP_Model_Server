#pragma once
#include "IDBJob.h"
#include "DBConnection.h"

#define ID_MAX_SIZE			20
#define NICK_NAME_MAX_SIZE	20
#define SESSION_KEY_SIZE	64

/*
* 계정 인증 ( accountNo + 세션키 일치 시 ID / 닉네임 조회 )
*/
class DBSelectAccount : public IDBJob
{
public:
	DBSelectAccount(__int64 accountNo, const char* sessionKey) : _accountNo(accountNo) 
	{
		memcpy(_sessionKey, sessionKey, SESSION_KEY_SIZE);
	}

	bool Exec(DBConnection& db) override
	{
		if (!db.Query(
			"SELECT a.userid, a.usernick "
			"FROM account a JOIN sessionkey s ON a.accountno = s.accountno "
			"WHERE a.accountno = %lld", _accountNo))
			return false;
		
		MYSQL_RES* result = db.StoreResult();
		if (result == nullptr)
			return false;

		bool found = false;
		MYSQL_ROW row = mysql_fetch_row(result);
		if (row != nullptr)
		{
			found = true;
			ToWide(row[0], _id, ID_MAX_SIZE);
			ToWide(row[1], _nickname, NICK_NAME_MAX_SIZE);
		}

		db.FreeResult(result);
		return found;
	}
	
	const char* GetSessionKey() const { return _sessionKey; }
	const WCHAR* GetId() const { return _id; }
	const WCHAR* GetNickname() const { return _nickname; }

private:
	static void ToWide(const char* src, WCHAR* dst, int dstCount)
	{
		if (MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, dstCount) == 0)
			dst[0] = '\0';
	}

	__int64 _accountNo;

	char _sessionKey[SESSION_KEY_SIZE] = {};
	WCHAR _id[ID_MAX_SIZE] = {};
	WCHAR _nickname[NICK_NAME_MAX_SIZE] = {};
};