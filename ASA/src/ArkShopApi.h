#pragma once

// Bridge to ArkShop's exported point functions (ArkShop.dll), used for trades to players who are not
// on this map.
//
// The functions are looked up in the loaded ArkShop.dll at runtime (GetProcAddress) instead of being
// linked through an import library. They are looked up again on every use, so a hot reload of ArkShop
// (which loads a new copy of its DLL) never leaves a stale pointer behind. The names are the decorated
// (mangled) export names; to check them against an installed ArkShop.dll:
//   dumpbin /exports ArkShop.dll | findstr "Points@ArkShop DBHelper@ArkShop"

#include "API/ARK/Ark.h"

namespace ArkShopApi
{
	using AddPointsFn = bool (*)(int amount, const FString& eos_id);
	using SpendPointsFn = bool (*)(int amount, const FString& eos_id);
	using GetPointsFn = int (*)(const FString& eos_id);
	using IsPlayerExistsFn = bool (*)(const FString& eos_id);
	using RefundPointsFn = bool (*)(int amount, const FString& eos_id);

	constexpr const char* kAddPoints = "?AddPoints@Points@ArkShop@@YA_NHAEBVFString@@@Z";
	constexpr const char* kSpendPoints = "?SpendPoints@Points@ArkShop@@YA_NHAEBVFString@@@Z";
	constexpr const char* kGetPoints = "?GetPoints@Points@ArkShop@@YAHAEBVFString@@@Z";
	constexpr const char* kIsPlayerExists = "?IsPlayerExists@DBHelper@ArkShop@@YA_NAEBVFString@@@Z";
	// Optional: only ArkShop builds that export it. Adds points back without the "received points" message.
	constexpr const char* kRefundPoints = "?RefundPoints@Points@ArkShop@@YA_NHAEBVFString@@@Z";

	struct Api
	{
		AddPointsFn add_points = nullptr;
		SpendPointsFn spend_points = nullptr;
		GetPointsFn get_points = nullptr;
		IsPlayerExistsFn is_player_exists = nullptr;
		RefundPointsFn refund_points = nullptr;   // optional; nullptr on an ArkShop without the export
		std::string problem;   // empty when all four were found

		bool Ready() const { return problem.empty(); }
	};

	template <typename Fn>
	Fn Lookup(HMODULE module, const char* name, std::string& problem)
	{
		const Fn function = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(module, name)));
		if (function == nullptr)
			problem += problem.empty() ? std::string("ArkShop.dll has no export ") + name : std::string(", ") + name;
		return function;
	}

	inline Api Resolve()
	{
		Api api;
		const HMODULE module = GetModuleHandleW(L"ArkShop.dll");
		if (module == nullptr)
		{
			api.problem = "ArkShop is not loaded";
			return api;
		}
		api.add_points = Lookup<AddPointsFn>(module, kAddPoints, api.problem);
		api.spend_points = Lookup<SpendPointsFn>(module, kSpendPoints, api.problem);
		api.get_points = Lookup<GetPointsFn>(module, kGetPoints, api.problem);
		api.is_player_exists = Lookup<IsPlayerExistsFn>(module, kIsPlayerExists, api.problem);
		api.refund_points = reinterpret_cast<RefundPointsFn>(reinterpret_cast<void*>(GetProcAddress(module, kRefundPoints)));
		return api;
	}
}
