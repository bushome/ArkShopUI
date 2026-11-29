// Integration test against an ISOLATED provisioned MariaDB instance only. Never use a cluster DB.
// Usage: directory_db_tests <host> <port> <test-user> <test-password>
// Requires the shipped BuiltIn schema and SELECT/INSERT/UPDATE directory grants, SELECT shop grants.
#include <iostream>
#include <cstdio>
#include <stdexcept>
#include "PlayerDirectory.h"

static int checks = 0;
static void Check(bool ok, const std::string& message)
{
	++checks;
	if (!ok) throw std::runtime_error(message);
}

static std::vector<ShopDb::DbRow> Query(ShopDb::Db& db, const std::string& sql)
{
	auto rows = db.Query(sql);
	Check(rows.has_value(), "query: " + db.LastError());
	return *rows;
}

int main(int argc, char** argv)
{
	if (argc != 5) { std::cerr << "isolated test database host/port/user/password required\n"; return 2; }
	try
	{
		ShopDb::DbConfig config;
		config.host = argv[1]; config.port = static_cast<unsigned int>(std::stoul(argv[2]));
		config.user = argv[3]; config.password = argv[4];
		ShopDb::Db db(config);
		Check(db.Connect(), "connect: " + db.LastError());
		ShopUi::CrossTradeSettings cross;
		cross.directory_source = ShopUi::DirectorySource::BuiltIn;
		const std::string a = "76561198000000001", b = "76561198000000002";
		ShopUi::TradePlayer alice{ "Alice's \\ name \xC3\xB6", "Tribe ' \\ \xE7\x8C\xAB", a, "4294967295" };
		ShopUi::TradePlayer bob{ "Bob", "Other tribe", b, "123" };
		const std::string table = ShopUi::QuoteTable(cross.directory_table);
		for (const std::string mode : { "", "NO_BACKSLASH_ESCAPES", "ANSI_QUOTES,STRICT_TRANS_TABLES" })
		{
			Check(db.ExecParams("SET SESSION sql_mode = ?", { mode }), "set sql mode");
			Check(ShopUi::PublishDirectory(db, cross, "MapA", "sessionA", { alice, bob }, true).empty(), "publish: " + db.LastError());
			auto rows = Query(db, "SELECT name, tribe_name, player_id FROM " + table + " WHERE steam_id='" + a + "'");
			Check(rows.size() == 1 && rows[0][0] == alice.name && rows[0][1] == alice.tribe && rows[0][2] == alice.player_id,
				"prepared values must round-trip under " + mode);
		}
		Check(Query(db, ShopUi::OnlinePlayersSql(cross)).size() == 2, "two online players");
		alice.name = "Renamed"; alice.tribe = "Renamed tribe";
		Check(ShopUi::PublishDirectory(db, cross, "MapB", "sessionB", { alice }, true).empty(), "map transfer");
		Check(ShopUi::ReleaseDirectory(db, cross, "MapA", "sessionA"), "old map logout");
		auto rows = Query(db, ShopUi::OnlinePlayersSql(cross));
		Check(rows.size() == 1 && rows[0][0] == a && rows[0][1] == "Renamed", "old map must not clear destination's player");
		Check(Query(db, ShopUi::OfflinePlayersSql(cross, 100)).size() == 1, "logout becomes offline");
		Check(ShopUi::PublishDirectory(db, cross, "MapB", "replacementSession", {}, true).empty(), "restart empty snapshot");
		Check(Query(db, ShopUi::OnlinePlayersSql(cross)).empty(), "restart clears previous session");
		Check(ShopUi::PublishDirectory(db, cross, "MapA", "newA", { alice, bob }, true).empty(), "renew players");
		Check(db.Exec("UPDATE " + table + " SET last_seen=UNIX_TIMESTAMP()-121 WHERE steam_id='" + a + "'") >= 0, "age heartbeat");
		rows = Query(db, ShopUi::OnlinePlayersSql(cross));
		Check(rows.size() == 1 && rows[0][0] == b, "crashed-server presence expires");
		rows = Query(db, ShopUi::OfflinePlayersSql(cross, 100));
		Check(rows.size() == 1 && rows[0][0] == a, "expired presence enters offline list");
		Check(ShopUi::PublishDirectory(db, cross, "MapA", "newA", { alice, bob }, false).empty(), "heartbeat recovery");
		Check(Query(db, ShopUi::OnlinePlayersSql(cross)).size() == 2, "heartbeat restores online presence");
		ShopUi::CrossTradeSettings external;
		Check(!ShopUi::PublishDirectory(db, external, "MapA", "newA", {}, true).empty(), "external source refuses tracking writes");
		Check(!ShopUi::ReleaseDirectory(db, external, "MapA", "newA"), "external source refuses tracking logout");
		Check(Query(db, ShopUi::OnlinePlayersSql(cross)).size() == 2, "external source did not alter presence");
		// A broken connection must not replay COMMIT on a fresh connection or partially retain writes.
		const std::string connection = Query(db, "SELECT CONNECTION_ID()")[0][0].value();
		Check(db.BeginTransaction(), "begin interrupted transaction");
		Check(db.ExecParams("UPDATE " + table + " SET name=? WHERE steam_id=?", { "Uncommitted", a }), "uncommitted update");
		(void)db.Exec("KILL " + connection);
		Check(!db.CommitTransaction(), "disconnected transaction must fail");
		Check(Query(db, "SELECT name FROM " + table + " WHERE steam_id='" + a + "'")[0][0] == "Renamed",
			"connection loss rolled back the transaction");

		// Multiple batches are one transaction. Force a second-batch failure after the first INSERT.
		std::vector<ShopUi::TradePlayer> many;
		for (int i = 0; i < 225; ++i)
		{
			const std::string id = std::to_string(76561198000001000ULL + i);
			many.push_back({ "Player " + std::to_string(i), "Tribe", id, std::to_string(i) });
		}
		many[150].id = "invalid";
		Check(!ShopUi::PublishDirectory(db, cross, "MapA", "newA", many, false).empty(), "invalid second batch rejected");
		Check(Query(db, "SELECT steam_id FROM " + table).size() == 2, "failed second batch leaves no partial inserts");
		Check(Query(db, ShopUi::OnlinePlayersSql(cross)).size() == 2, "failed snapshot rolls back offline update");
		// Force an actual database-side error, rather than prevalidation, after the first batch.
		many[150].id = "76561198000001150";
		many[150].player_id = std::string(100, '9');
		Check(!ShopUi::PublishDirectory(db, cross, "MapA", "newA", many, false).empty(), "strict database error rejected");
		Check(Query(db, "SELECT steam_id FROM " + table).size() == 2, "database-side failure rolls back earlier batch");
		many[150].player_id = "150";
		Check(ShopUi::PublishDirectory(db, cross, "MapC", "newC", many, true).empty(), "225-player batched snapshot");
		Check(Query(db, ShopUi::OnlinePlayersSql(cross)).size() == 227, "all batches visible");
		Check(ShopUi::ReleaseDirectory(db, cross, "MapC", "newC"), "clean unload");
		Check(Query(db, ShopUi::OnlinePlayersSql(cross)).size() == 2, "unload only affects its own session");

		Check(db.Exec("DELETE FROM " + table + " WHERE 1=0") < 0, "runtime user has no DELETE grant");
		Check(db.Exec("UPDATE shopase.arkshopplayers SET SteamId=SteamId WHERE 1=0") < 0, "runtime user cannot write points table");
		Check(!Query(db, "SELECT SteamId FROM shopase.arkshopplayers").empty(), "runtime user can read shop table");
		std::cout << checks << " database checks passed\n";
		return 0;
	}
	catch (const std::exception& error) { std::cerr << "FAILED after " << checks << " checks: " << error.what() << '\n'; return 1; }
}
