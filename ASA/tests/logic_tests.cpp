// Stand-alone tests for src/ShopUiLogic.h. No game, server API DLL or Windows needed.
//
// Build and run from the project folder (any C++20 compiler; point the first include path at the
// server API's Core\Public folder, which holds json.hpp):
//   cl /std:c++20 /EHsc /I C:\Dev\AsaApi\AsaApi\Core\Public /I src tests\logic_tests.cpp && logic_tests.exe configs\config.json
//   clang++ -std=c++20 -I extern/AsaApi/AsaApi/Core/Public -I src tests/logic_tests.cpp -o logic_tests && ./logic_tests configs/config.json
//
// The optional argument is a config.json to validate. Add --shipped after it to also check the file
// against the expectations for the shipped config at the bottom of this file:
//   logic_tests.exe configs\config.json --shipped
// configs\config.commented.json holds the same values, so it must pass the same check.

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
		"Kits": { "starter": { "DefaultAmount": 2, "Description": "Starter kit" } },
		"SellItems": { "s": { "Amount": 1 } },
		"Messages": { "ShopCmd": "/shop" }
	})");
	const Settings settings = ParseSettings(Json(R"({ "UiKey": "F3", "GetChunkSize": 20000, "Plugin": { "LogActions": true } })"));
	const std::string data = BuildShopData(arkshop, settings.ui_config);
	CHECK(data ==
		R"({"Config":{"GetChunkSize":20000,"UiKey":"F3"},)"
		R"("Kits":{"starter":{"DefaultAmount":2,"Description":"Starter kit"}},)"
		R"("SellItems":{"s":{"Amount":1}},)"
		R"("ShopItems":{"a":{"Price":352.7},"b":{"Price":2,"Type":"item"}}})");
	CHECK(data.find("Secret") == std::string::npos);
	CHECK(data.find("Plugin") == std::string::npos);

	// Missing or malformed sections become empty objects; broken text does not throw.
	CHECK(BuildShopData(Json(R"({ "Kits": [] })"), nlohmann::json::object())
		== R"({"Config":{},"Kits":{},"SellItems":{},"ShopItems":{}})");
	nlohmann::json broken = nlohmann::json::object();
	broken["Kits"]["k"]["Description"] = std::string("bad \xFF byte");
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
	for (int i = kGetShopData; i <= kGetChunkSize; ++i)
		CHECK(specs[i].owner == Owner::Singleton);
	CHECK(kFirstOutgoing == kGetChunkSize + 1);

	const FunctionSpec& purchase = specs[kOnPurchaseTry];
	CHECK(SignatureProblem(purchase, true, { { "Type", 0, 1 }, { "Name", 8, 16 }, { "Amount", 24, 4 } }).empty());
	CHECK(!SignatureProblem(purchase, false, {}).empty());
	CHECK(!SignatureProblem(purchase, true, { { "Type", 0, 1 }, { "Name", 8, 16 } }).empty());
	CHECK(!SignatureProblem(purchase, true, { { "Type", 0, 1 }, { "Name", 8, 16 }, { "Amount", 28, 4 } }).empty());
	CHECK(!SignatureProblem(purchase, true, { { "Type", 0, 4 }, { "Name", 8, 16 }, { "Amount", 24, 4 } }).empty());
	CHECK(!SignatureProblem(purchase, true, { { "Kind", 0, 1 }, { "Name", 8, 16 }, { "Amount", 24, 4 } }).empty());
	CHECK(SignatureProblem(specs[kOpenUI], true, {}).empty());
	CHECK(!SignatureProblem(specs[kOpenUI], true, { { "Extra", 0, 4 } }).empty());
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
	}
}

int main(int argc, char** argv)
{
	TestSettings();
	TestCommands();
	TestShopData();
	TestPlayerStrings();
	TestLimiter();
	TestSpecs();
	if (argc > 1)
		CheckFile(argv[1], argc > 2 && std::string(argv[2]) == "--shipped");

	std::cout << g_checks << " checks, " << g_failures << " failed\n";
	return g_failures == 0 ? 0 : 1;
}
