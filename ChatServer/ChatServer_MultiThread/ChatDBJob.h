#pragma once
#include "IDBJob.h"
#include "DBConnection.h"

//--------------------------------------------------------------------------------------------
//  플레이어 레벨업
//--------------------------------------------------------------------------------------------
class DBLevelUp : public IDBJob
{
public:
	DBLevelUp(__int64 accountNo, int level) : _accountNo(accountNo), _level(level) {}

	bool Exec(DBConnection& db) override
	{
		if (!db.Query("UPDATE account SET level = %d WHERE account_no = %lld", _level, _accountNo))
			return false;

		return db.AffectedRows() == 1;
	}

private:
	__int64	_accountNo;
	int	_level;
};
