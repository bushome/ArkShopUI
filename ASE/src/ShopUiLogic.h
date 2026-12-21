#pragma once

// Game-free part of ArkShopUI: settings, the shop data sent to the shop UI mod, the text of the
// commands issued for a player, and the list of mod functions the plugin relies on. Nothing here
// touches the game or Windows, so tests\logic_tests.cpp can build and run it on its own.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "json.hpp"

namespace ShopUi
{
	// --------------------------------------------------------------------------------------------
	// Settings (the plugin's own config.json)
	// --------------------------------------------------------------------------------------------

	constexpr int kDefaultChunkSize = 30000;
	constexpr int kMinChunkSize = 1000;
	constexpr int kMaxChunkSize = 60000;
	constexpr int kDefaultMinActionIntervalMs = 150;
	constexpr int kMaxMinActionIntervalMs = 10000;

	// Cross-map and offline trade (Plugin.CrossServerTrade). The trade list is extended with players
	// online on the cluster's other maps and, optionally, players seen recently, read from the shared
	// MariaDB server; a trade to one of them is carried out by this plugin through ArkShop's exported
	// point functions. Off by default.
	constexpr int kDefaultOfflineDays = 14;
	constexpr int kMaxOfflineDays = 365;
	constexpr int kDefaultMaxTradeEntries = 100;
	constexpr int kMaxMaxTradeEntries = 500;
	constexpr int kDefaultMaxTradeListChars = 16000;
	constexpr int kMinMaxTradeListChars = 2000;
	constexpr int kMaxMaxTradeListChars = 20000;
	constexpr int kDefaultRefreshSeconds = 10;
	constexpr int kMinRefreshSeconds = 2;
	constexpr int kMaxRefreshSeconds = 300;
	constexpr std::size_t kMaxOfflineMarker = 32;
	enum class DirectorySource { ExternalPlugins, BuiltIn };

	inline const char* DirectorySourceName(DirectorySource source)
	{
		return source == DirectorySource::BuiltIn ? "BuiltIn" : "ExternalPlugins";
	}

	inline bool IsDirectoryServerKey(const std::string& key)
	{
		return !key.empty() && key.size() <= 128
			&& std::none_of(key.begin(), key.end(), [](unsigned char c) { return c < 32 || c == 127; });
	}

	struct DbSettings
	{
		std::string host = "127.0.0.1";
		int port = 3306;
		std::string user = "arkshopui";
		std::string password;
		bool ssl = false;

		bool operator==(const DbSettings& other) const
		{
			return host == other.host && port == other.port && user == other.user && password == other.password
				&& ssl == other.ssl;
		}
	};

	struct CrossTradeSettings
	{
		bool enabled = false;
		DirectorySource directory_source = DirectorySource::ExternalPlugins;
		std::string directory_table = "shopase.arkshopui_players";
		std::string server_key;                       // BuiltIn: explicit config or -ServerKey=; unique per map
		int heartbeat_seconds = 30;
		int online_timeout_seconds = 120;
		bool include_offline = false;
		int offline_days = kDefaultOfflineDays;
		int max_entries = kDefaultMaxTradeEntries;          // applies to every trade list, also with enabled false
		int max_list_chars = kDefaultMaxTradeListChars;     // same
		int refresh_seconds = kDefaultRefreshSeconds;
		bool post_to_discord = true;
		DbSettings db;
		std::string players_online_table = "servercomms.players_online";
		std::string characters_table = "playerlogin.characters";
		std::string shop_players_table = "shopase.arkshopplayers";
		std::string offline_marker = "* ";                  // put in front of offline players' names in the list
		std::string trade_failed_message = "<RichColor Color=\"1, 0, 0, 1\">The trade could not be completed. No points were moved.</>";
	};

	struct Settings
	{
		// Everything in config.json except the "Plugin" section. Sent to the mod as it is, under
		// the key "Config"; the mod reads its own settings (hotkey, labels, icons, ...) from it.
		nlohmann::json ui_config = nlohmann::json::object();

		int chunk_size = kDefaultChunkSize;                      // GetChunkSize
		int min_action_interval_ms = kDefaultMinActionIntervalMs; // Plugin.MinActionIntervalMs
		bool enable_trade = true;                                 // Plugin.EnableTrade
		bool require_has_mod = true;                              // Plugin.RequireHasMod
		bool log_actions = false;                                 // Plugin.LogActions
		bool hide_empty_kits = true;                              // Plugin.HideEmptyKits
		CrossTradeSettings cross;                                 // Plugin.CrossServerTrade

		std::vector<std::string> warnings;
	};

	inline int ReadInt(const nlohmann::json& object, const char* key, int fallback, int low, int high,
		std::vector<std::string>& warnings)
	{
		const auto found = object.find(key);
		if (found == object.end())
			return fallback;
		if (!found->is_number_integer())
		{
			warnings.push_back(std::string(key) + " must be a whole number; using " + std::to_string(fallback));
			return fallback;
		}
		const long long value = found->get<long long>();
		if (value < low || value > high)
		{
			const int clamped = value < low ? low : high;
			warnings.push_back(std::string(key) + " must be between " + std::to_string(low) + " and "
				+ std::to_string(high) + "; using " + std::to_string(clamped));
			return clamped;
		}
		return static_cast<int>(value);
	}

	inline bool ReadBool(const nlohmann::json& object, const char* key, bool fallback, std::vector<std::string>& warnings)
	{
		const auto found = object.find(key);
		if (found == object.end())
			return fallback;
		if (!found->is_boolean())
		{
			warnings.push_back(std::string(key) + " must be true or false; using " + (fallback ? "true" : "false"));
			return fallback;
		}
		return found->get<bool>();
	}

	inline bool IsTableName(const std::string& text);

	inline std::string ReadString(const nlohmann::json& object, const char* key, const std::string& fallback,
		std::vector<std::string>& warnings)
	{
		const auto found = object.find(key);
		if (found == object.end())
			return fallback;
		if (!found->is_string())
		{
			warnings.push_back(std::string(key) + " must be text; using \"" + fallback + "\"");
			return fallback;
		}
		return found->get<std::string>();
	}

	inline CrossTradeSettings ParseCrossTrade(const nlohmann::json& section, std::vector<std::string>& warnings)
	{
		CrossTradeSettings cross;
		cross.enabled = ReadBool(section, "Enabled", false, warnings);
		const std::string source = ReadString(section, "PlayerDirectorySource", "ExternalPlugins", warnings);
		if (source == "BuiltIn")
			cross.directory_source = DirectorySource::BuiltIn;
		else if (source != "ExternalPlugins")
			throw std::runtime_error("CrossServerTrade.PlayerDirectorySource must be ExternalPlugins or BuiltIn");
		const auto built_in = section.find("BuiltIn");
		if (built_in != section.end())
		{
			if (!built_in->is_object())
				throw std::runtime_error("CrossServerTrade.BuiltIn must be an object");
			cross.server_key = ReadString(*built_in, "ServerKey", "", warnings);
			cross.heartbeat_seconds = ReadInt(*built_in, "HeartbeatSeconds", 30, 5, 300, warnings);
			cross.online_timeout_seconds = ReadInt(*built_in, "OnlineTimeoutSeconds", (std::max)(120, cross.heartbeat_seconds * 3),
				cross.heartbeat_seconds * 3, 3600, warnings);
		}
		if (!cross.server_key.empty() && !IsDirectoryServerKey(cross.server_key))
			throw std::runtime_error("CrossServerTrade.BuiltIn.ServerKey must be at most 128 bytes without control characters");
		cross.include_offline = ReadBool(section, "IncludeOffline", false, warnings);
		cross.offline_days = ReadInt(section, "OfflineDays", kDefaultOfflineDays, 1, kMaxOfflineDays, warnings);
		cross.max_entries = ReadInt(section, "MaxEntries", kDefaultMaxTradeEntries, 1, kMaxMaxTradeEntries, warnings);
		cross.max_list_chars = ReadInt(section, "MaxTradeListChars", kDefaultMaxTradeListChars, kMinMaxTradeListChars,
			kMaxMaxTradeListChars, warnings);
		cross.refresh_seconds = ReadInt(section, "RefreshSeconds", kDefaultRefreshSeconds, kMinRefreshSeconds,
			kMaxRefreshSeconds, warnings);
		cross.post_to_discord = ReadBool(section, "PostToArkShopDiscord", true, warnings);
		cross.trade_failed_message = ReadString(section, "TradeFailedMessage", cross.trade_failed_message, warnings);
		cross.offline_marker = ReadString(section, "OfflineMarker", cross.offline_marker, warnings);
		if (cross.offline_marker.size() > kMaxOfflineMarker)
		{
			warnings.push_back("OfflineMarker must be at most " + std::to_string(kMaxOfflineMarker) + " characters; using \"* \"");
			cross.offline_marker = "* ";
		}
		for (const char c : cross.offline_marker)
		{
			if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F)
			{
				warnings.push_back("OfflineMarker must not contain control characters; using \"* \"");
				cross.offline_marker = "* ";
				break;
			}
		}

		const auto mysql = section.find("Mysql");
		if (mysql != section.end())
		{
			if (!mysql->is_object())
				warnings.push_back("CrossServerTrade.Mysql must be an object; using the defaults");
			else
			{
				cross.db.host = ReadString(*mysql, "Host", cross.db.host, warnings);
				cross.db.port = ReadInt(*mysql, "Port", cross.db.port, 1, 65535, warnings);
				cross.db.user = ReadString(*mysql, "User", cross.db.user, warnings);
				cross.db.password = ReadString(*mysql, "Password", cross.db.password, warnings);
				cross.db.ssl = ReadBool(*mysql, "Ssl", false, warnings);
			}
		}

		const auto tables = section.find("Tables");
		if (tables != section.end())
		{
			if (!tables->is_object())
				warnings.push_back("CrossServerTrade.Tables must be an object; using the defaults");
			else
			{
				const auto table = [&](const char* key, std::string& out)
				{
					const std::string value = ReadString(*tables, key, out, warnings);
					if (IsTableName(value))
						out = value;
					else
						warnings.push_back(std::string("CrossServerTrade.Tables.") + key
							+ " must be \"table\" or \"database.table\" (letters, digits, _ and $); using \"" + out + "\"");
				};
				table("PlayersOnline", cross.players_online_table);
				table("Characters", cross.characters_table);
				table("ShopPlayers", cross.shop_players_table);
				table("Directory", cross.directory_table);
			}
		}
		return cross;
	}

	// Throws std::runtime_error when the file is not a JSON object. Everything else falls back to
	// a default with a warning.
	inline Settings ParseSettings(const nlohmann::json& root)
	{
		if (!root.is_object())
			throw std::runtime_error("config.json must contain a JSON object");

		Settings settings;
		settings.ui_config = root;
		settings.ui_config.erase("Plugin");

		settings.chunk_size = ReadInt(settings.ui_config, "GetChunkSize", kDefaultChunkSize, kMinChunkSize, kMaxChunkSize,
			settings.warnings);
		settings.ui_config["GetChunkSize"] = settings.chunk_size;   // the mod reads it from the data as well

		const auto plugin = root.find("Plugin");
		if (plugin != root.end())
		{
			if (!plugin->is_object())
				settings.warnings.push_back("Plugin must be an object; using the defaults");
			else
			{
				settings.min_action_interval_ms = ReadInt(*plugin, "MinActionIntervalMs", kDefaultMinActionIntervalMs, 0,
					kMaxMinActionIntervalMs, settings.warnings);
				settings.enable_trade = ReadBool(*plugin, "EnableTrade", true, settings.warnings);
				settings.require_has_mod = ReadBool(*plugin, "RequireHasMod", true, settings.warnings);
				settings.log_actions = ReadBool(*plugin, "LogActions", false, settings.warnings);
				settings.hide_empty_kits = ReadBool(*plugin, "HideEmptyKits", true, settings.warnings);
				const auto cross = plugin->find("CrossServerTrade");
				if (cross != plugin->end())
				{
					if (!cross->is_object())
						settings.warnings.push_back("Plugin.CrossServerTrade must be an object; cross-map trade is off");
					else
						settings.cross = ParseCrossTrade(*cross, settings.warnings);
				}
			}
		}
		return settings;
	}

	// --------------------------------------------------------------------------------------------
	// ArkShop's config.json: the chat command words and the shop sections
	// --------------------------------------------------------------------------------------------

	// A word that can be put into a chat command line: not empty, not overlong, and without spaces
	// or control characters (which would start a new argument or a new line).
	inline bool IsSafeWord(const std::string& text)
	{
		if (text.empty() || text.size() > 256)
			return false;
		for (const char c : text)
		{
			const unsigned char u = static_cast<unsigned char>(c);
			if (u <= 0x20 || u == 0x7F)
				return false;
		}
		return true;
	}

	// The words ArkShop registered its chat commands under. An empty word means the action is not
	// available (the entry is missing from ArkShop's config or cannot be used as a command word).
	struct Commands
	{
		std::string shop, points, kit, buy_kit, buy, sell, trade;
		std::vector<std::string> warnings;
	};

	inline Commands ParseCommands(const nlohmann::json& arkshop_config)
	{
		Commands commands;
		const auto messages = arkshop_config.find("Messages");
		const bool has_messages = arkshop_config.is_object() && messages != arkshop_config.end() && messages->is_object();
		const auto read = [&](const char* key, std::string& out)
		{
			if (has_messages)
			{
				const auto found = messages->find(key);
				if (found != messages->end() && found->is_string() && IsSafeWord(found->get<std::string>()))
				{
					out = found->get<std::string>();
					return;
				}
			}
			commands.warnings.push_back(std::string("ArkShop config: Messages.") + key
				+ " is missing or not a single word; that action is off");
		};
		read("ShopCmd", commands.shop);
		read("PointsCmd", commands.points);
		read("KitCmd", commands.kit);
		read("BuyKitCmd", commands.buy_kit);
		read("BuyCmd", commands.buy);
		read("SellCmd", commands.sell);
		read("TradeCmd", commands.trade);
		return commands;
	}

	// True when a kit has no Items, Dinos or Commands. ArkShop refuses to sell or redeem such a kit
	// (ConfigError), so the shop doesn't offer it. Same test as ArkShop's own.
	inline bool KitGivesNothing(const nlohmann::json& kit)
	{
		const auto has_entries = [&](const char* key)
		{
			const auto found = kit.find(key);
			return found != kit.end() && found->is_array() && !found->empty();
		};
		return kit.is_object() && !has_entries("Items") && !has_entries("Dinos") && !has_entries("Commands");
	}

	// The one string the mod's shop is built from: ArkShop's Kits, ShopItems and SellItems sections
	// unchanged except that kits giving nothing are left out, plus the UI settings under "Config".
	// Compact, keys in alphabetical order.
	inline std::string BuildShopData(const nlohmann::json& arkshop_config, const nlohmann::json& ui_config)
	{
		const auto section = [&](const char* key)
		{
			if (arkshop_config.is_object())
			{
				const auto found = arkshop_config.find(key);
				if (found != arkshop_config.end() && found->is_object())
					return *found;
			}
			return nlohmann::json(nlohmann::json::object());
		};
		nlohmann::json data = nlohmann::json::object();
		data["Config"] = ui_config.is_object() ? ui_config : nlohmann::json(nlohmann::json::object());
		nlohmann::json kits = section("Kits");
		for (auto iter = kits.begin(); iter != kits.end();)
			iter = KitGivesNothing(*iter) ? kits.erase(iter) : std::next(iter);
		data["Kits"] = std::move(kits);
		data["SellItems"] = section("SellItems");
		data["ShopItems"] = section("ShopItems");
		return data.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
	}

	// --------------------------------------------------------------------------------------------
	// Strings sent to a player's UI
	// --------------------------------------------------------------------------------------------

	// "Default,Admins,TribeSize:3,TribeOnline:2," - every entry followed by a comma.
	inline std::string GroupsText(const std::vector<std::string>& groups, int tribe_size, int tribe_online)
	{
		std::string out;
		for (const std::string& group : groups)
		{
			if (group.empty())
				continue;
			out += group;
			out += ',';
		}
		out += "TribeSize:" + std::to_string(tribe_size < 1 ? 1 : tribe_size) + ",";
		out += "TribeOnline:" + std::to_string(tribe_online < 1 ? 1 : tribe_online) + ",";
		return out;
	}

	struct TradePlayer
	{
		std::string name;
		std::string tribe;
		std::string id;          // the id the trade command is given (Steam id as decimal text)
		std::string player_id;   // in-game player id
		bool offline = false;    // listed from the offline characters (cross-map trade)
	};

	inline std::string TradePlayersJson(const std::vector<TradePlayer>& players)
	{
		nlohmann::json list = nlohmann::json::array();
		for (const TradePlayer& player : players)
		{
			list.push_back({
				{ "Name", player.name },
				{ "PlayerId", player.player_id },
				{ "SteamId", player.id },
				{ "Tribe", player.tribe },
			});
		}
		nlohmann::json out = nlohmann::json::object();
		out["Players"] = std::move(list);
		return out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
	}

	// The player's kit list without the kits they hold none of, for the stash view. ArkShop writes
	// every configured kit into the list (amount 0 for kits not held), and the mod shows each entry.
	// Only entries whose "Amount" is a number of 0 or less are removed; anything else is kept as it
	// is. Text that is not a JSON object, or a list with nothing to remove, is returned unchanged.
	inline std::string StashWithoutEmptyKits(const std::string& raw)
	{
		nlohmann::json kits = nlohmann::json::parse(raw, nullptr, false);
		if (kits.is_discarded() || !kits.is_object())
			return raw;
		bool removed = false;
		for (auto it = kits.begin(); it != kits.end();)
		{
			const nlohmann::json& entry = it.value();
			const auto amount = entry.is_object() ? entry.find("Amount") : entry.end();
			if (entry.is_object() && amount != entry.end() && amount->is_number() && amount->get<double>() <= 0)
			{
				it = kits.erase(it);
				removed = true;
			}
			else
				++it;
		}
		return removed ? kits.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) : raw;
	}

	// --------------------------------------------------------------------------------------------
	// Command lines issued for a player. Each returns nothing when the action is off or the values
	// sent by the client cannot be used.
	// --------------------------------------------------------------------------------------------

	// Values of ROS_OnPurchaseTry's Type (which tab the click came from), confirmed in game: the
	// Items tab sends 0, the Kits tab 1. The mod's enum names them NewEnumerator1 (item) and
	// NewEnumerator0 (kit): in a Blueprint enum the name is fixed when an entry is created and the
	// value follows the entry's position, so the names say nothing about the values, and a mod update
	// that reorders the entries changes the values. PurchaseLine therefore decides by the id first
	// (see Catalog) and uses Type only when the id does not settle it.
	constexpr std::uint8_t kPurchaseItem = 0;
	constexpr std::uint8_t kPurchaseKit = 1;

	// The ids in ArkShop's ShopItems and Kits sections. ArkShop looks ids up by exact, case-sensitive
	// match, and so does this.
	struct Catalog
	{
		std::unordered_set<std::string> items;
		std::unordered_set<std::string> kits;
		std::vector<std::string> in_both;   // ids that are an item and a kit at once
	};

	inline Catalog ParseCatalog(const nlohmann::json& arkshop_config)
	{
		Catalog catalog;
		const auto keys = [&](const char* section, std::unordered_set<std::string>& out)
		{
			if (!arkshop_config.is_object())
				return;
			const auto found = arkshop_config.find(section);
			if (found == arkshop_config.end() || !found->is_object())
				return;
			for (auto entry = found->begin(); entry != found->end(); ++entry)
				out.insert(entry.key());
		};
		keys("ShopItems", catalog.items);
		keys("Kits", catalog.kits);
		for (const std::string& id : catalog.items)
			if (catalog.kits.count(id) != 0)
				catalog.in_both.push_back(id);
		std::sort(catalog.in_both.begin(), catalog.in_both.end());
		return catalog;
	}

	enum class PurchaseKind { Item, Kit, Unknown };

	// An id found in only one section is bought from that section, whatever the tab value says.
	// Only an id in both sections, or in neither, goes by the tab value.
	inline PurchaseKind KindOf(const Catalog& catalog, std::uint8_t type, const std::string& name)
	{
		const bool item = catalog.items.count(name) != 0;
		const bool kit = catalog.kits.count(name) != 0;
		if (item && !kit)
			return PurchaseKind::Item;
		if (kit && !item)
			return PurchaseKind::Kit;
		if (type == kPurchaseItem)
			return PurchaseKind::Item;
		if (type == kPurchaseKit)
			return PurchaseKind::Kit;
		return PurchaseKind::Unknown;
	}

	inline std::optional<std::string> WithNameAndAmount(const std::string& word, const std::string& name, int amount)
	{
		if (word.empty() || !IsSafeWord(name) || amount < 1)
			return std::nullopt;
		return word + " " + name + " " + std::to_string(amount);
	}

	inline std::optional<std::string> PurchaseLine(const Commands& commands, const Catalog& catalog, std::uint8_t type,
		const std::string& name, int amount)
	{
		switch (KindOf(catalog, type, name))
		{
		case PurchaseKind::Item:
			return WithNameAndAmount(commands.buy, name, amount);
		case PurchaseKind::Kit:
			return WithNameAndAmount(commands.buy_kit, name, amount);
		default:
			return std::nullopt;
		}
	}

	inline std::optional<std::string> RedeemLine(const Commands& commands, const std::string& kit_name)
	{
		if (commands.kit.empty() || !IsSafeWord(kit_name))
			return std::nullopt;
		return commands.kit + " " + kit_name;
	}

	inline std::optional<std::string> SellLine(const Commands& commands, const std::string& name, int amount)
	{
		return WithNameAndAmount(commands.sell, name, amount);
	}

	inline std::optional<std::string> TradeLine(const Commands& commands, const Settings& settings, const std::string& target_id, int amount)
	{
		if (!settings.enable_trade)
			return std::nullopt;
		return WithNameAndAmount(commands.trade, target_id, amount);
	}

	inline std::optional<std::string> BareLine(const std::string& word)
	{
		if (word.empty())
			return std::nullopt;
		return word;
	}

	// --------------------------------------------------------------------------------------------
	// Cross-map and offline trade
	// --------------------------------------------------------------------------------------------

	// An ASE player's Steam id (SteamID64 of an individual account) as decimal text: 17 digits
	// starting 7656119.
	inline bool IsPlayerId(const std::string& text)
	{
		if (text.size() != 17 || text.compare(0, 7, "7656119") != 0)
			return false;
		for (const char c : text)
			if (c < '0' || c > '9')
				return false;
		return true;
	}

	inline std::string Lower(std::string text)
	{
		for (char& c : text)
			if (c >= 'A' && c <= 'Z')
				c = static_cast<char>(c - 'A' + 'a');
		return text;
	}

	// "table" or "database.table", each part letters, digits, '_' or '$', at most 64 characters.
	inline bool IsTableName(const std::string& text)
	{
		if (text.empty() || text.size() > 129)
			return false;
		int parts = 1;
		std::size_t part_length = 0;
		for (const char c : text)
		{
			if (c == '.')
			{
				if (part_length == 0 || ++parts > 2)
					return false;
				part_length = 0;
				continue;
			}
			const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$';
			if (!ok || ++part_length > 64)
				return false;
		}
		return part_length != 0;
	}

	// `database`.`table` - only called with names IsTableName accepted.
	inline std::string QuoteTable(const std::string& name)
	{
		std::string out = "`";
		for (const char c : name)
			out += c == '.' ? std::string("`.`") : std::string(1, c);
		return out + "`";
	}

	inline std::string OnlinePlayersSql(const CrossTradeSettings& cross)
	{
		if (cross.directory_source == DirectorySource::BuiltIn)
			return "SELECT steam_id, name, tribe_name, player_id FROM " + QuoteTable(cross.directory_table)
				+ " WHERE online = 1 AND last_seen >= UNIX_TIMESTAMP() - " + std::to_string(cross.online_timeout_seconds);
		return "SELECT player_key, name, tribe_name, player_id FROM " + QuoteTable(cross.players_online_table);
	}

	// Characters seen within OfflineDays, most recent first. Characters in transit are left out: they
	// are on their way to another map and show up there.
	inline std::string OfflinePlayersSql(const CrossTradeSettings& cross, int limit)
	{
		if (cross.directory_source == DirectorySource::BuiltIn)
			return "SELECT steam_id, name, tribe_name, player_id FROM " + QuoteTable(cross.directory_table)
				+ " WHERE name <> '' AND (online = 0 OR last_seen < UNIX_TIMESTAMP() - "
				+ std::to_string(cross.online_timeout_seconds) + ") AND last_seen >= UNIX_TIMESTAMP() - "
				+ std::to_string(static_cast<long long>(cross.offline_days) * 86400)
				+ " ORDER BY last_seen DESC LIMIT " + std::to_string(limit < 1 ? 1 : limit);
		return "SELECT steam_id, name, tribe_name, player_id FROM " + QuoteTable(cross.characters_table)
			+ " WHERE name <> '' AND in_transit = 0 AND last_seen >= UNIX_TIMESTAMP() - "
			+ std::to_string(static_cast<long long>(cross.offline_days) * 86400)
			+ " ORDER BY last_seen DESC LIMIT " + std::to_string(limit < 1 ? 1 : limit);
	}

	// Compare snapshots in a stable order so controller-list ordering does not cause database writes.
	inline void SortDirectoryPlayers(std::vector<TradePlayer>& players)
	{
		std::sort(players.begin(), players.end(), [](const TradePlayer& a, const TradePlayer& b) { return a.id < b.id; });
	}

	inline bool SameDirectoryPlayers(const std::vector<TradePlayer>& a, const std::vector<TradePlayer>& b)
	{
		if (a.size() != b.size()) return false;
		for (std::size_t i = 0; i < a.size(); ++i)
			if (a[i].id != b[i].id || a[i].name != b[i].name || a[i].tribe != b[i].tribe || a[i].player_id != b[i].player_id)
				return false;
		return true;
	}

	// Which of these ids have an ArkShop row (only they can receive points). The ids are checked with
	// IsPlayerId, so they need no escaping; ids that fail the check are left out. Empty when none is left.
	inline std::string ShopRowsSql(const CrossTradeSettings& cross, const std::vector<std::string>& ids)
	{
		std::string list;
		for (const std::string& id : ids)
		{
			if (!IsPlayerId(id))
				continue;
			if (!list.empty())
				list += ',';
			list += id;   // ArkShop's SteamId column is BIGINT UNSIGNED
		}
		if (list.empty())
			return "";
		return "SELECT SteamId FROM " + QuoteTable(cross.shop_players_table) + " WHERE SteamId IN (" + list + ")";
	}

	// The players offered for cross-map trade: online elsewhere first (by name), then offline (in the
	// order given, most recently seen first). Only valid Steam ids with an ArkShop row; each id once,
	// online winning over offline.
	inline std::vector<TradePlayer> BuildCrossList(std::vector<TradePlayer> online, const std::vector<TradePlayer>& offline,
		const std::unordered_set<std::string>& with_shop_row)
	{
		std::stable_sort(online.begin(), online.end(), [](const TradePlayer& a, const TradePlayer& b)
		{
			return Lower(a.name) < Lower(b.name);
		});
		std::vector<TradePlayer> out;
		std::unordered_set<std::string> seen;
		const auto take = [&](const std::vector<TradePlayer>& rows, bool offline_rows)
		{
			for (TradePlayer row : rows)
			{
				row.id = Lower(row.id);
				row.offline = offline_rows;
				if (!IsPlayerId(row.id) || with_shop_row.count(row.id) == 0 || !seen.insert(row.id).second)
					continue;
				out.push_back(std::move(row));
			}
		};
		take(online, false);
		take(offline, true);
		return out;
	}

	inline std::size_t EntryJsonSize(const TradePlayer& player)
	{
		const nlohmann::json entry = {
			{ "Name", player.name }, { "PlayerId", player.player_id }, { "SteamId", player.id }, { "Tribe", player.tribe } };
		return entry.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace).size();
	}

	inline bool HasNonAscii(const std::string& text)
	{
		for (const char c : text)
			if (static_cast<unsigned char>(c) >= 0x80)
				return true;
		return false;
	}

	// The trade list sent to one player: players on this map first, then the cross-map list; without
	// the player themselves and without repeats. Offline players' names get offline_marker in front
	// (display only: the trade itself goes by the id). Stops at max_entries, or before the JSON would pass
	// max_chars. A string with any non-ASCII character goes over the network as UTF-16, so it is
	// counted at twice its length.
	inline std::vector<TradePlayer> MergeTradeList(const std::vector<TradePlayer>& same_map, const std::vector<TradePlayer>& cross,
		const std::string& self_id, int max_entries, int max_chars, const std::string& offline_marker = "")
	{
		std::vector<TradePlayer> out;
		std::unordered_set<std::string> seen;
		const std::string self = Lower(self_id);
		std::size_t bytes = TradePlayersJson({}).size();
		bool wide = false;
		bool full = false;
		const auto take = [&](const std::vector<TradePlayer>& rows)
		{
			for (TradePlayer row : rows)
			{
				if (full)
					return;
				if (row.offline)
					row.name = offline_marker + row.name;
				const std::string id = Lower(row.id);
				if (id.empty() || id == self || seen.count(id) != 0)
					continue;
				if (static_cast<int>(out.size()) >= max_entries)
				{
					full = true;
					return;
				}
				const std::size_t next_bytes = bytes + EntryJsonSize(row) + (out.empty() ? 0 : 1);
				const bool next_wide = wide || HasNonAscii(row.name) || HasNonAscii(row.tribe) || HasNonAscii(row.player_id);
				if ((next_wide ? next_bytes * 2 : next_bytes) > static_cast<std::size_t>(max_chars))
				{
					full = true;
					return;
				}
				bytes = next_bytes;
				wide = next_wide;
				seen.insert(id);
				out.push_back(std::move(row));
			}
		};
		take(same_map);
		take(cross);
		return out;
	}

	// ArkShop's own texts used for trades, from its config's Messages section (its defaults when missing).
	struct TradeTexts
	{
		std::string sender = "ArkShop";
		std::string sent_points = "<RichColor Color=\"0, 1, 0, 1\">You have successfully sent {0} points to {1}</>";
		std::string no_points = "<RichColor Color=\"1, 0, 0, 1\">You don't have enough points</>";
		std::string cant_give_points = "<RichColor Color=\"1, 0, 0, 1\">You can't give points to yourself</>";
		std::string no_player = "<RichColor Color=\"1, 0, 0, 1\">Player doesn't exist</>";
		std::string refund_error = "Points refunded due to an error";
		// A trade whose points couldn't be added to the receiver: the reason and the refund in one line.
		std::string trade_refunded = "<RichColor Color=\"1, 0, 0, 1\">Couldn't send {0} points to {1}: the shop database couldn't be updated. Your {0} points were returned.</>";
		std::string trade_refund_failed = "<RichColor Color=\"1, 0, 0, 1\">Couldn't send {0} points to {1}: the shop database couldn't be updated, and your {0} points couldn't be returned. Please tell an admin.</>";
	};

	inline TradeTexts ParseTradeTexts(const nlohmann::json& arkshop_config)
	{
		TradeTexts texts;
		if (!arkshop_config.is_object())
			return texts;
		const auto messages = arkshop_config.find("Messages");
		if (messages == arkshop_config.end() || !messages->is_object())
			return texts;
		const auto read = [&](const char* key, std::string& out)
		{
			const auto found = messages->find(key);
			if (found != messages->end() && found->is_string())
				out = found->get<std::string>();
		};
		read("Sender", texts.sender);
		read("SentPoints", texts.sent_points);
		read("NoPoints", texts.no_points);
		read("CantGivePoints", texts.cant_give_points);
		read("NoPlayer", texts.no_player);
		read("RefundError", texts.refund_error);
		read("TradeRefunded", texts.trade_refunded);
		read("TradeRefundFailed", texts.trade_refund_failed);
		return texts;
	}

	// ArkShop's message placeholders {0}, {1}, ... replaced by the values given. Anything else in
	// braces is left as it is.
	inline std::string FormatText(const std::string& text, const std::vector<std::string>& values)
	{
		std::string out;
		for (std::size_t i = 0; i < text.size(); ++i)
		{
			if (text[i] == '{')
			{
				const std::size_t close = text.find('}', i);
				if (close != std::string::npos && close > i + 1 && close - i <= 3)
				{
					const std::string number = text.substr(i + 1, close - i - 1);
					bool digits = true;
					for (const char c : number)
						digits = digits && c >= '0' && c <= '9';
					if (digits)
					{
						const std::size_t index = static_cast<std::size_t>(std::stoi(number));
						if (index < values.size())
						{
							out += values[index];
							i = close;
							continue;
						}
					}
				}
			}
			out += text[i];
		}
		return out;
	}

	// ArkShop's Discord webhook for its logs (General.Discord).
	struct ArkShopDiscord
	{
		bool enabled = false;
		std::string sender_name;
		std::string url;
	};

	inline ArkShopDiscord ParseArkShopDiscord(const nlohmann::json& arkshop_config)
	{
		ArkShopDiscord discord;
		if (!arkshop_config.is_object())
			return discord;
		const auto general = arkshop_config.find("General");
		if (general == arkshop_config.end() || !general->is_object())
			return discord;
		const auto found = general->find("Discord");
		if (found == general->end() || !found->is_object())
			return discord;
		const nlohmann::json& section = *found;
		if (section.contains("Enabled") && section["Enabled"].is_boolean())
			discord.enabled = section["Enabled"].get<bool>();
		if (section.contains("SenderName") && section["SenderName"].is_string())
			discord.sender_name = section["SenderName"].get<std::string>();
		if (section.contains("URL") && section["URL"].is_string())
			discord.url = section["URL"].get<std::string>();
		return discord;
	}

	// Same layout as ArkShop's own trade log line.
	inline std::string TradeLogLine(const std::string& map, const std::string& sender_name, const std::string& sender_id,
		const std::string& receiver_name, const std::string& receiver_id, int amount)
	{
		return "[" + map + "] " + sender_name + "(" + sender_id + ") Traded points with: " + receiver_name + "("
			+ receiver_id + ") Amount: " + std::to_string(amount);
	}

	inline std::string DiscordBody(const std::string& log_line, const std::string& sender_name)
	{
		nlohmann::json body = nlohmann::json::object();
		body["content"] = "```stylus\n" + log_line + "```";
		body["username"] = sender_name;
		body["avatar_url"] = nullptr;
		return body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
	}

	enum class CrossTradeCheck { Ok, BadAmount, Self, UnknownReceiver };

	// What can be decided before ArkShop is asked: the amount, the receiver not being the sender, and
	// the receiver being one of the players this server offered (a client cannot name anyone else).
	inline CrossTradeCheck CheckCrossTrade(const std::string& sender_id, const std::string& receiver_id, int amount,
		bool receiver_offered)
	{
		if (amount < 1)
			return CrossTradeCheck::BadAmount;
		if (Lower(receiver_id) == Lower(sender_id))
			return CrossTradeCheck::Self;
		if (!IsPlayerId(Lower(receiver_id)) || !receiver_offered)
			return CrossTradeCheck::UnknownReceiver;
		return CrossTradeCheck::Ok;
	}

	// --------------------------------------------------------------------------------------------
	// Spacing of one player's actions
	// --------------------------------------------------------------------------------------------

	class ActionLimiter
	{
	public:
		// True when the player's last accepted action is at least interval_ms old (or there is none).
		bool Allow(std::uint64_t player, std::uint64_t now_ms, int interval_ms)
		{
			if (interval_ms <= 0)
				return true;
			if (last_.size() > 4096)
				last_.clear();
			const auto found = last_.find(player);
			if (found != last_.end() && now_ms - found->second < static_cast<std::uint64_t>(interval_ms))
				return false;
			last_[player] = now_ms;
			return true;
		}

	private:
		std::unordered_map<std::uint64_t, std::uint64_t> last_;
	};

	// --------------------------------------------------------------------------------------------
	// The mod functions the plugin calls or listens for, with the parameter layout it was written
	// against. The plugin compares this list with the mod's own description of itself when it
	// starts, and stays off when they differ (a mod update changed the interface).
	// --------------------------------------------------------------------------------------------

	enum class Owner { Buff, Singleton };

	enum Fn : int
	{
		// Sent by the client to the player's buff
		kOpenUI, kGetPoints, kGetKitsStash, kGetPermissions, kRefreshTradePlayers,
		kOnPurchaseTry, kOnRedeemKitTry, kOnSellTry, kOnTradeTry,
		// Asked by the shop data holder (ArkShopUI_CCA_FCAS_C). The ASE mod has no GetChunkSize: it
		// compresses and sends the data itself.
		kGetShopData,
		kFirstOutgoing,
		// Called on the player's buff
		kOpenUIReturn = kFirstOutgoing, kGetPointsReturn, kGetKitsStashReturn, kPermissionsReturn,
		kRefreshTradePlayersReturn, kForceUpdateShopData,
		// Called on the shop data holder
		kGetShopDataReturn,
		kFnCount
	};

	struct Param
	{
		std::string name;
		int offset = 0;
		int size = 0;
		std::string property_type;
		int array_dim = 1;

		bool operator==(const Param& other) const
		{
			return name == other.name && offset == other.offset && size == other.size
				&& property_type == other.property_type && array_dim == other.array_dim;
		}
	};

	struct FunctionSpec
	{
		Fn id;
		Owner owner;
		const char* name;
		std::vector<Param> params;
	};

	// Layout verified against the ASE mod reflection snapshot from November 29, 2026.
	constexpr int kStringSize = 16;   // FString
	constexpr int kIntSize = 4;
	constexpr int kByteSize = 1;

	inline const std::vector<FunctionSpec>& FunctionSpecs()
	{
		static const std::vector<FunctionSpec> specs = {
			{ kOpenUI, Owner::Buff, "ROS_OpenUI", {} },
			{ kGetPoints, Owner::Buff, "ROS_GetPoints", {} },
			{ kGetKitsStash, Owner::Buff, "ROS_GetKitsStash", {} },
			{ kGetPermissions, Owner::Buff, "ROS_GetPermissions", {} },
			{ kRefreshTradePlayers, Owner::Buff, "ROS_RefreshTradePlayers", {} },
			{ kOnPurchaseTry, Owner::Buff, "ROS_OnPurchaseTry",
				{ { "Type", 0, kByteSize, "ByteProperty" }, { "Name", 8, kStringSize, "StrProperty" }, { "amount", 24, kIntSize, "IntProperty" } } },
			{ kOnRedeemKitTry, Owner::Buff, "ROS_OnRedeemKitTry", { { "KitName", 0, kStringSize, "StrProperty" } } },
			{ kOnSellTry, Owner::Buff, "ROS_OnSellTry", { { "Name", 0, kStringSize, "StrProperty" }, { "amount", 16, kIntSize, "IntProperty" } } },
			{ kOnTradeTry, Owner::Buff, "ROS_OnTradeTry", { { "SteamID", 0, kStringSize, "StrProperty" }, { "Qty", 16, kIntSize, "IntProperty" } } },
			{ kGetShopData, Owner::Singleton, "GetShopData", {} },
			{ kOpenUIReturn, Owner::Buff, "ROC_OpenUIReturn", {} },
			{ kGetPointsReturn, Owner::Buff, "ROC_GetPointsReturn", { { "Points", 0, kIntSize, "IntProperty" } } },
			{ kGetKitsStashReturn, Owner::Buff, "ROC_GetKitsStashReturn", { { "StashRaw", 0, kStringSize, "StrProperty" } } },
			{ kPermissionsReturn, Owner::Buff, "ROC_GetPermissions", { { "Groups", 0, kStringSize, "StrProperty" } } },
			{ kRefreshTradePlayersReturn, Owner::Buff, "ROC_RefreshTradePlayersReturn", { { "PlayerData", 0, kStringSize, "StrProperty" } } },
			{ kForceUpdateShopData, Owner::Buff, "ForceUpdateShopData", {} },
			{ kGetShopDataReturn, Owner::Singleton, "GetShopDataReturn", { { "Data", 0, kStringSize, "StrProperty" } } },
		};
		return specs;
	}

	inline std::string ParamsText(const std::vector<Param>& params)
	{
		std::string out = "(";
		for (std::size_t i = 0; i < params.size(); ++i)
		{
			if (i != 0)
				out += ", ";
			out += params[i].name + " @" + std::to_string(params[i].offset) + " size " + std::to_string(params[i].size)
				+ " " + params[i].property_type + "[" + std::to_string(params[i].array_dim) + "]";
		}
		return out + ")";
	}

	// Empty when the function the mod has matches the spec; otherwise what differs.
	inline std::string SignatureProblem(const FunctionSpec& spec, bool found, const std::vector<Param>& actual)
	{
		if (!found)
			return std::string(spec.name) + ": not found";
		if (actual == spec.params)
			return "";
		return std::string(spec.name) + ": expected " + ParamsText(spec.params) + ", the mod has " + ParamsText(actual);
	}
}
