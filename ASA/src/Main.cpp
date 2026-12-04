// ArkShopUI - connects ArkShop to the in-game shop window of the Ark Shop UI mod (/FC_ArkShopUI/).
//
// ArkShop looks for a plugin of this name and calls six functions in it (bottom of this file) to
// open a player's shop window and to keep the points and kits shown in it current. The mod in turn
// reports what the player does in the window (buy, redeem, sell, trade, open by hotkey) through
// remote calls on a buff every player character carries. This plugin sits between the two:
//
//   ArkShop -> mod   The six exported functions call the matching function on the player's buff.
//   mod -> ArkShop   One hook on UObject::ProcessEvent sees the remote calls arrive. Each becomes
//                    the chat command the player could have typed (/buy, /buykit, /kit, /sell,
//                    /trade, /shop), handed to the server API's chat command dispatch, so ArkShop
//                    applies its own rules and answers through the six functions.
//   shop content     ArkShop's Kits, ShopItems and SellItems plus this plugin's config.json are
//                    given to the mod's world singleton as one JSON string. The mod sends it on to
//                    the clients itself.
//
// The mod's classes and functions are found by name once the map has loaded, and their parameter
// layout is compared with the one this file was written against (ShopUiLogic.h). If a mod update
// changed it the plugin stays off and says so in the log, and ArkShop falls back to chat output.
//
// Everything that touches the game runs on the game thread: the one-second timer, console and RCON
// commands, the remote calls, and ArkShop's calls. Calls arriving on another thread are refused.
//
// Cross-map trade (Plugin.CrossServerTrade, off by default): the trade list also offers players online
// on the cluster's other maps and, optionally, players seen recently. They are read from the shared
// MariaDB server on a worker thread and cached; the trade tab is answered from the cache at once and
// refreshed when the cache is older than RefreshSeconds. A trade to one of them cannot go through
// ArkShop's /trade (it needs the receiver on this map), so this plugin moves the points itself with
// ArkShop's exported functions, following the same checks and order as /trade.

#include "API/ARK/Ark.h"
#include "Requests.h"

#include <algorithm>
#include <cwctype>
#include <atomic>
#include <cstdint>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <shellapi.h>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ArkShopApi.h"
#include "Database.h"
#include "PermissionsApi.h"
#include "PlayerDirectory.h"
#include "ShopUiLogic.h"

#ifndef PROJECT_NAME
#define PROJECT_NAME "ArkShopUI"
#endif

namespace
{
	using ShopUi::Fn;

	constexpr const char* kTimerId = PROJECT_NAME "_Timer";
	constexpr const char* kChatCallbackId = PROJECT_NAME "_Chat";
	constexpr const char* kReloadCommand = PROJECT_NAME ".Reload";
	constexpr const char* kStatusCommand = PROJECT_NAME ".Status";

	constexpr const char* kModPath = "/FC_ArkShopUI/";
	constexpr const char* kBuffClassName = "ArkShopUI_Buff_FCAS_C";
	constexpr const char* kSingletonClassName = "ArkShopUI_CCA_FCAS_C";
	constexpr const char* kHasModProperty = "HasMod";

	constexpr const char* kHookProcessEvent = "UObject.ProcessEvent(UFunction*,void*)";
	constexpr const char* kFnGetPathName = "UObjectBaseUtility.GetPathName(UObject*)";

	constexpr std::uint64_t kPropertyFlagParm = 0x80;   // the property is a function parameter

	// ------------------------------------------------------------------------------------------
	// Engine layout. Every offset and function is asked for once while the plugin loads: the
	// server API refuses to load a plugin that asks for a missing one during Plugin_Init, whereas
	// asking later would stop the server.
	// ------------------------------------------------------------------------------------------

	struct Offsets
	{
		DWORD64 object_class = 0;        // UObjectBase.ClassPrivate          UClass*
		DWORD64 object_name = 0;         // UObjectBase.NamePrivate           FName
		DWORD64 struct_children = 0;     // UStruct.Children                  UField*   (functions)
		DWORD64 struct_properties = 0;   // UStruct.ChildProperties           FField*   (properties)
		DWORD64 ufield_next = 0;         // UField.Next                       UField*
		DWORD64 ffield_next = 0;         // FField.Next                       FField*
		DWORD64 ffield_name = 0;         // FField.NamePrivate                FName
		DWORD64 field_class = 0;
		DWORD64 field_class_name = 0;
		DWORD64 function_parms_size = 0;
		DWORD64 bool_mask = 0;
		DWORD64 bool_byte_offset = 0;
		DWORD64 property_size = 0;       // FProperty.ElementSize             int32
		DWORD64 property_flags = 0;      // FProperty.PropertyFlags           uint64
		DWORD64 property_offset = 0;     // FProperty.Offset_Internal         int32
	};
	Offsets g_off;

	DWORD64 OffsetOf(const char* name)
	{
		return GetAddress(static_cast<const void*>(nullptr), std::string(name));
	}

	void RequireSymbols()
	{
		g_off.object_class = OffsetOf("UObjectBase.ClassPrivate");
		g_off.object_name = OffsetOf("UObjectBase.NamePrivate");
		g_off.struct_children = OffsetOf("UStruct.Children");
		g_off.struct_properties = OffsetOf("UStruct.ChildProperties");
		g_off.ufield_next = OffsetOf("UField.Next");
		g_off.ffield_next = OffsetOf("FField.Next");
		g_off.ffield_name = OffsetOf("FField.NamePrivate");
		g_off.field_class = OffsetOf("FField.ClassPrivate");
		g_off.field_class_name = OffsetOf("FFieldClass.Name");
		g_off.function_parms_size = OffsetOf("UFunction.ParmsSize");
		g_off.bool_mask = OffsetOf("FBoolProperty.FieldMask");
		g_off.bool_byte_offset = OffsetOf("FBoolProperty.ByteOffset");
		g_off.property_size = OffsetOf("FProperty.ElementSize");
		g_off.property_flags = OffsetOf("FProperty.PropertyFlags");
		g_off.property_offset = OffsetOf("FProperty.Offset_Internal");

		// Used later through the API headers.
		const char* fields[] = {
			"APrimalCharacter.Buffs",
			"AShooterPlayerController.LastChatMessageTime",
			"UWorld.PlayerControllerList",
			"AController.PlayerState",
			"AShooterPlayerState.MyTribeData",
			"FTribeData.TribeID",
			"FTribeData.MembersPlayerDataID",
			"FTribeData.TribeName",
			"APlayerState.PlayerNamePrivate",
		};
		for (const char* field : fields)
			(void)OffsetOf(field);

		const char* functions[] = {
			kHookProcessEvent,
			kFnGetPathName,
			"Global.GetObjectsOfClass(UClass*,TArray<UObject*,TSizedDefaultAllocator<32>>&,bool,EObjectFlags,EInternalObjectFlags)",
			"AShooterPlayerController.ServerSendChatMessage_Implementation(FString&,EChatSendMode::Type,int)",
			"AShooterPlayerController.BaseGetPlayerCharacter()",
			"AShooterPlayerController.GetUniqueNetIdAsString()",
			"AShooterPlayerController.GetPlayerCharacterName()",
			"AShooterPlayerController.GetLinkedPlayerID()",
			"AShooterPlayerState.IsInTribe()",
			"AShooterGameMode.GetMapName()",
		};
		for (const char* function : functions)
			(void)GetAddress(std::string(function));
	}

	template <typename T>
	T& At(const void* base, DWORD64 offset)
	{
		return *reinterpret_cast<T*>(reinterpret_cast<std::uintptr_t>(base) + offset);
	}

	std::string NameAt(const void* base, DWORD64 offset)
	{
		return At<FName>(base, offset).ToString().ToStringUTF8();
	}

	std::string ObjectName(const void* object)
	{
		return object != nullptr ? NameAt(object, g_off.object_name) : std::string("None");
	}

	std::string ObjectPath(UObject* object)
	{
		if (object == nullptr)
			return "None";
		FString path;
		NativeCall<FString*, FString*, const UObject*>(object, kFnGetPathName, &path, nullptr);
		return path.ToStringUTF8();
	}

	const UClass* ClassOf(const void* object)
	{
		return At<UClass*>(object, g_off.object_class);
	}

	FString ToFString(const std::string& utf8)
	{
		return FString(AsaApi::Tools::Utf8Decode(utf8));
	}

	// ------------------------------------------------------------------------------------------
	// The mod, as found on this server
	// ------------------------------------------------------------------------------------------

	template <typename T>
	T* ResolveWeak(TWeakObjectPtr<T> ref) { return ref.Get(); }

	struct Binding
	{
		TWeakObjectPtr<UClass> buff_class;
		TWeakObjectPtr<UClass> singleton_class;
		TWeakObjectPtr<UFunction> fn[ShopUi::kFnCount];
		int has_mod_offset = -1;
		uint8_t has_mod_mask = 0;

		bool HasMod(UObject* buff) const
		{
			return has_mod_offset >= 0 && (At<uint8_t>(buff, has_mod_offset) & has_mod_mask) != 0;
		}
	};

	std::string PropertyKind(const void* field)
	{
		const auto* type = At<void*>(field, g_off.field_class);
		return type ? NameAt(type, g_off.field_class_name) : std::string{};
	}

	// Check the reflected scalar kind before copying arguments into a native parameter block.
	std::vector<ShopUi::Param> ListFields(UFunction* owner)
	{
		std::vector<ShopUi::Param> out;
		int guard = 0;
		for (void* field = At<void*>(owner, g_off.struct_properties); field != nullptr && guard < 4096;
			field = At<void*>(field, g_off.ffield_next), ++guard)
		{
			if ((At<std::uint64_t>(field, g_off.property_flags) & kPropertyFlagParm) == 0)
				continue;
			ShopUi::Param param;
			param.name = NameAt(field, g_off.ffield_name);
			param.offset = At<int>(field, g_off.property_offset);
			param.size = At<int>(field, g_off.property_size);
			const auto kind = PropertyKind(field);
			const bool supported = (kind == "StrProperty" && param.size == ShopUi::kStringSize) ||
				(kind == "IntProperty" && param.size == ShopUi::kIntSize) ||
				((kind == "ByteProperty" || kind == "EnumProperty") && param.size == ShopUi::kByteSize);
			const int buffer_size = At<uint16_t>(owner, g_off.function_parms_size);
			if (!supported || static_cast<FProperty*>(field)->ArrayDimField() != 1 || param.offset < 0 ||
			    param.offset > buffer_size || param.size > buffer_size - param.offset)
				param.size = -1;
			out.push_back(std::move(param));
		}
		return out;
	}

	std::unordered_map<std::string, UFunction*> ListFunctions(const UClass* the_class)
	{
		std::unordered_map<std::string, UFunction*> out;
		const UClass* function_class = UFunction::StaticClass();
		int guard = 0;
		for (void* field = At<void*>(the_class, g_off.struct_children); field != nullptr && guard < 8192;
			field = At<void*>(field, g_off.ufield_next), ++guard)
		{
			if (ClassOf(field) == function_class)
				out.emplace(ObjectName(field), static_cast<UFunction*>(field));
		}
		return out;
	}

	enum class BindResult { NotLoadedYet, Mismatch, Bound };

	// Looks for the mod's two classes among the loaded classes and checks every function this
	// plugin uses. Game thread only.
	BindResult TryBind(std::unique_ptr<Binding>& out, std::vector<std::string>& problems)
	{
		auto binding = std::make_unique<Binding>();

		TArray<UObject*> classes;
		Globals::GetObjectsOfClass(UClass::StaticClass(), classes, true, EObjectFlags::RF_ClassDefaultObject,
			EInternalObjectFlags::Garbage);
		for (UObject* object : classes)
		{
			if (object == nullptr)
				continue;
			const std::string name = ObjectName(object);
			const bool is_buff = name == kBuffClassName;
			if (!is_buff && name != kSingletonClassName)
				continue;
			if (ObjectPath(object).find(kModPath) == std::string::npos)
				continue;
			(is_buff ? binding->buff_class : binding->singleton_class) = GetWeakReference(static_cast<UClass*>(object));
		}
		auto* buff_class = binding->buff_class.Get();
		auto* singleton_class = binding->singleton_class.Get();
		if (!buff_class || !singleton_class)
			return BindResult::NotLoadedYet;

		const auto buff_functions = ListFunctions(buff_class);
		const auto singleton_functions = ListFunctions(singleton_class);
		for (const ShopUi::FunctionSpec& spec : ShopUi::FunctionSpecs())
		{
			const auto& functions = spec.owner == ShopUi::Owner::Buff ? buff_functions : singleton_functions;
			const auto found = functions.find(spec.name);
			const bool exists = found != functions.end();
			const std::string problem = ShopUi::SignatureProblem(spec, exists,
				exists ? ListFields(found->second) : std::vector<ShopUi::Param>());
			if (!problem.empty())
				problems.push_back(problem);
			else
				binding->fn[spec.id] = GetWeakReference(found->second);
		}

		if (auto* property = buff_class->FindPropertyByName(FName(kHasModProperty)); property &&
		    PropertyKind(property) == "BoolProperty" && property->ArrayDimField() == 1)
		{
			const int offset = property->Offset_InternalField() + At<uint8_t>(property, g_off.bool_byte_offset);
			const auto mask = At<uint8_t>(property, g_off.bool_mask);
			if (offset >= 0 && offset < buff_class->PropertiesSizeField() && mask != 0)
			{
				binding->has_mod_offset = offset;
				binding->has_mod_mask = mask;
			}
		}
		if (binding->has_mod_offset < 0)
			problems.push_back(std::string(kHasModProperty) + ": the buff has no compatible boolean property");

		if (!problems.empty())
			return BindResult::Mismatch;
		out = std::move(binding);
		return BindResult::Bound;
	}

	// ------------------------------------------------------------------------------------------
	// State. Game thread only, except g_binding, which the hook reads from any thread.
	// ------------------------------------------------------------------------------------------

	struct State
	{
		ShopUi::Settings settings;
		ShopUi::Commands commands;
		ShopUi::Catalog catalog;     // ids of ArkShop's items and kits, to tell a purchase's kind
		ShopUi::TradeTexts trade_texts;
		ShopUi::ArkShopDiscord discord;
		std::string shop_data;       // empty until both config files have been read
	};
	State g_state;

	std::shared_ptr<const Binding> g_binding; // game thread only
	std::atomic<DWORD> g_game_thread{ 0 };
	bool g_hook_installed = false;
	bool g_initialized = false;

	long long g_clock = 0;             // seconds since load, advanced by the timer
	long long g_next_bind = 5;
	int g_bind_tries_left = 0;
	bool g_shop_data_pushed = false;

	bool g_issuing = false;            // a command line is being issued for a player right now
	bool g_warned_unhandled = false;
	bool g_warned_permissions = false;
	ShopUi::ActionLimiter g_limiter;

	bool OnGameThread()
	{
		const DWORD game_thread = g_game_thread.load(std::memory_order_relaxed);
		return game_thread != 0 && game_thread == GetCurrentThreadId();
	}

	std::string PluginDir(const char* plugin)
	{
		return AsaApi::Tools::GetCurrentDir() + "/ArkApi/Plugins/" + plugin;
	}

	// ------------------------------------------------------------------------------------------
	// Config
	// ------------------------------------------------------------------------------------------

	nlohmann::json ReadJsonFile(const std::string& path)
	{
		std::ifstream file(path);
		if (!file.is_open())
			throw std::runtime_error("cannot open " + path);
		return nlohmann::json::parse(file, nullptr, true, true);
	}

	// Reads this plugin's config.json and ArkShop's. On any error nothing changes.
	bool LoadState(std::string& error)
	{
		try
		{
			State state;
			state.settings = ShopUi::ParseSettings(ReadJsonFile(PluginDir(PROJECT_NAME) + "/config.json"));
			const nlohmann::json arkshop = ReadJsonFile(PluginDir("ArkShop") + "/config.json");
			if (!arkshop.is_object())
				throw std::runtime_error("ArkShop's config.json must contain a JSON object");
			state.commands = ShopUi::ParseCommands(arkshop);
			state.catalog = ShopUi::ParseCatalog(arkshop);
			state.trade_texts = ShopUi::ParseTradeTexts(arkshop);
			state.discord = ShopUi::ParseArkShopDiscord(arkshop);
			state.shop_data = ShopUi::BuildShopData(arkshop, state.settings.ui_config);

			for (const std::string& warning : state.settings.warnings)
				Log::GetLog()->warn("Config: {}", warning);
			for (const std::string& warning : state.commands.warnings)
				Log::GetLog()->warn("{}", warning);
			for (const std::string& id : state.catalog.in_both)
				Log::GetLog()->warn("ArkShop config: \"{}\" is both a shop item and a kit; buying it from the "
					"window relies on which tab the click came from", id);

			g_state = std::move(state);
			g_warned_unhandled = false;
			return true;
		}
		catch (const std::exception& exception)
		{
			error = exception.what();
			return false;
		}
	}

	// ------------------------------------------------------------------------------------------
	// Calls on the mod's objects
	// ------------------------------------------------------------------------------------------

	struct StringParms { FString Value; };
	struct IntParms { int Value; };

	void Call(UObject* object, const Binding& binding, Fn fn)
	{
		if (auto* function = ResolveWeak(binding.fn[fn]))
			object->ProcessEvent(function, nullptr);
	}

	void CallString(UObject* object, const Binding& binding, Fn fn, const FString& value)
	{
		StringParms parms{ value };
		if (auto* function = ResolveWeak(binding.fn[fn]))
			object->ProcessEvent(function, &parms);
	}

	void CallInt(UObject* object, const Binding& binding, Fn fn, int value)
	{
		IntParms parms{ value };
		if (auto* function = ResolveWeak(binding.fn[fn]))
			object->ProcessEvent(function, &parms);
	}

	// ------------------------------------------------------------------------------------------
	// Players and their buffs
	// ------------------------------------------------------------------------------------------

	template <typename Visitor>
	void ForEachPlayer(Visitor&& visit)
	{
		UWorld* world = AsaApi::GetApiUtils().GetWorld();
		if (world == nullptr)
			return;
		for (TWeakObjectPtr<APlayerController> weak : world->PlayerControllerListField())
		{
			if (auto* controller = static_cast<AShooterPlayerController*>(weak.Get()))
				if (!visit(controller))
					return;
		}
	}

	UObject* BuffOf(AShooterPlayerController* controller, const Binding& binding)
	{
		AShooterCharacter* character = controller != nullptr ? controller->GetPlayerCharacter() : nullptr;
		if (character == nullptr)
			return nullptr;
		for (APrimalBuff* buff : character->BuffsField())
		{
			if (buff != nullptr && ClassOf(buff) == ResolveWeak(binding.buff_class))
				return reinterpret_cast<UObject*>(buff);
		}
		return nullptr;
	}

	// The player whose character carries this buff. Only compares addresses, so it is safe to ask
	// about a buff that has just been destroyed.
	AShooterPlayerController* ControllerOfBuff(const void* buff)
	{
		AShooterPlayerController* owner = nullptr;
		ForEachPlayer([&](AShooterPlayerController* controller)
		{
			AShooterCharacter* character = controller->GetPlayerCharacter();
			if (character == nullptr)
				return true;
			for (APrimalBuff* candidate : character->BuffsField())
			{
				if (static_cast<const void*>(candidate) == buff)
				{
					owner = controller;
					return false;
				}
			}
			return true;
		});
		return owner;
	}

	struct Player
	{
		AShooterPlayerController* controller = nullptr;
		UObject* buff = nullptr;
	};

	// The online player with this EOS id and their buff; empty when they are offline, have no
	// character right now, or the character has no buff.
	Player FindPlayer(const FString& eos_id, const Binding& binding)
	{
		Player player;
		player.controller = AsaApi::GetApiUtils().FindPlayerFromEOSID(eos_id);
		player.buff = BuffOf(player.controller, binding);
		return player;
	}

	AShooterPlayerState* StateOf(AShooterPlayerController* controller)
	{
		return static_cast<AShooterPlayerState*>(controller->PlayerStateField().Get());
	}

	struct TribeInfo
	{
		std::string name;
		int size = 1;
		int online = 1;
	};

	TribeInfo TribeOf(AShooterPlayerController* controller)
	{
		TribeInfo info;
		AShooterPlayerState* state = StateOf(controller);
		if (state == nullptr || !state->IsInTribe())
			return info;
		FTribeData& tribe = state->MyTribeDataField();
		const int tribe_id = tribe.TribeIDField();
		info.name = tribe.TribeNameField().ToStringUTF8();
		info.size = (std::max)(1, static_cast<int>(tribe.MembersPlayerDataIDField().Num()));
		info.online = 0;
		ForEachPlayer([&](AShooterPlayerController* other)
		{
			AShooterPlayerState* other_state = StateOf(other);
			if (other_state != nullptr && other_state->IsInTribe() && other_state->MyTribeDataField().TribeIDField() == tribe_id)
				++info.online;
			return true;
		});
		return info;
	}

	// The player's permission groups. Without the Permissions plugin the list is empty, so every
	// shop entry that asks for a group stays hidden.
	std::vector<std::string> GroupsOf(const FString& eos_id)
	{
		std::vector<std::string> groups;
		const PermissionsApi::Result permissions = PermissionsApi::Resolve();
		if (permissions.status != PermissionsApi::Status::Ready)
		{
			if (!g_warned_permissions)
			{
				g_warned_permissions = true;
				Log::GetLog()->warn("Permissions plugin {}: players are shown no permission-restricted shop entries",
					permissions.status == PermissionsApi::Status::NotLoaded ? "is not loaded" : "has no GetPlayerGroups export");
			}
			return groups;
		}
		const TArray<FString> list = permissions.get_player_groups(eos_id);
		for (const FString& group : list)
			groups.push_back(group.ToStringUTF8());
		return groups;
	}

	void SendPermissions(const Player& player, const Binding& binding)
	{
		const FString eos_id = AsaApi::GetApiUtils().GetEOSIDFromController(player.controller);
		const TribeInfo tribe = TribeOf(player.controller);
		CallString(player.buff, binding, ShopUi::kPermissionsReturn,
			ToFString(ShopUi::GroupsText(GroupsOf(eos_id), tribe.size, tribe.online)));
	}

	// ------------------------------------------------------------------------------------------
	// Shop data
	// ------------------------------------------------------------------------------------------

	UObject* FindSingleton(const Binding& binding)
	{
		TArray<UObject*> live;
		auto* singleton_class = ResolveWeak(binding.singleton_class);
		if (!singleton_class)
			return {};
		Globals::GetObjectsOfClass(singleton_class, live, false, EObjectFlags::RF_ClassDefaultObject,
			EInternalObjectFlags::Garbage);
		for (UObject* object : live)
			if (object != nullptr)
				return object;
		return nullptr;
	}

	void PushShopData(UObject* singleton, const Binding& binding)
	{
		if (!g_state.shop_data.empty())
			CallString(singleton, binding, ShopUi::kGetShopDataReturn, ToFString(g_state.shop_data));
	}

	void PushChunkSize(UObject* singleton, const Binding& binding)
	{
		if (!g_state.shop_data.empty())
			CallInt(singleton, binding, ShopUi::kGetChunkSizeReturn, g_state.settings.chunk_size);
	}

	// Gives the shop data to the mod and, when asked, has every player's client fetch it again.
	bool PushToMod(const Binding& binding, bool refresh_players)
	{
		if (g_state.shop_data.empty())
			return false;
		UObject* singleton = FindSingleton(binding);
		if (singleton == nullptr)
			return false;
		PushShopData(singleton, binding);
		PushChunkSize(singleton, binding);
		g_shop_data_pushed = true;
		if (refresh_players)
		{
			ForEachPlayer([&](AShooterPlayerController* controller)
			{
				if (UObject* buff = BuffOf(controller, binding))
					Call(buff, binding, ShopUi::kForceUpdateShopData);
				return true;
			});
		}
		return true;
	}

	// ------------------------------------------------------------------------------------------
	// Cross-map trade: the list of players on other maps and offline, read on a worker thread
	// ------------------------------------------------------------------------------------------

	struct CrossCache
	{
		std::vector<ShopUi::TradePlayer> players;   // what was offered: online elsewhere, then offline
		std::unordered_map<std::string, std::string> names;   // id -> name, for the trade itself
		long long refreshed_at = -1000000;          // g_clock of the last finished refresh
	};
	CrossCache g_cross;

	std::unique_ptr<ShopDb::DbWorker> g_worker;
	ShopUi::CrossTradeSettings g_worker_cross;       // settings owned by the running worker
	ShopDb::GameQueue g_from_worker;                // results back to the game thread, drained by the timer
	bool g_refresh_in_flight = false;
	std::vector<std::string> g_waiting_for_list;    // EOS ids that opened the trade tab during a refresh
	std::string g_last_db_error;
	bool g_warned_arkshop_exports = false;
	std::string g_directory_server;
	std::string g_directory_session;
	std::string g_directory_error;
	std::vector<ShopUi::TradePlayer> g_observed_directory;
	std::vector<ShopUi::TradePlayer> g_published_directory;
	bool g_publish_in_flight = false;
	long long g_directory_published_at = -1;
	long long g_next_directory_attempt = 0;

	std::string LaunchServerKey()
	{
		std::string key;
		int argc = 0;
		if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc))
		{
			const std::wstring prefix = L"-serverkey=";
			for (int i = 0; i < argc && key.empty(); ++i)
			{
				std::wstring arg = argv[i], lower = arg;
				for (wchar_t& c : lower) c = static_cast<wchar_t>(std::towlower(c));
				if (lower.rfind(prefix, 0) == 0 && arg.size() > prefix.size())
					key = FString(arg.substr(prefix.size()).c_str()).ToStringUTF8();
			}
			LocalFree(argv);
		}
		return key;
	}

	std::string NewDirectorySession()
	{
		std::random_device random;
		const char* hex = "0123456789abcdef";
		std::string session;
		for (int i = 0; i < 16; ++i)
		{
			const unsigned int value = random() & 255;
			session += hex[value >> 4];
			session += hex[value & 15];
		}
		return session;
	}

	void SendTradePlayers(AShooterPlayerController* controller, UObject* buff, const Binding& binding, bool may_refresh);

	void StopWorker()
	{
		if (g_worker)
		{
			if (!g_directory_session.empty())
			{
				const auto cross = g_worker_cross;
				const std::string server = g_directory_server, session = g_directory_session;
				g_worker->Post([cross, server, session](ShopDb::Db& db)
				{
					if (!ShopUi::ReleaseDirectory(db, cross, server, session))
						Log::GetLog()->warn("BuiltIn directory could not mark this session offline: {}", db.LastError());
				});
			}
			g_worker->Stop();   // waits for a running query (at most the 5 s timeouts)
			g_worker.reset();
		}
		g_from_worker.Clear();
		g_refresh_in_flight = false;
		g_waiting_for_list.clear();
		g_directory_server.clear();
		g_directory_session.clear();
		g_directory_error.clear();
		g_observed_directory.clear();
		g_published_directory.clear();
		g_publish_in_flight = false;
		g_directory_published_at = -1;
		g_next_directory_attempt = 0;
	}

	// Starts, restarts or stops the worker to match the settings. Game thread.
	void ApplyCrossSettings()
	{
		const ShopUi::CrossTradeSettings& cross = g_state.settings.cross;
		// Drain the old source and discard its results before publishing/querying a different source.
		StopWorker();
		g_cross = CrossCache();
		g_last_db_error.clear();
		if (!cross.enabled)
		{
			Log::GetLog()->info("Cross-map trade off");
			return;
		}
		if (cross.directory_source == ShopUi::DirectorySource::BuiltIn)
		{
			g_directory_server = cross.server_key.empty() ? LaunchServerKey() : cross.server_key;
			if (!ShopUi::IsDirectoryServerKey(g_directory_server))
			{
				g_directory_error = "set a unique BuiltIn.ServerKey or -ServerKey= (1 to 128 bytes, no control characters)";
				Log::GetLog()->error("BuiltIn directory inactive: {}", g_directory_error);
				return;
			}
			g_directory_session = NewDirectorySession();
		}
		ShopDb::DbConfig config;
		config.host = cross.db.host;
		config.port = static_cast<unsigned int>(cross.db.port);
		config.user = cross.db.user;
		config.password = cross.db.password;
		config.ssl = cross.db.ssl;
		// No default database: every table is named with its database.
		g_worker = std::make_unique<ShopDb::DbWorker>(config);
		g_worker->Start();
		g_worker_cross = cross;
		Log::GetLog()->info("Cross-map trade on: directory {}, {}@{}:{}, offline players {}",
			ShopUi::DirectorySourceName(cross.directory_source), cross.db.user, cross.db.host, cross.db.port,
			cross.include_offline ? "within " + std::to_string(cross.offline_days) + " days" : std::string("off"));
	}

	// Observe once per second on the game thread; only changes and heartbeats create database jobs.
	void TrackDirectory()
	{
		const auto& cross = g_state.settings.cross;
		if (!g_worker || cross.directory_source != ShopUi::DirectorySource::BuiltIn
			|| AsaApi::GetApiUtils().GetWorld() == nullptr)
			return;
		std::vector<ShopUi::TradePlayer> players;
		std::unordered_set<std::string> seen;
		ForEachPlayer([&](AShooterPlayerController* controller)
		{
			const std::string id = ShopUi::Lower(AsaApi::GetApiUtils().GetEOSIDFromController(controller).ToStringUTF8());
			if (!ShopUi::IsEosId(id) || !seen.insert(id).second) return true;
			if (controller->GetPlayerCharacter() == nullptr)
			{
				// Keep a known player's metadata during respawn; never invent a character for a new login.
				for (const auto& previous : g_observed_directory)
					if (previous.id == id) { players.push_back(previous); break; }
				return true;
			}
			ShopUi::TradePlayer player;
			player.id = id;
			player.name = AsaApi::GetApiUtils().GetCharacterName(controller).ToStringUTF8();
			if (player.name.empty()) return true;
			if (auto* state = StateOf(controller); state != nullptr && state->IsInTribe())
				player.tribe = state->MyTribeDataField().TribeNameField().ToStringUTF8();
			player.player_id = std::to_string(controller->GetLinkedPlayerID());
			players.push_back(std::move(player));
			return true;
		});
		ShopUi::SortDirectoryPlayers(players);
		g_observed_directory = players;
		if (g_publish_in_flight || g_clock < g_next_directory_attempt) return;
		if (g_directory_published_at >= 0 && g_clock - g_directory_published_at < cross.heartbeat_seconds
			&& ShopUi::SameDirectoryPlayers(players, g_published_directory)) return;
		g_publish_in_flight = true;
		g_next_directory_attempt = g_clock + 5;
		const std::string server = g_directory_server, session = g_directory_session;
		const bool first = g_directory_published_at < 0;
		g_worker->Post([cross, server, session, players = std::move(players), first](ShopDb::Db& db) mutable
		{
			std::string error;
			try { error = ShopUi::PublishDirectory(db, cross, server, session, players, first); }
			catch (const std::exception& exception) { db.RollbackTransaction(); error = exception.what(); }
			catch (...) { db.RollbackTransaction(); error = "unknown directory write error"; }
			g_from_worker.Post([players = std::move(players), error]() mutable
			{
				g_publish_in_flight = false;
				if (error.empty())
				{
					if (!g_directory_error.empty()) Log::GetLog()->info("BuiltIn directory writes recovered");
					g_directory_error.clear();
					g_published_directory = std::move(players);
					g_directory_published_at = g_clock;
				}
				else
				{
					if (error != g_directory_error) Log::GetLog()->error("BuiltIn directory not updated: {}", error);
					g_directory_error = error;
				}
			});
		});
	}

	std::vector<ShopUi::TradePlayer> RowsToPlayers(const std::vector<ShopDb::DbRow>& rows)
	{
		std::vector<ShopUi::TradePlayer> out;
		out.reserve(rows.size());
		for (const ShopDb::DbRow& row : rows)
		{
			if (row.size() < 4 || !row[0])
				continue;
			ShopUi::TradePlayer player;
			player.id = *row[0];
			player.name = row[1].value_or("");
			player.tribe = row[2].value_or("");
			player.player_id = row[3].value_or("");
			out.push_back(std::move(player));
		}
		return out;
	}

	// Game thread: a refresh finished (with or without an error).
	void OnCrossRefreshed(std::vector<ShopUi::TradePlayer> players, const std::string& error)
	{
		g_refresh_in_flight = false;
		g_cross.refreshed_at = g_clock;
		if (!error.empty())
		{
			// The previous list stays in use until a refresh succeeds.
			if (error != g_last_db_error)
				Log::GetLog()->error("Cross-map trade list not refreshed: {}", error);
			g_last_db_error = error;
		}
		else
		{
			if (!g_last_db_error.empty())
				Log::GetLog()->info("Cross-map trade list refreshed again ({} players)", players.size());
			g_last_db_error.clear();
			g_cross.names.clear();
			for (const ShopUi::TradePlayer& player : players)
				g_cross.names.emplace(player.id, player.name);
			g_cross.players = std::move(players);
		}

		// Everyone who opened the trade tab meanwhile gets the new list.
		std::vector<std::string> waiting;
		waiting.swap(g_waiting_for_list);
		const auto binding = g_binding;
		if (binding == nullptr)
			return;
		for (const std::string& eos_id : waiting)
		{
			const Player player = FindPlayer(ToFString(eos_id), *binding);
			if (player.buff != nullptr)
				SendTradePlayers(player.controller, player.buff, *binding, false);
		}
	}

	// Queues one refresh of the cross-map list unless one is running. Game thread.
	void RequestCrossRefresh()
	{
		if (!g_worker || g_refresh_in_flight)
			return;
		g_refresh_in_flight = true;
		const ShopUi::CrossTradeSettings cross = g_state.settings.cross;
		g_worker->Post([cross](ShopDb::Db& db)
		{
			std::vector<ShopUi::TradePlayer> result;
			std::string error;
			const auto online = db.Query(ShopUi::OnlinePlayersSql(cross));
			if (!online)
				error = "online players: " + db.LastError();
			std::vector<ShopUi::TradePlayer> online_players;
			std::vector<ShopUi::TradePlayer> offline_players;
			if (error.empty())
			{
				online_players = RowsToPlayers(*online);
				if (cross.include_offline)
				{
					// Enough rows that the list can still be filled after removing the online ones.
					const int limit = cross.max_entries + static_cast<int>(online_players.size());
					const auto offline = db.Query(ShopUi::OfflinePlayersSql(cross, limit));
					if (!offline)
						error = "offline players: " + db.LastError();
					else
						offline_players = RowsToPlayers(*offline);
				}
			}
			if (error.empty())
			{
				std::vector<std::string> ids;
				for (const auto* list : { &online_players, &offline_players })
					for (const ShopUi::TradePlayer& player : *list)
						ids.push_back(ShopUi::Lower(player.id));
				std::unordered_set<std::string> with_row;
				const std::string sql = ShopUi::ShopRowsSql(cross, ids);
				if (!sql.empty())
				{
					const auto rows = db.Query(sql);
					if (!rows)
						error = "ArkShop players: " + db.LastError();
					else
						for (const ShopDb::DbRow& row : *rows)
							if (!row.empty() && row[0])
								with_row.insert(ShopUi::Lower(*row[0]));
				}
				if (error.empty())
					result = ShopUi::BuildCrossList(std::move(online_players), offline_players, with_row);
			}
			g_from_worker.Post([result = std::move(result), error]() mutable
			{
				OnCrossRefreshed(std::move(result), error);
			});
		});
	}

	// The cluster key of this server for the trade log: -ServerKey= from the launch line, otherwise the
	// map name (as ArkShop names it in its log).
	std::string ServerName()
	{
		static std::string name;
		if (!name.empty())
			return name;
		name = LaunchServerKey();
		if (name.empty())
		{
			if (AShooterGameMode* mode = AsaApi::GetApiUtils().GetShooterGameMode())
			{
				FString map;
				mode->GetMapName(&map);
				name = map.ToStringUTF8();
			}
		}
		return name;
	}

	void Tell(AShooterPlayerController* controller, const std::string& text)
	{
		if (text.empty())
			return;
		const FString message = ToFString(text);
		AsaApi::GetApiUtils().SendChatMessage(controller, ToFString(g_state.trade_texts.sender), L"{}", *message);
	}

	void PostTradeToDiscord(const std::string& log_line)
	{
		const ShopUi::ArkShopDiscord& discord = g_state.discord;
		if (!g_state.settings.cross.post_to_discord || !discord.enabled || discord.url.empty())
			return;
		API::Requests::Get().CreatePostRequest(discord.url,
			[](bool, std::string, std::unordered_map<std::string, std::string>) {},
			ShopUi::DiscordBody(log_line, discord.sender_name), std::string("application/json"));
	}

	// A trade to a player who is not on this map. Same checks and order as ArkShop's /trade: the sender
	// must have a shop row, no trade to oneself, the receiver must have a shop row (here: refused
	// rather than created, because ArkShop's function for that is not exported, and adding points to a
	// missing row would report success and lose them), enough points, spend first, then add, and give
	// the points back if adding fails. Game thread.
	void CrossTrade(AShooterPlayerController* controller, const std::string& receiver_text, int amount)
	{
		const ShopUi::TradeTexts& texts = g_state.trade_texts;
		const ArkShopApi::Api shop = ArkShopApi::Resolve();
		if (!shop.Ready())
		{
			if (!g_warned_arkshop_exports)
			{
				g_warned_arkshop_exports = true;
				Log::GetLog()->error("Cross-map trade refused: {}", shop.problem);
			}
			Tell(controller, g_state.settings.cross.trade_failed_message);
			return;
		}

		const FString sender = AsaApi::GetApiUtils().GetEOSIDFromController(controller);
		const std::string sender_id = ShopUi::Lower(sender.ToStringUTF8());
		const std::string receiver_id = ShopUi::Lower(receiver_text);
		if (!shop.is_player_exists(sender))
			return;   // as /trade: a player without a shop row gets no answer

		const auto offered = g_cross.names.find(receiver_id);
		switch (ShopUi::CheckCrossTrade(sender_id, receiver_id, amount, offered != g_cross.names.end()))
		{
		case ShopUi::CrossTradeCheck::Ok:
			break;
		case ShopUi::CrossTradeCheck::BadAmount:
			return;
		case ShopUi::CrossTradeCheck::Self:
			Tell(controller, texts.cant_give_points);
			return;
		case ShopUi::CrossTradeCheck::UnknownReceiver:
			Tell(controller, texts.no_player);
			return;
		}

		const FString receiver = ToFString(receiver_id);
		const std::string& receiver_name = offered->second;
		if (!shop.is_player_exists(receiver))
		{
			Log::GetLog()->warn("Cross-map trade refused: {} has no ArkShop row (any more)", receiver_id);
			Tell(controller, texts.no_player);
			return;
		}
		if (shop.get_points(sender) < amount)
		{
			Tell(controller, texts.no_points);
			return;
		}
		if (!shop.spend_points(amount, sender))
		{
			Log::GetLog()->error("Cross-map trade: taking {} points from {} failed; nothing moved", amount, sender_id);
			Tell(controller, g_state.settings.cross.trade_failed_message);
			return;
		}
		if (!shop.add_points(amount, receiver))
		{
			// ArkShop's RefundPoints gives the points back without its "You have received points" message.
			// An ArkShop without that export falls back to AddPoints, which sends it.
			const bool refunded = shop.refund_points != nullptr ? shop.refund_points(amount, sender)
				: shop.add_points(amount, sender);
			Log::GetLog()->error("Cross-map trade: adding {} points to {} failed; {} {}", amount, receiver_id,
				refunded ? "refunded to" : "REFUND FAILED for", sender_id);
			Tell(controller, ShopUi::FormatText(refunded ? texts.trade_refunded : texts.trade_refund_failed,
				{ std::to_string(amount), receiver_name }));
			return;
		}

		Tell(controller, ShopUi::FormatText(texts.sent_points, { std::to_string(amount), receiver_name }));
		const std::string line = ShopUi::TradeLogLine(ServerName(), AsaApi::IApiUtils::GetSteamName(controller).ToStringUTF8(),
			sender_id, receiver_name, receiver_id, amount);
		Log::GetLog()->info("{}", line);
		PostTradeToDiscord(line);
	}

	// The trade tab's list: everyone else on this map with a character, then (with cross-map trade on)
	// the cached players on other maps and offline. When the cache is older than RefreshSeconds a
	// refresh is queued and the player is sent the list again once it is in.
	void SendTradePlayers(AShooterPlayerController* controller, UObject* buff, const Binding& binding, bool may_refresh)
	{
		const ShopUi::Settings& settings = g_state.settings;
		std::vector<ShopUi::TradePlayer> same_map;
		const std::string self = AsaApi::GetApiUtils().GetEOSIDFromController(controller).ToStringUTF8();
		if (settings.enable_trade)
		{
			ForEachPlayer([&](AShooterPlayerController* other)
			{
				if (other == controller || other->GetPlayerCharacter() == nullptr)
					return true;
				ShopUi::TradePlayer entry;
				entry.id = AsaApi::GetApiUtils().GetEOSIDFromController(other).ToStringUTF8();
				if (entry.id.empty())
					return true;
				entry.name = AsaApi::GetApiUtils().GetCharacterName(other).ToStringUTF8();
				entry.tribe = TribeOf(other).name;
				entry.player_id = std::to_string(other->GetLinkedPlayerID());
				same_map.push_back(std::move(entry));
				return true;
			});

			if (settings.cross.enabled && may_refresh && g_worker
				&& g_clock - g_cross.refreshed_at >= settings.cross.refresh_seconds)
			{
				if (std::find(g_waiting_for_list.begin(), g_waiting_for_list.end(), self) == g_waiting_for_list.end())
					g_waiting_for_list.push_back(self);
				RequestCrossRefresh();
			}
		}
		static const std::vector<ShopUi::TradePlayer> kNone;
		const std::vector<ShopUi::TradePlayer>& cross = settings.enable_trade && settings.cross.enabled ? g_cross.players : kNone;
		const std::vector<ShopUi::TradePlayer> list = ShopUi::MergeTradeList(same_map, cross, self,
			settings.cross.max_entries, settings.cross.max_list_chars, settings.cross.offline_marker);
		CallString(buff, binding, ShopUi::kRefreshTradePlayersReturn, ToFString(ShopUi::TradePlayersJson(list)));
	}

	// ------------------------------------------------------------------------------------------
	// Issuing a player's command
	// ------------------------------------------------------------------------------------------

	// Hands the line to the server's chat handling as if the player had typed it. The player's own
	// chat spacing is left as it was: a click in the shop neither blocks their next chat line nor
	// is blocked by their last one.
	void IssueCommand(AShooterPlayerController* controller, const std::string& line)
	{
		if (g_state.settings.log_actions)
			Log::GetLog()->info("Action: {}", line);

		FString message = ToFString(line);
		const long double last_chat = controller->LastChatMessageTimeField();
		controller->LastChatMessageTimeField() = 0;
		g_issuing = true;
		controller->ServerSendChatMessage_Implementation(&message, EChatSendMode::GlobalChat, 0);
		g_issuing = false;
		controller->LastChatMessageTimeField() = last_chat;
	}

	// Runs for every chat line after the chat commands were tried. A line this plugin issued that
	// no chat command took (ArkShop is not running, or its command words changed without a reload)
	// must not go out as chat.
	bool OnChatMessage(AShooterPlayerController*, FString* message, int, int, bool, bool command_executed)
	{
		if (!g_issuing || command_executed)
			return false;
		if (!g_warned_unhandled)
		{
			g_warned_unhandled = true;
			Log::GetLog()->warn("No chat command took \"{}\". Is ArkShop running? Shop actions do nothing until it is.",
				message != nullptr ? message->ToStringUTF8() : std::string());
		}
		return true;
	}

	// ------------------------------------------------------------------------------------------
	// The hook
	// ------------------------------------------------------------------------------------------

	struct Incoming
	{
		int fn = -1;
		std::uint8_t type = 0;
		std::string text;
		int number = 0;
	};

	Incoming ReadIncoming(int fn, const void* parms)
	{
		Incoming incoming;
		incoming.fn = fn;
		if (parms == nullptr)
			return incoming;
		switch (fn)
		{
		case ShopUi::kOnPurchaseTry:
			incoming.type = At<std::uint8_t>(parms, 0);
			incoming.text = At<FString>(parms, 8).ToStringUTF8();
			incoming.number = At<int>(parms, 24);
			break;
		case ShopUi::kOnRedeemKitTry:
			incoming.text = At<FString>(parms, 0).ToStringUTF8();
			break;
		case ShopUi::kOnSellTry:
		case ShopUi::kOnTradeTry:
			incoming.text = At<FString>(parms, 0).ToStringUTF8();
			incoming.number = At<int>(parms, 16);
			break;
		default:
			break;
		}
		return incoming;
	}

	void HandleSingleton(UObject* singleton, const Binding& binding, int fn)
	{
		if (fn == ShopUi::kGetShopData)
			PushShopData(singleton, binding);
		else if (fn == ShopUi::kGetChunkSize)
			PushChunkSize(singleton, binding);
	}

	void HandleBuff(UObject* buff, const Binding& binding, const Incoming& incoming)
	{
		Player player;
		player.controller = ControllerOfBuff(buff);
		player.buff = buff;
		if (player.controller == nullptr)
			return;

		const ShopUi::Commands& commands = g_state.commands;
		std::optional<std::string> line;
		switch (incoming.fn)
		{
		case ShopUi::kGetPermissions:
			SendPermissions(player, binding);
			return;
		case ShopUi::kRefreshTradePlayers:
			SendTradePlayers(player.controller, player.buff, binding, true);
			return;
		case ShopUi::kOpenUI:
			line = ShopUi::BareLine(commands.shop);
			break;
		case ShopUi::kGetPoints:
			line = ShopUi::BareLine(commands.points);
			break;
		case ShopUi::kGetKitsStash:
			line = ShopUi::BareLine(commands.kit);
			break;
		case ShopUi::kOnPurchaseTry:
			line = ShopUi::PurchaseLine(commands, g_state.catalog, incoming.type, incoming.text, incoming.number);
			break;
		case ShopUi::kOnRedeemKitTry:
			line = ShopUi::RedeemLine(commands, incoming.text);
			break;
		case ShopUi::kOnSellTry:
			line = ShopUi::SellLine(commands, incoming.text, incoming.number);
			break;
		case ShopUi::kOnTradeTry:
			// A receiver on this map goes through ArkShop's /trade; anyone else (cross-map trade on)
			// is handled here.
			if (g_state.settings.enable_trade && g_state.settings.cross.enabled && ShopUi::IsSafeWord(incoming.text)
				&& AsaApi::GetApiUtils().FindPlayerFromEOSID(ToFString(incoming.text)) == nullptr)
			{
				const std::uint64_t key = static_cast<std::uint64_t>(player.controller->GetLinkedPlayerID()) * ShopUi::kFnCount
					+ static_cast<std::uint64_t>(incoming.fn);
				if (g_limiter.Allow(key, GetTickCount64(), g_state.settings.min_action_interval_ms))
				{
					if (g_state.settings.log_actions)
						Log::GetLog()->info("Action: cross-map trade {} {}", incoming.text, incoming.number);
					CrossTrade(player.controller, incoming.text, incoming.number);
				}
				return;
			}
			line = ShopUi::TradeLine(commands, g_state.settings, incoming.text, incoming.number);
			break;
		default:
			return;
		}
		if (!line)
			return;
		// One clock per player and kind of action, so a buy does not hold back the refresh after it.
		const std::uint64_t limiter_key = static_cast<std::uint64_t>(player.controller->GetLinkedPlayerID()) * ShopUi::kFnCount
			+ static_cast<std::uint64_t>(incoming.fn);
		if (!g_limiter.Allow(limiter_key, GetTickCount64(), g_state.settings.min_action_interval_ms))
			return;
		IssueCommand(player.controller, *line);
	}

	std::shared_ptr<const Binding> ReadyBinding();

	DECLARE_HOOK(UObject_ProcessEvent, void, UObject*, UFunction*, void*);

	// Leave off-thread calls and events outside the mod's two classes to the engine.
	void Hook_UObject_ProcessEvent(UObject* _this, UFunction* function, void* parms)
	{
		const auto binding = ReadyBinding();
		if (binding == nullptr || _this == nullptr || function == nullptr)
		{
			UObject_ProcessEvent_original(_this, function, parms);
			return;
		}

		const UClass* object_class = ClassOf(_this);
		int first = 0;
		int last = -1;
		if (object_class == ResolveWeak(binding->buff_class))
		{
			first = ShopUi::kOpenUI;
			last = ShopUi::kOnTradeTry;
		}
		else if (object_class == ResolveWeak(binding->singleton_class))
		{
			first = ShopUi::kGetShopData;
			last = ShopUi::kGetChunkSize;
		}

		int fn = -1;
		for (int i = first; i <= last; ++i)
		{
			if (ResolveWeak(binding->fn[i]) == function)
			{
				fn = i;
				break;
			}
		}
		if (fn < 0)
		{
			UObject_ProcessEvent_original(_this, function, parms);
			return;
		}

		// The values are copied first; the mod's own handling of the call then runs as usual.
		Incoming incoming;
		bool readable = true;
		try
		{
			incoming = ReadIncoming(fn, parms);
		}
		catch (...)
		{
			readable = false;
		}

		UObject_ProcessEvent_original(_this, function, parms);

		if (!readable)
			return;
		try
		{
			if (object_class == ResolveWeak(binding->singleton_class))
				HandleSingleton(_this, *binding, fn);
			else
				HandleBuff(_this, *binding, incoming);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("Handling {} failed: {}", ShopUi::FunctionSpecs()[fn].name, exception.what());
		}
		catch (...)
		{
			Log::GetLog()->error("Handling {} failed", ShopUi::FunctionSpecs()[fn].name);
		}
	}

	// ------------------------------------------------------------------------------------------
	// Timer (game thread, once per second)
	// ------------------------------------------------------------------------------------------

	void OnTimer()
	{
		try
		{
			if (g_game_thread.load(std::memory_order_relaxed) == 0)
				g_game_thread.store(GetCurrentThreadId());
			++g_clock;
			g_from_worker.Drain();
			TrackDirectory();

			auto binding = g_binding;
			if (binding && (!ResolveWeak(binding->singleton_class) || !ResolveWeak(binding->buff_class) ||
			    std::any_of(std::begin(binding->fn), std::end(binding->fn), [](const auto& fn) { return !ResolveWeak(fn); })))
			{
				g_binding.reset();
				binding.reset();
				g_shop_data_pushed = false;
				g_bind_tries_left = 24;
				g_next_bind = g_clock;
			}
			if (binding == nullptr)
			{
				if (g_bind_tries_left <= 0 || g_clock < g_next_bind)
					return;
				g_next_bind = g_clock + 5;
				if (AsaApi::GetApiUtils().GetWorld() == nullptr)
					return;

				std::unique_ptr<Binding> found;
				std::vector<std::string> problems;
				switch (TryBind(found, problems))
				{
				case BindResult::NotLoadedYet:
					if (--g_bind_tries_left == 0)
						Log::GetLog()->warn("The shop UI mod's classes were not found; is the mod installed? "
							"{} looks again.", kReloadCommand);
					return;
				case BindResult::Mismatch:
					g_bind_tries_left = 0;
					Log::GetLog()->error("The shop UI mod does not match what this plugin was built for; the plugin stays off:");
					for (const std::string& problem : problems)
						Log::GetLog()->error("  {}", problem);
					return;
				case BindResult::Bound:
					g_bind_tries_left = 0;
					g_binding = std::move(found);
					Log::GetLog()->info("Shop UI mod found");
					binding = g_binding;
					break;
				}
			}

			// The singleton appears shortly after the map has loaded; it gets the shop data once.
			if (!g_shop_data_pushed && PushToMod(*binding, false))
				Log::GetLog()->info("Shop data given to the mod ({} characters)", g_state.shop_data.size());
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("Timer: {}", exception.what());
		}
	}

	// ------------------------------------------------------------------------------------------
	// Reload and commands (RCON and admin console)
	// ------------------------------------------------------------------------------------------

	// Re-reads both config files and gives the result to the mod and to every player's client.
	bool ReloadAll(std::string& report)
	{
		std::string error;
		if (!LoadState(error))
		{
			Log::GetLog()->error("Config reload failed, old settings kept: {}", error);
			report = "reload failed, old settings kept: " + error;
			return false;
		}
		ApplyCrossSettings();
		const auto binding = g_binding;
		if (binding == nullptr)
		{
			// Look for the mod again, in case it was not there the first time.
			g_bind_tries_left = 24;
			g_next_bind = g_clock + 1;
			report = "config reloaded; the shop UI mod has not been found (yet)";
			return true;
		}
		g_shop_data_pushed = false;
		const bool pushed = PushToMod(*binding, true);
		report = pushed ? "config reloaded, shop data sent (" + std::to_string(g_state.shop_data.size()) + " characters)"
			: "config reloaded; the mod's shop object does not exist yet, the data follows when it does";
		return true;
	}

	std::string StatusText()
	{
		const auto binding = g_binding;
		int players = 0;
		int with_buff = 0;
		int with_mod = 0;
		ForEachPlayer([&](AShooterPlayerController* controller)
		{
			++players;
			if (binding != nullptr)
			{
				if (UObject* buff = BuffOf(controller, *binding))
				{
					++with_buff;
					if (binding->HasMod(buff))
						++with_mod;
				}
			}
			return true;
		});
		const ShopUi::Commands& commands = g_state.commands;
		return std::string(PROJECT_NAME ": hook ") + (g_hook_installed ? "installed" : "NOT installed")
			+ ", mod " + (binding != nullptr ? "found" : "not found")
			+ ", shop data " + std::to_string(g_state.shop_data.size()) + " characters "
			+ (g_shop_data_pushed ? "(sent)" : "(not sent)")
			+ ", chunk size " + std::to_string(g_state.settings.chunk_size)
			+ "\nplayers " + std::to_string(players) + ", with buff " + std::to_string(with_buff)
			+ ", buff reports the mod " + std::to_string(with_mod)
			+ "\ncross-map trade: " + (!g_state.settings.cross.enabled ? std::string("off")
				: std::to_string(g_cross.players.size()) + " players cached"
					+ (g_cross.refreshed_at < 0 ? std::string(", not refreshed yet") : ", refreshed " + std::to_string(g_clock - g_cross.refreshed_at) + " s ago")
					+ (g_last_db_error.empty() ? std::string() : ", last error: " + g_last_db_error))
			+ ", directory " + ShopUi::DirectorySourceName(g_state.settings.cross.directory_source)
			+ (g_state.settings.cross.enabled && g_state.settings.cross.directory_source == ShopUi::DirectorySource::BuiltIn
				? "\nBuiltIn tracking: server " + g_directory_server
					+ (g_directory_published_at < 0 ? ", not published yet" : ", last published " + std::to_string(g_clock - g_directory_published_at) + " s ago")
					+ ", " + std::to_string(g_published_directory.size()) + " online players"
					+ (g_directory_error.empty() ? std::string() : ", last error: " + g_directory_error)
				: std::string())
			+ "\ncommands: " + commands.shop + " " + commands.points + " " + commands.kit + " " + commands.buy_kit + " "
			+ commands.buy + " " + commands.sell + " " + commands.trade;
	}

	std::string Run(const FString* command_line)
	{
		std::string line = command_line != nullptr ? command_line->ToStringUTF8() : std::string();
		const std::size_t space = line.find_first_of(" \t");
		if (space != std::string::npos)
			line.resize(space);
		try
		{
			if (_stricmp(line.c_str(), kReloadCommand) == 0)
			{
				std::string report;
				ReloadAll(report);
				return std::string(PROJECT_NAME ": ") + report;
			}
			if (_stricmp(line.c_str(), kStatusCommand) == 0)
				return StatusText();
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("{}: {}", line, exception.what());
			return line + " failed: " + exception.what();
		}
		return "";
	}

	void OnConsole(APlayerController* player_controller, FString* command, bool /*write_to_log*/)
	{
		auto* shooter_controller = static_cast<AShooterPlayerController*>(player_controller);
		if (shooter_controller == nullptr || !shooter_controller->bIsAdmin()())
			return;
		const std::string reply = Run(command);
		if (!reply.empty())
			AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Green, "{}", reply);
	}

	void OnRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld* /*world*/)
	{
		FString reply(AsaApi::Tools::Utf8Decode(Run(&rcon_packet->Body)));
		rcon_connection->SendMessageW(rcon_packet->Id, 0, &reply);
	}

	// What the exported functions need before they touch the game.
	std::shared_ptr<const Binding> ReadyBinding()
	{
		return OnGameThread() ? g_binding : nullptr;
	}
} // namespace

// ----------------------------------------------------------------------------------------------
// The six functions ArkShop calls. It finds them by these plain names, so they are exported
// without C++ name decoration, and it does not check that they exist, so all six must. None lets
// an exception out.
// ----------------------------------------------------------------------------------------------

// True when the player has a character carrying the mod's buff and their client has reported the
// mod. ArkShop answers in chat instead when this is false.
extern "C" __declspec(dllexport) bool CanUseMod(const FString& eos_id)
{
	try
	{
		const auto binding = ReadyBinding();
		if (binding == nullptr)
			return false;
		const Player player = FindPlayer(eos_id, *binding);
		if (player.buff == nullptr)
			return false;
		return !g_state.settings.require_has_mod || binding->HasMod(player.buff);
	}
	catch (...)
	{
		return false;
	}
}

// Opens the player's shop window, after telling it which permission groups the player has.
extern "C" __declspec(dllexport) bool RequestUI(const FString& eos_id)
{
	try
	{
		const auto binding = ReadyBinding();
		if (binding == nullptr)
			return false;
		const Player player = FindPlayer(eos_id, *binding);
		if (player.buff == nullptr)
			return false;
		SendPermissions(player, *binding);
		Call(player.buff, *binding, ShopUi::kOpenUIReturn);
		return true;
	}
	catch (...)
	{
		return false;
	}
}

// Shows the player's current points in their shop window.
extern "C" __declspec(dllexport) bool UpdatePoints(const FString& eos_id, int points)
{
	try
	{
		const auto binding = ReadyBinding();
		if (binding == nullptr)
			return false;
		const Player player = FindPlayer(eos_id, *binding);
		if (player.buff == nullptr)
			return false;
		CallInt(player.buff, *binding, ShopUi::kGetPointsReturn, points);
		return true;
	}
	catch (...)
	{
		return false;
	}
}

// Shows the player's kits in their shop window. kitdata is the player's kit list as ArkShop stores
// it, e.g. {"starter":{"Amount":2}}. ArkShop passes it by value. With Plugin.HideEmptyKits the
// kits the player holds none of are left out, so the stash view lists only kits they can redeem.
extern "C" __declspec(dllexport) bool PlayerKits(const FString& eos_id, FString kitdata)
{
	try
	{
		const auto binding = ReadyBinding();
		if (binding == nullptr)
			return false;
		const Player player = FindPlayer(eos_id, *binding);
		if (player.buff == nullptr)
			return false;
		if (g_state.settings.hide_empty_kits)
			kitdata = ToFString(ShopUi::StashWithoutEmptyKits(kitdata.ToStringUTF8()));
		CallString(player.buff, *binding, ShopUi::kGetKitsStashReturn, kitdata);
		return true;
	}
	catch (...)
	{
		return false;
	}
}

// Called on every character spawn. The mod gives its buff to player characters itself, so there
// is nothing to do.
extern "C" __declspec(dllexport) void EnsureBuff(const FString& /*eos_id*/)
{
}

// Called on ArkShop.Reload, after ArkShop has re-read its config.
extern "C" __declspec(dllexport) bool Reload()
{
	try
	{
		if (!OnGameThread())
			return false;
		std::string report;
		const bool ok = ReloadAll(report);
		Log::GetLog()->info("Reload: {}", report);
		return ok;
	}
	catch (...)
	{
		return false;
	}
}

// Called by the server API when the plugin is loaded.
extern "C" __declspec(dllexport) void Plugin_Init()
{
	if (g_initialized)
		return;
	Log::Get().Init(PROJECT_NAME);

	RequireSymbols();

	std::string error;
	if (!LoadState(error))
		Log::GetLog()->error("Config not loaded, the shop window stays empty until {} succeeds: {}", kReloadCommand, error);
	else
		ApplyCrossSettings();

	g_bind_tries_left = 24;   // every 5 seconds for the first two minutes after the map has loaded

	AsaApi::GetCommands().AddConsoleCommand(kReloadCommand, &OnConsole);
	AsaApi::GetCommands().AddRconCommand(kReloadCommand, &OnRcon);
	AsaApi::GetCommands().AddConsoleCommand(kStatusCommand, &OnConsole);
	AsaApi::GetCommands().AddRconCommand(kStatusCommand, &OnRcon);
	AsaApi::GetCommands().AddOnChatMessageCallback(kChatCallbackId, &OnChatMessage);
	AsaApi::GetCommands().AddOnTimerCallback(kTimerId, &OnTimer);

	// Last, so nothing can call into a half-initialised plugin.
	g_hook_installed = AsaApi::GetHooks().SetHook(kHookProcessEvent,
		reinterpret_cast<LPVOID>(&Hook_UObject_ProcessEvent), &UObject_ProcessEvent_original);
	if (!g_hook_installed)
		Log::GetLog()->error("Could not hook {}; the shop window opens but its buttons do nothing", kHookProcessEvent);
	g_initialized = true;
}

// Called by the server API when the plugin is unloaded.
extern "C" __declspec(dllexport) void Plugin_Unload()
{
	if (!std::exchange(g_initialized, false))
		return;
	g_game_thread.store(0);
	g_binding.reset();
	if (g_hook_installed)
	{
		AsaApi::GetHooks().DisableHook(kHookProcessEvent, reinterpret_cast<LPVOID>(&Hook_UObject_ProcessEvent));
		g_hook_installed = false;
	}

	AsaApi::GetCommands().RemoveOnTimerCallback(kTimerId);
	AsaApi::GetCommands().RemoveOnChatMessageCallback(kChatCallbackId);
	AsaApi::GetCommands().RemoveConsoleCommand(kReloadCommand);
	AsaApi::GetCommands().RemoveRconCommand(kReloadCommand);
	AsaApi::GetCommands().RemoveConsoleCommand(kStatusCommand);
	AsaApi::GetCommands().RemoveRconCommand(kStatusCommand);

	StopWorker();
}
