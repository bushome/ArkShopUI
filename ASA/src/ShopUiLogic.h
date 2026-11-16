#pragma once

// Game-free part of ArkShopUI: settings, the shop data sent to the shop UI mod, the text of the
// commands issued for a player, and the list of mod functions the plugin relies on. Nothing here
// touches the game or Windows, so tests\logic_tests.cpp can build and run it on its own.

#include <algorithm>
#include <cstddef>
#include <cstdint>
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

	// The one string the mod's shop is built from: ArkShop's Kits, ShopItems and SellItems sections
	// unchanged, plus the UI settings under "Config". Compact, keys in alphabetical order.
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
		data["Kits"] = section("Kits");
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
		std::string id;          // the id the trade command is given (EOS id)
		std::string player_id;   // in-game player id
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
		// Asked by the singleton
		kGetShopData, kGetChunkSize,
		kFirstOutgoing,
		// Called on the player's buff
		kOpenUIReturn = kFirstOutgoing, kGetPointsReturn, kGetKitsStashReturn, kPermissionsReturn,
		kRefreshTradePlayersReturn, kForceUpdateShopData,
		// Called on the singleton
		kGetShopDataReturn, kGetChunkSizeReturn,
		kFnCount
	};

	struct Param
	{
		std::string name;
		int offset = 0;
		int size = 0;

		bool operator==(const Param& other) const
		{
			return name == other.name && offset == other.offset && size == other.size;
		}
	};

	struct FunctionSpec
	{
		Fn id;
		Owner owner;
		const char* name;
		std::vector<Param> params;
	};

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
				{ { "Type", 0, kByteSize }, { "Name", 8, kStringSize }, { "Amount", 24, kIntSize } } },
			{ kOnRedeemKitTry, Owner::Buff, "ROS_OnRedeemKitTry", { { "KitName", 0, kStringSize } } },
			{ kOnSellTry, Owner::Buff, "ROS_OnSellTry", { { "Name", 0, kStringSize }, { "Amount", 16, kIntSize } } },
			{ kOnTradeTry, Owner::Buff, "ROS_OnTradeTry", { { "SteamID", 0, kStringSize }, { "Qty", 16, kIntSize } } },
			{ kGetShopData, Owner::Singleton, "GetShopData", {} },
			{ kGetChunkSize, Owner::Singleton, "GetChunkSize", {} },
			{ kOpenUIReturn, Owner::Buff, "ROC_OpenUIReturn", {} },
			{ kGetPointsReturn, Owner::Buff, "ROC_GetPointsReturn", { { "Points", 0, kIntSize } } },
			{ kGetKitsStashReturn, Owner::Buff, "ROC_GetKitsStashReturn", { { "StashRaw", 0, kStringSize } } },
			{ kPermissionsReturn, Owner::Buff, "ROC_GetPermissions", { { "Groups", 0, kStringSize } } },
			{ kRefreshTradePlayersReturn, Owner::Buff, "ROC_RefreshTradePlayersReturn", { { "PlayerData", 0, kStringSize } } },
			{ kForceUpdateShopData, Owner::Buff, "ForceUpdateShopData", {} },
			{ kGetShopDataReturn, Owner::Singleton, "GetShopDataReturn", { { "Data", 0, kStringSize } } },
			{ kGetChunkSizeReturn, Owner::Singleton, "GetChunkSizeReturn", { { "ChunkSize", 0, kIntSize } } },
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
			out += params[i].name + " @" + std::to_string(params[i].offset) + " size " + std::to_string(params[i].size);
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
