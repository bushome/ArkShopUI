// Stand-alone tests for src/ShopUiLogic.h. No game, server API DLL or Windows needed.
//
// Build and run from the project folder (any C++20 compiler; point the first include path at the
// server API's Core\Public folder, which holds json.hpp):
//   cl /std:c++20 /EHsc /I <AseApi checkout>\version\Core\Public /I src tests\logic_tests.cpp && logic_tests.exe configs\config.json
//   clang++ -std=c++20 -I extern/AseApi/version/Core/Public -I src tests/logic_tests.cpp -o logic_tests && ./logic_tests configs/config.json
//
// The optional argument is a config.json to validate. Add --shipped after it to also check the file
// against the expectations for the shipped config at the bottom of this file:
//   logic_tests.exe configs\config.json --shipped
// configs\config.commented.json holds the same values, so it must pass the same check.

#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>

#include "ShopUiLogic.h"

using namespace ShopUi;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(condition) \
	do { \
		++g_checks; \
		if (!(condition)) { \
			++g_failures; \
			std::cerr << "FAILED line " << __LINE__ << ": " #condition "\n"; \
		} \
	} while (false)

static nlohmann::json Json(const char* text)
{
	return nlohmann::json::parse(text, nullptr, true, true);
}

static void TestSettings()
{
	const Settings defaults = ParseSettings(Json("{}"));
	CHECK(defaults.chunk_size == kDefaultChunkSize);
	CHECK(defaults.ui_config.at("GetChunkSize") == kDefaultChunkSize);
	CHECK(defaults.min_action_interval_ms == kDefaultMinActionIntervalMs);
	CHECK(defaults.enable_trade && defaults.require_has_mod && !defaults.log_actions && defaults.hide_empty_kits);
	CHECK(defaults.warnings.empty());

	const Settings set = ParseSettings(Json(R"({
		"UiKey": "F1", // comment
		"ShopName": "Shop",
		"OverrideLabels": [ { "BuyLabel": "Buy" } ],
		"GetChunkSize": 20000,
		"Plugin": { "MinActionIntervalMs": 0, "EnableTrade": false, "RequireHasMod": false, "LogActions": true, "HideEmptyKits": false }
	})"));
	CHECK(set.chunk_size == 20000);
	CHECK(set.min_action_interval_ms == 0);
	CHECK(!set.enable_trade && !set.require_has_mod && set.log_actions && !set.hide_empty_kits);
	CHECK(!set.ui_config.contains("Plugin"));
	CHECK(set.ui_config.at("UiKey") == "F1");
	CHECK(set.ui_config.at("OverrideLabels").size() == 1);
	CHECK(set.warnings.empty());

	const Settings bad = ParseSettings(Json(R"({
		"GetChunkSize": 5,
		"Plugin": { "MinActionIntervalMs": "fast", "EnableTrade": 1, "LogActions": null }
	})"));
	CHECK(bad.chunk_size == kMinChunkSize);
	CHECK(bad.ui_config.at("GetChunkSize") == kMinChunkSize);
	CHECK(bad.min_action_interval_ms == kDefaultMinActionIntervalMs);
	CHECK(bad.enable_trade && !bad.log_actions);
	CHECK(bad.warnings.size() == 4);

	CHECK(ParseSettings(Json(R"({ "GetChunkSize": 900000 })")).chunk_size == kMaxChunkSize);
	CHECK(ParseSettings(Json(R"({ "GetChunkSize": "x" })")).chunk_size == kDefaultChunkSize);
	CHECK(ParseSettings(Json(R"({ "Plugin": 3 })")).warnings.size() == 1);

	bool threw = false;
	try { ParseSettings(Json("[]")); }
	catch (const std::runtime_error&) { threw = true; }
	CHECK(threw);
}

static void TestCommands()
{
	CHECK(IsSafeWord("/buy"));
	CHECK(IsSafeWord("k\xC3\xA4se"));
	CHECK(!IsSafeWord(""));
	CHECK(!IsSafeWord("two words"));
	CHECK(!IsSafeWord("line\nbreak"));
	CHECK(!IsSafeWord("tab\there"));
	CHECK(!IsSafeWord(std::string(257, 'a')));

	const Commands commands = ParseCommands(Json(R"({ "Messages": {
		"ShopCmd": "/shop", "PointsCmd": "/points", "KitCmd": "/kit", "BuyKitCmd": "/buykit",
		"BuyCmd": "/buy", "SellCmd": "/sell", "TradeCmd": "/trade" } })"));
	CHECK(commands.warnings.empty());
	CHECK(commands.shop == "/shop" && commands.trade == "/trade");

	// Purchases: the id decides when it is in only one section; the tab value only otherwise.
	const Catalog catalog = ParseCatalog(Json(R"({
		"ShopItems": { "consumableantidote": {}, "zzbuy": {}, "both": {} },
		"Kits": { "zzkit": {}, "both": {} } })"));
	CHECK(catalog.items.size() == 3 && catalog.kits.size() == 2);
	CHECK(catalog.in_both.size() == 1 && catalog.in_both[0] == "both");
	CHECK(*PurchaseLine(commands, catalog, kPurchaseItem, "consumableantidote", 1) == "/buy consumableantidote 1");
	CHECK(*PurchaseLine(commands, catalog, kPurchaseKit, "zzkit", 3) == "/buykit zzkit 3");
	// The raw values the client sends, as seen in game.
	CHECK(*PurchaseLine(commands, catalog, 0, "zzbuy", 1) == "/buy zzbuy 1");
	CHECK(*PurchaseLine(commands, catalog, 1, "zzkit", 1) == "/buykit zzkit 1");
	// Tab value wrong (or reordered by a mod update): the id still wins.
	CHECK(*PurchaseLine(commands, catalog, kPurchaseKit, "zzbuy", 1) == "/buy zzbuy 1");
	CHECK(*PurchaseLine(commands, catalog, kPurchaseItem, "zzkit", 1) == "/buykit zzkit 1");
	CHECK(*PurchaseLine(commands, catalog, 7, "zzkit", 1) == "/buykit zzkit 1");
	// In both sections or in neither: the tab value decides.
	CHECK(*PurchaseLine(commands, catalog, kPurchaseItem, "both", 1) == "/buy both 1");
	CHECK(*PurchaseLine(commands, catalog, kPurchaseKit, "both", 1) == "/buykit both 1");
	CHECK(*PurchaseLine(commands, catalog, kPurchaseItem, "unknown", 1) == "/buy unknown 1");
	CHECK(*PurchaseLine(commands, catalog, kPurchaseKit, "unknown", 1) == "/buykit unknown 1");
	CHECK(!PurchaseLine(commands, catalog, 2, "both", 1));
	CHECK(!PurchaseLine(commands, catalog, 2, "unknown", 1));
	// Exact, case-sensitive ids, as in ArkShop.
	CHECK(*PurchaseLine(commands, catalog, kPurchaseItem, "ZZKIT", 1) == "/buy ZZKIT 1");
	// Unusable values from the client.
	CHECK(!PurchaseLine(commands, catalog, kPurchaseItem, "a b", 1));
	CHECK(!PurchaseLine(commands, catalog, kPurchaseItem, "", 1));
	CHECK(!PurchaseLine(commands, catalog, kPurchaseItem, "zzbuy", 0));
	CHECK(!PurchaseLine(commands, catalog, kPurchaseItem, "zzbuy", -5));
	// Missing or malformed sections give an empty catalog: the tab value decides everything.
	const Catalog empty = ParseCatalog(Json(R"({ "ShopItems": [], "Kits": 5 })"));
	CHECK(empty.items.empty() && empty.kits.empty() && empty.in_both.empty());
	CHECK(*PurchaseLine(commands, empty, kPurchaseKit, "zzkit", 1) == "/buykit zzkit 1");
	CHECK(ParseCatalog(Json("[]")).items.empty());
	CHECK(*RedeemLine(commands, "zzkit") == "/kit zzkit");
	CHECK(!RedeemLine(commands, "zz kit"));
	CHECK(*SellLine(commands, "zzsell", 2) == "/sell zzsell 2");
	CHECK(*BareLine(commands.shop) == "/shop");
	CHECK(!BareLine(""));

	Settings settings;
	CHECK(*TradeLine(commands, settings, "0002abcdef", 50) == "/trade 0002abcdef 50");
	settings.enable_trade = false;
	CHECK(!TradeLine(commands, settings, "0002abcdef", 50));

	// Missing entries and entries that are not one word switch the action off.
	const Commands partial = ParseCommands(Json(R"({ "Messages": { "ShopCmd": "/shop", "BuyCmd": "No message", "SellCmd": 5 } })"));
	CHECK(partial.shop == "/shop");
	CHECK(partial.buy.empty() && partial.sell.empty() && partial.kit.empty());
	CHECK(partial.warnings.size() == 6);
	CHECK(!PurchaseLine(partial, Catalog{}, kPurchaseItem, "item", 1));
	CHECK(!RedeemLine(partial, "kit"));
	CHECK(ParseCommands(Json("{}")).warnings.size() == 7);
	CHECK(ParseCommands(Json(R"({ "Messages": [] })")).warnings.size() == 7);
}

static void TestShopData()
{
	const nlohmann::json arkshop = Json(R"({
		"General": { "Secret": "not sent" },
		"ShopItems": { "b": { "Price": 2, "Type": "item" }, "a": { "Price": 352.7 } },
		"Kits": { "starter": { "DefaultAmount": 2, "Description": "Starter kit", "Items": [ { "Amount": 1 } ] }, "empty": { "DefaultAmount": 1, "Items": [], "Commands": [] } },
		"SellItems": { "s": { "Amount": 1 } },
		"Messages": { "ShopCmd": "/shop" }
	})");
	const Settings settings = ParseSettings(Json(R"({ "UiKey": "F3", "GetChunkSize": 20000, "Plugin": { "LogActions": true } })"));
	const std::string data = BuildShopData(arkshop, settings.ui_config);
	CHECK(data ==
		R"({"Config":{"GetChunkSize":20000,"UiKey":"F3"},)"
		R"("Kits":{"starter":{"DefaultAmount":2,"Description":"Starter kit","Items":[{"Amount":1}]}},)"
		R"("SellItems":{"s":{"Amount":1}},)"
		R"("ShopItems":{"a":{"Price":352.7},"b":{"Price":2,"Type":"item"}}})");
	CHECK(data.find("Secret") == std::string::npos);
	CHECK(data.find("Plugin") == std::string::npos);

	// A kit that gives nothing is left out; one with Items, Dinos or Commands stays.
	CHECK(data.find("empty") == std::string::npos);
	CHECK(KitGivesNothing(Json(R"({ "DefaultAmount": 1 })")));
	CHECK(!KitGivesNothing(Json(R"({ "Dinos": [ {} ] })")));
	CHECK(!KitGivesNothing(Json(R"({ "Commands": [ "x" ] })")));

	// Missing or malformed sections become empty objects; broken text does not throw.
	CHECK(BuildShopData(Json(R"({ "Kits": [] })"), nlohmann::json::object())
		== R"({"Config":{},"Kits":{},"SellItems":{},"ShopItems":{}})");
	nlohmann::json broken = nlohmann::json::object();
	broken["Kits"]["k"]["Description"] = std::string("bad \xFF byte");
	broken["Kits"]["k"]["Commands"] = nlohmann::json::array({ "cheat say hi" });
	CHECK(!BuildShopData(broken, nlohmann::json::object()).empty());
}

static void TestPlayerStrings()
{
	CHECK(GroupsText({ "Default", "Admins" }, 1, 1) == "Default,Admins,TribeSize:1,TribeOnline:1,");
	CHECK(GroupsText({}, 4, 2) == "TribeSize:4,TribeOnline:2,");
	CHECK(GroupsText({ "A", "", "B" }, 0, -1) == "A,B,TribeSize:1,TribeOnline:1,");

	CHECK(TradePlayersJson({}) == R"({"Players":[]})");
	CHECK(TradePlayersJson({ { "Bob \"B\"", "Tribe 1", "0002abc", "123" } })
		== R"({"Players":[{"Name":"Bob \"B\"","PlayerId":"123","SteamId":"0002abc","Tribe":"Tribe 1"}]})");

	// Stash: kits held at 0 (or below) are dropped, everything else is kept.
	CHECK(StashWithoutEmptyKits(R"({"a":{"Amount":2},"b":{"Amount":0},"c":{"Amount":-1},"d":{"Amount":1}})")
		== R"({"a":{"Amount":2},"d":{"Amount":1}})");
	CHECK(StashWithoutEmptyKits(R"({"a":{"Amount":0}})") == "{}");
	CHECK(StashWithoutEmptyKits("{}") == "{}");
	// Nothing to remove: the text comes back exactly as given.
	CHECK(StashWithoutEmptyKits(R"({ "a" : {"Amount":3} })") == R"({ "a" : {"Amount":3} })");
	// Entries without a numeric Amount are left alone.
	CHECK(StashWithoutEmptyKits(R"({"a":{},"b":{"Amount":"0"},"c":5,"d":{"Amount":0}})")
		== R"({"a":{},"b":{"Amount":"0"},"c":5})");
	// Not a JSON object: unchanged.
	CHECK(StashWithoutEmptyKits("") == "");
	CHECK(StashWithoutEmptyKits("not json") == "not json");
	CHECK(StashWithoutEmptyKits("[1,2]") == "[1,2]");
	// Non-ASCII kit names survive.
	CHECK(StashWithoutEmptyKits("{\"k\xC3\xA9\":{\"Amount\":1},\"z\":{\"Amount\":0}}") == "{\"k\xC3\xA9\":{\"Amount\":1}}");
}

static void TestLimiter()
{
	ActionLimiter limiter;
	CHECK(limiter.Allow(1, 1000, 150));
	CHECK(!limiter.Allow(1, 1100, 150));
	CHECK(limiter.Allow(2, 1100, 150));       // another player or another kind of action
	CHECK(limiter.Allow(1, 1150, 150));
	CHECK(!limiter.Allow(1, 1299, 150));      // counted from the last accepted action
	CHECK(limiter.Allow(1, 1300, 150));
	CHECK(limiter.Allow(1, 1300, 0));         // 0 = no limit
}

static void TestSpecs()
{
	const auto& specs = FunctionSpecs();
	CHECK(static_cast<int>(specs.size()) == kFnCount);
	for (int i = 0; i < static_cast<int>(specs.size()); ++i)
		CHECK(specs[i].id == i);                // the plugin indexes the list by id
	for (int i = kOpenUI; i <= kOnTradeTry; ++i)
		CHECK(specs[i].owner == Owner::Buff);
	for (int i = kGetShopData; i <= kGetShopData; ++i)
		CHECK(specs[i].owner == Owner::Singleton);
	CHECK(kFirstOutgoing == kGetShopData + 1);

	const FunctionSpec& purchase = specs[kOnPurchaseTry];
	CHECK(SignatureProblem(purchase, true, { { "Type", 0, 1, "ByteProperty" }, { "Name", 8, 16, "StrProperty" }, { "amount", 24, 4, "IntProperty" } }).empty());
	CHECK(!SignatureProblem(purchase, false, {}).empty());
	CHECK(!SignatureProblem(purchase, true, { { "Type", 0, 1, "ByteProperty" }, { "Name", 8, 16, "StrProperty" } }).empty());
	CHECK(!SignatureProblem(purchase, true, { { "Type", 0, 1, "ByteProperty" }, { "Name", 8, 16, "StrProperty" }, { "Amount", 28, 4, "IntProperty" } }).empty());
	CHECK(!SignatureProblem(purchase, true, { { "Type", 0, 4, "ByteProperty" }, { "Name", 8, 16, "StrProperty" }, { "amount", 24, 4, "IntProperty" } }).empty());
	CHECK(!SignatureProblem(purchase, true, { { "Kind", 0, 1, "ByteProperty" }, { "Name", 8, 16, "StrProperty" }, { "amount", 24, 4, "IntProperty" } }).empty());
	CHECK(!SignatureProblem(purchase, true, { { "Type", 0, 1, "BoolProperty" }, { "Name", 8, 16, "StrProperty" }, { "amount", 24, 4, "IntProperty" } }).empty());
	CHECK(!SignatureProblem(purchase, true, { { "Type", 0, 1, "ByteProperty" }, { "Name", 8, 16, "StrProperty", 2 }, { "amount", 24, 4, "IntProperty" } }).empty());
	CHECK(SignatureProblem(specs[kOpenUI], true, {}).empty());
	CHECK(!SignatureProblem(specs[kOpenUI], true, { { "Extra", 0, 4 } }).empty());
}

static TradePlayer P(const std::string& name, const std::string& id, const std::string& tribe = "", const std::string& pid = "1")
{
	return TradePlayer{ name, tribe, id, pid };
}

static void TestCrossTrade()
{
	const std::string a = "76561198000000001", b = "76561198000000002", c = "76561198000000003", d = "76561198000000004", e = "76561198000000005";

	// Settings: off by default, every value checked.
	const CrossTradeSettings defaults = ParseSettings(Json("{}")).cross;
	CHECK(!defaults.enabled && !defaults.include_offline);
	CHECK(defaults.offline_days == 14 && defaults.max_entries == 100 && defaults.max_list_chars == 16000);
	CHECK(defaults.refresh_seconds == 10 && defaults.post_to_discord && defaults.offline_marker == "* ");
	CHECK(defaults.db.host == "127.0.0.1" && defaults.db.port == 3306 && defaults.db.user == "arkshopui" && !defaults.db.ssl);
	CHECK(defaults.players_online_table == "servercomms.players_online");

	const Settings set = ParseSettings(Json(R"({ "Plugin": { "CrossServerTrade": {
		"Enabled": true, "IncludeOffline": true, "OfflineDays": 30, "MaxEntries": 50, "MaxTradeListChars": 9000,
		"RefreshSeconds": 5, "PostToArkShopDiscord": false, "TradeFailedMessage": "nope", "OfflineMarker": "",
		"Mysql": { "Host": "db", "Port": 3307, "User": "u", "Password": "p", "Ssl": true },
		"Tables": { "PlayersOnline": "sc.po", "Characters": "chars", "ShopPlayers": "shop.ArkShopPlayers" } } } })"));
	CHECK(set.warnings.empty());
	CHECK(set.cross.enabled && set.cross.include_offline && set.cross.offline_days == 30);
	CHECK(set.cross.max_entries == 50 && set.cross.max_list_chars == 9000 && set.cross.refresh_seconds == 5);
	CHECK(!set.cross.post_to_discord && set.cross.trade_failed_message == "nope" && set.cross.offline_marker.empty());
	CHECK(set.cross.db.host == "db" && set.cross.db.port == 3307 && set.cross.db.user == "u" && set.cross.db.password == "p" && set.cross.db.ssl);
	CHECK(set.cross.characters_table == "chars" && set.cross.shop_players_table == "shop.ArkShopPlayers");
	// The plugin's settings (database password included) never reach the mod.
	CHECK(set.ui_config.dump().find("Password") == std::string::npos);

	const Settings bad = ParseSettings(Json(R"({ "Plugin": { "CrossServerTrade": {
		"Enabled": "yes", "OfflineDays": 0, "MaxEntries": 9999, "MaxTradeListChars": 100, "RefreshSeconds": 1,
		"Mysql": { "Port": 0, "Host": 5 },
		"Tables": { "PlayersOnline": "x; DROP TABLE y", "Characters": "a.b.c", "ShopPlayers": "`s`" } } } })"));
	CHECK(!bad.cross.enabled);
	CHECK(bad.cross.offline_days == 1 && bad.cross.max_entries == kMaxMaxTradeEntries);
	CHECK(bad.cross.max_list_chars == kMinMaxTradeListChars && bad.cross.refresh_seconds == kMinRefreshSeconds);
	CHECK(bad.cross.db.port == 1 && bad.cross.db.host == "127.0.0.1");
	CHECK(bad.cross.players_online_table == "servercomms.players_online");
	CHECK(bad.cross.characters_table == "playerlogin.characters");
	CHECK(bad.cross.shop_players_table == "shopase.arkshopplayers");
	CHECK(bad.warnings.size() == 10);
	CHECK(ParseSettings(Json(R"({ "Plugin": { "CrossServerTrade": { "OfflineMarker": "(off) " } } })")).cross.offline_marker == "(off) ");
	const Settings bad_marker = ParseSettings(Json(R"({ "Plugin": { "CrossServerTrade": { "OfflineMarker": "a\nb" } } })"));
	CHECK(bad_marker.cross.offline_marker == "* " && bad_marker.warnings.size() == 1);
	const Settings long_marker = ParseSettings(Json(R"({ "Plugin": { "CrossServerTrade": { "OfflineMarker": "0123456789012345678901234567890123" } } })"));
	CHECK(long_marker.cross.offline_marker == "* " && long_marker.warnings.size() == 1);
	CHECK(ParseSettings(Json(R"({ "Plugin": { "CrossServerTrade": { "OfflineMarker": 5 } } })")).cross.offline_marker == "* ");
	CHECK(ParseSettings(Json(R"({ "Plugin": { "CrossServerTrade": 1 } })")).warnings.size() == 1);
	CHECK(ParseSettings(Json(R"({ "Plugin": { "CrossServerTrade": { "Mysql": [], "Tables": 2 } } })")).warnings.size() == 2);

	// Ids and table names.
	CHECK(IsPlayerId(a) && IsPlayerId("76561197960265728"));
	CHECK(!IsPlayerId("7656119800000000") && !IsPlayerId("765611980000000000") && !IsPlayerId("76561198x00000000"));
	CHECK(!IsPlayerId("12345678901234567") && !IsPlayerId(std::string(32, 'a')));   // not a SteamID64; an ASA EOS id
	CHECK(IsTableName("t") && IsTableName("db.t_1") && IsTableName("db$.T"));
	CHECK(!IsTableName("") && !IsTableName(".t") && !IsTableName("t.") && !IsTableName("a.b.c") && !IsTableName("a b"));
	CHECK(!IsTableName("a`b") && !IsTableName("a'b") && !IsTableName(std::string(65, 'a')));
	CHECK(QuoteTable("db.t") == "`db`.`t`" && QuoteTable("t") == "`t`");

	// Queries.
	CrossTradeSettings cross;
	CHECK(OnlinePlayersSql(cross) == "SELECT player_key, name, tribe_name, player_id FROM `servercomms`.`players_online`");
	CHECK(OfflinePlayersSql(cross, 120) == "SELECT steam_id, name, tribe_name, player_id FROM `playerlogin`.`characters`"
		" WHERE name <> '' AND in_transit = 0 AND last_seen >= UNIX_TIMESTAMP() - 1209600 ORDER BY last_seen DESC LIMIT 120");
	CHECK(OfflinePlayersSql(cross, 0).find("LIMIT 1") != std::string::npos);
	CHECK(ShopRowsSql(cross, { a, "bad'id", b }) == "SELECT SteamId FROM `shopase`.`arkshopplayers` WHERE SteamId IN (" + a + "," + b + ")");
	CHECK(ShopRowsSql(cross, { "x" }).empty() && ShopRowsSql(cross, {}).empty());

	// The cached list: online by name, then offline in order; shop row required; each id once.
	const std::vector<TradePlayer> online = { P("zed", b), P("Amy", a), P("nobody", c), P("eos", std::string(32, 'a')) };
	const std::vector<TradePlayer> offline = { P("Old", d), P("Amy again", a), P("Older", e) };
	const std::vector<TradePlayer> list = BuildCrossList(online, offline, { a, b, d, e });
	CHECK(list.size() == 4);
	CHECK(list[0].name == "Amy" && list[0].id == a);
	CHECK(list[1].name == "zed" && list[2].name == "Old" && list[3].name == "Older");
	CHECK(!list[0].offline && !list[1].offline && list[2].offline && list[3].offline);

	// Merged per request: this map first, self removed, no repeats, count limit.
	const std::vector<TradePlayer> here = { P("Here", c), P("Me", a) };
	std::vector<TradePlayer> merged = MergeTradeList(here, list, a, 100, 16000);
	CHECK(merged.size() == 4);
	CHECK(merged[0].name == "Here" && merged[1].name == "zed" && merged[2].name == "Old" && merged[3].name == "Older");
	CHECK(MergeTradeList(here, list, a, 2, 16000).size() == 2);
	CHECK(MergeTradeList({}, {}, a, 100, 16000).empty());
	// Offline names get the marker; the id (what the trade uses) does not change.
	merged = MergeTradeList(here, list, a, 100, 16000, "* ");
	CHECK(merged[0].name == "Here" && merged[1].name == "zed" && merged[2].name == "* Old" && merged[3].name == "* Older");
	CHECK(merged[2].id == d);
	CHECK(TradePlayersJson(merged).find("\"Name\":\"* Old\"") != std::string::npos);
	CHECK(MergeTradeList(here, list, a, 100, 16000, "")[2].name == "Old");

	// Size limit: the JSON never passes it, and the size estimate matches the real text exactly.
	std::vector<TradePlayer> many;
	for (int i = 0; i < 300; ++i)
	{
		char id[33];
		std::snprintf(id, sizeof(id), "%032x", i + 1);
		many.push_back(P("Player " + std::to_string(i), id, "Tribe of player " + std::to_string(i), std::to_string(100000 + i)));
	}
	merged = MergeTradeList({}, many, a, 500, 16000);
	const std::string text = TradePlayersJson(merged);
	CHECK(text.size() <= 16000);
	CHECK(merged.size() > 50 && merged.size() < 300);
	std::size_t estimate = TradePlayersJson({}).size();
	for (std::size_t i = 0; i < merged.size(); ++i)
		estimate += EntryJsonSize(merged[i]) + (i == 0 ? 0 : 1);
	CHECK(estimate == text.size());
	const std::vector<TradePlayer> one_more = MergeTradeList({}, many, a, 500, static_cast<int>(text.size()) + 1);
	CHECK(one_more.size() == merged.size());
	// Non-ASCII anywhere: counted double.
	many[0].name = "Bj\xC3\xB6rn";
	const std::vector<TradePlayer> wide = MergeTradeList({}, many, a, 500, 16000);
	CHECK(TradePlayersJson(wide).size() * 2 <= 16000);
	CHECK(wide.size() < merged.size());

	// ArkShop's texts and placeholders.
	const TradeTexts texts = ParseTradeTexts(Json(R"({ "Messages": { "Sender": "Shop", "SentPoints": "Sent {0} to {1}", "NoPoints": 5 } })"));
	CHECK(texts.sender == "Shop" && texts.sent_points == "Sent {0} to {1}");
	CHECK(texts.no_points == TradeTexts().no_points);
	CHECK(ParseTradeTexts(Json("[]")).sender == "ArkShop");
	{
		const TradeTexts refund = ParseTradeTexts(Json(R"({ "Messages": { "TradeRefunded": "Back {0} from {1}", "TradeRefundFailed": 3 } })"));
		CHECK(refund.trade_refunded == "Back {0} from {1}");
		CHECK(refund.trade_refund_failed.find("couldn't be returned") != std::string::npos);
		CHECK(FormatText(refund.trade_refunded, { "5", "Bob" }) == "Back 5 from Bob");
	}
	CHECK(FormatText("Sent {0} to {1}", { "50", "Bob" }) == "Sent 50 to Bob");
	CHECK(FormatText("{1}{0}{2} {x} {} {", { "a", "b" }) == "ba{2} {x} {} {");
	CHECK(FormatText("<RichColor Color=\"0, 1, 0, 1\">{0}</>", { "{1}" }) == "<RichColor Color=\"0, 1, 0, 1\">{1}</>");

	// Discord and the log line.
	const ArkShopDiscord discord = ParseArkShopDiscord(Json(R"({ "General": { "Discord": { "Enabled": true, "SenderName": "Shop", "URL": "https://x" } } })"));
	CHECK(discord.enabled && discord.sender_name == "Shop" && discord.url == "https://x");
	CHECK(!ParseArkShopDiscord(Json(R"({ "General": { "Discord": { "Enabled": "yes" } } })")).enabled);
	CHECK(!ParseArkShopDiscord(Json("{}")).enabled);
	CHECK(TradeLogLine("Island", "Steam", a, "Bob", b, 50) == "[Island] Steam(" + a + ") Traded points with: Bob(" + b + ") Amount: 50");
	CHECK(DiscordBody("line \"q\"", "Shop") == R"({"avatar_url":null,"content":"```stylus\nline \"q\"```","username":"Shop"})");

	// Checks before ArkShop is asked.
	CHECK(CheckCrossTrade(a, b, 5, true) == CrossTradeCheck::Ok);
	CHECK(CheckCrossTrade(a, b, 0, true) == CrossTradeCheck::BadAmount);
	CHECK(CheckCrossTrade(a, a, 5, true) == CrossTradeCheck::Self);
	CHECK(CheckCrossTrade(a, b, 5, false) == CrossTradeCheck::UnknownReceiver);
	CHECK(CheckCrossTrade(a, "not an id", 5, true) == CrossTradeCheck::UnknownReceiver);
	CHECK(CheckCrossTrade(a, std::string(32, 'b'), 5, true) == CrossTradeCheck::UnknownReceiver);   // an ASA EOS id
}

static void CheckFile(const std::string& path, bool shipped)
{
	std::ifstream file(path);
	if (!file.is_open())
	{
		++g_failures;
		std::cerr << "cannot open " << path << "\n";
		return;
	}
	Settings settings;
	try
	{
		settings = ParseSettings(nlohmann::json::parse(file, nullptr, true, true));
	}
	catch (const std::exception& exception)
	{
		++g_failures;
		std::cerr << path << ": " << exception.what() << "\n";
		return;
	}
	for (const std::string& warning : settings.warnings)
		std::cerr << path << ": warning: " << warning << "\n";
	CHECK(settings.warnings.empty());

	if (shipped)
	{
		CHECK(settings.ui_config.dump() == R"({"GetChunkSize":30000,"HideBuffIcon":false,"HideMultiUse":false,"UiKey":"F3"})");
		CHECK(settings.chunk_size == 30000);
		CHECK(settings.min_action_interval_ms == 150);
		CHECK(settings.enable_trade);
		CHECK(settings.require_has_mod);
		CHECK(!settings.log_actions);
		CHECK(settings.hide_empty_kits);
		const CrossTradeSettings& cross = settings.cross;
		CHECK(!cross.enabled && !cross.include_offline);
		CHECK(cross.offline_days == 14 && cross.max_entries == 100 && cross.max_list_chars == 16000);
		CHECK(cross.refresh_seconds == 10 && cross.post_to_discord && cross.offline_marker == "* ");
		CHECK(cross.db.host == "127.0.0.1" && cross.db.port == 3306 && cross.db.user == "arkshopui" && !cross.db.ssl);
		CHECK(cross.players_online_table == "servercomms.players_online" && cross.characters_table == "playerlogin.characters"
			&& cross.shop_players_table == "shopase.arkshopplayers");
		CHECK(cross.trade_failed_message == CrossTradeSettings().trade_failed_message);
		CHECK(cross.directory_source == DirectorySource::ExternalPlugins);
		CHECK(cross.directory_table == "shopase.arkshopui_players" && cross.server_key.empty());
		CHECK(cross.heartbeat_seconds == 30 && cross.online_timeout_seconds == 120);
	}
}

static void TestDirectorySources()
{
	// Missing source is backward compatible, including old live configs with no BuiltIn section.
	CHECK(ParseSettings(Json(R"({"Plugin":{"CrossServerTrade":{"Enabled":true}}})")).cross.directory_source
		== DirectorySource::ExternalPlugins);
	const Settings builtin = ParseSettings(Json(R"({"Plugin":{"CrossServerTrade":{
		"Enabled":true,"PlayerDirectorySource":"BuiltIn","IncludeOffline":true,
		"BuiltIn":{"ServerKey":"Island","HeartbeatSeconds":10,"OnlineTimeoutSeconds":45},
		"Tables":{"Directory":"directory.players"}}}})"));
	CHECK(builtin.warnings.empty());
	CHECK(builtin.cross.directory_source == DirectorySource::BuiltIn);
	CHECK(builtin.cross.server_key == "Island" && builtin.cross.heartbeat_seconds == 10 && builtin.cross.online_timeout_seconds == 45);
	CHECK(builtin.ui_config.dump().find("ServerKey") == std::string::npos);
	CHECK(OnlinePlayersSql(builtin.cross) == "SELECT steam_id, name, tribe_name, player_id FROM `directory`.`players`"
		" WHERE online = 1 AND last_seen >= UNIX_TIMESTAMP() - 45");
	CHECK(OfflinePlayersSql(builtin.cross, 12) == "SELECT steam_id, name, tribe_name, player_id FROM `directory`.`players`"
		" WHERE name <> '' AND (online = 0 OR last_seen < UNIX_TIMESTAMP() - 45) AND last_seen >= UNIX_TIMESTAMP() - 1209600"
		" ORDER BY last_seen DESC LIMIT 12");
	CHECK(OfflinePlayersSql(builtin.cross, 0).find("LIMIT 1") != std::string::npos);
	CHECK(OnlinePlayersSql(builtin.cross).find("servercomms") == std::string::npos);
	CHECK(OfflinePlayersSql(builtin.cross, 12).find("playerlogin") == std::string::npos);
	const auto clamped = ParseSettings(Json(R"({"Plugin":{"CrossServerTrade":{
		"BuiltIn":{"HeartbeatSeconds":100,"OnlineTimeoutSeconds":20}}}})"));
	CHECK(clamped.cross.online_timeout_seconds == 300 && clamped.warnings.size() == 1);
	const auto slow_heartbeat = ParseSettings(Json(R"({"Plugin":{"CrossServerTrade":{"BuiltIn":{"HeartbeatSeconds":300}}}})"));
	CHECK(slow_heartbeat.cross.online_timeout_seconds == 900 && slow_heartbeat.warnings.empty());
	CHECK(IsDirectoryServerKey("Island") && !IsDirectoryServerKey("") && !IsDirectoryServerKey(std::string(129, 'x')));
	CHECK(!IsDirectoryServerKey(std::string("bad") + char(1)));
	bool threw = false;
	try { ParseSettings(Json(R"({"Plugin":{"CrossServerTrade":{"PlayerDirectorySource":"Auto"}}})")); }
	catch (const std::runtime_error&) { threw = true; }
	CHECK(threw);
	threw = false;
	try { ParseSettings(Json(R"({"Plugin":{"CrossServerTrade":{"BuiltIn":{"ServerKey":"bad\nkey"}}}})")); }
	catch (const std::runtime_error&) { threw = true; }
	CHECK(threw);
	const auto bad_table = ParseSettings(Json(R"({"Plugin":{"CrossServerTrade":{"Tables":{"Directory":"x; DROP TABLE t"}}}})"));
	CHECK(bad_table.cross.directory_table == "shopase.arkshopui_players" && bad_table.warnings.size() == 1);
	std::vector<TradePlayer> before = { P("Bob", std::string(32, 'b')), P("Alice", std::string(32, 'a')) };
	std::vector<TradePlayer> after = { before[1], before[0] };
	SortDirectoryPlayers(before);
	SortDirectoryPlayers(after);
	CHECK(SameDirectoryPlayers(before, after));
	after[0].name = "Renamed";
	CHECK(!SameDirectoryPlayers(before, after));
	after = before; after[0].tribe = "New tribe";
	CHECK(!SameDirectoryPlayers(before, after));
	after = before; after[0].player_id = "456";
	CHECK(!SameDirectoryPlayers(before, after));
	after = before; after.pop_back();
	CHECK(!SameDirectoryPlayers(before, after));
	CHECK(SameDirectoryPlayers({}, {}));
}

int main(int argc, char** argv)
{
	TestSettings();
	TestCommands();
	TestShopData();
	TestPlayerStrings();
	TestLimiter();
	TestSpecs();
	TestCrossTrade();
	TestDirectorySources();
	if (argc > 1)
		CheckFile(argv[1], argc > 2 && std::string(argv[2]) == "--shipped");

	std::cout << g_checks << " checks, " << g_failures << " failed\n";
	return g_failures == 0 ? 0 : 1;
}
