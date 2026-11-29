#pragma once

// Worker-thread persistence for the optional BuiltIn directory. No game objects cross this boundary.
#include "Database.h"
#include "ShopUiLogic.h"

namespace ShopUi
{
	inline bool ReleaseDirectory(ShopDb::Db& db, const CrossTradeSettings& cross,
		const std::string& server, const std::string& session, bool previous_sessions = false,
		const std::vector<TradePlayer>* keep_online = nullptr)
	{
		if (cross.directory_source != DirectorySource::BuiltIn) return false;
		std::string sql = "UPDATE " + QuoteTable(cross.directory_table)
			+ " SET online = 0, last_seen = UNIX_TIMESTAMP() WHERE server_key = ? AND online = 1";
		std::vector<std::string> params = { server };
		if (!previous_sessions)
		{
			sql += " AND session_id = ?";
			params.push_back(session);
		}
		// Do not toggle unchanged players offline/online on each heartbeat; update only departures.
		if (keep_online != nullptr && !keep_online->empty())
		{
			sql += " AND steam_id NOT IN (";
			for (std::size_t i = 0; i < keep_online->size(); ++i)
			{
				if (i != 0) sql += ',';
				sql += '?';
				params.push_back((*keep_online)[i].id);
			}
			sql += ')';
		}
		return db.ExecParams(sql, params);
	}

	// Atomically replace this server's presence. A session guard prevents an old server's logout or
	// unload from clearing a player already claimed by another map. Timestamps come from MariaDB.
	inline std::string PublishDirectory(ShopDb::Db& db, const CrossTradeSettings& cross,
		const std::string& server, const std::string& session, const std::vector<TradePlayer>& players,
		bool first_snapshot)
	{
		if (cross.directory_source != DirectorySource::BuiltIn) return "BuiltIn directory is not selected";
		if (!db.BeginTransaction()) return db.LastError();
		const auto fail = [&]()
		{
			const std::string error = db.LastError();
			db.RollbackTransaction();
			return error.empty() ? std::string("directory transaction failed") : error;
		};
		// A uniquely named server takes over its own previous session after restart/hot reload.
		if (!ReleaseDirectory(db, cross, server, session, first_snapshot, &players)) return fail();
		constexpr std::size_t batch_size = 100;
		for (std::size_t start = 0; start < players.size(); start += batch_size)
		{
			std::string sql = "INSERT INTO " + QuoteTable(cross.directory_table)
				+ " (steam_id, name, tribe_name, player_id, server_key, session_id, online, last_seen) VALUES ";
			std::vector<std::string> params;
			const std::size_t end = (std::min)(players.size(), start + batch_size);
			for (std::size_t i = start; i < end; ++i)
			{
				const TradePlayer& player = players[i];
				if (!IsPlayerId(player.id)) { db.RollbackTransaction(); return "invalid Steam id in directory snapshot"; }
				if (i != start) sql += ',';
				sql += "(?,?,?,?,?,?,1,UNIX_TIMESTAMP())";
				params.insert(params.end(), { player.id, player.name, player.tribe, player.player_id, server, session });
			}
			sql += " ON DUPLICATE KEY UPDATE name=VALUES(name), tribe_name=VALUES(tribe_name),"
				" player_id=VALUES(player_id), server_key=VALUES(server_key), session_id=VALUES(session_id),"
				" online=1, last_seen=VALUES(last_seen)";
			if (!db.ExecParams(sql, params)) return fail();
		}
		if (!db.CommitTransaction()) return fail();
		return {};
	}
}
