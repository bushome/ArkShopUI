# ArkShopUI (ASE)

Connects ArkShop to the in-game shop window of the Ark Shop UI mod for ARK: Survival Evolved
(`/FC_ArkShopUI/`, Steam Workshop 2693727499). This is a port of the ASA plugin in `../ASA` to AseApi
(UE4, Steam ids). The plugin folder and DLL must be named `ArkShopUI`: that is the name ArkShop
looks for.

## How it works

- **ArkShop to the window.** The ASE ArkShop calls four functions in this plugin by name:
  `RequestUI(AShooterPlayerController*)`, `UpdatePoints(uint64, int)`, `PlayerKits(uint64, FString)`
  and `Reload()`. Each finds the player's character and the mod's buff on it and calls the matching
  function of the buff (open the window, show points, show kits).
- **The window to ArkShop.** Every click in the window arrives on the server as a remote call on the
  player's buff. One hook on `UObject::ProcessEvent` sees them. A click becomes the chat command the
  player could have typed (`/buy`, `/buykit`, `/kit`, `/sell`, `/trade <steamid> <amount>`, and
  `/shop` for the hotkey) and is handed to the server's chat command handling, so ArkShop applies all
  of its own rules, limits, cooldowns and messages. The command words are read from ArkShop's
  `config.json`, so renamed commands keep working.
- **Shop content.** ArkShop's `Kits`, `ShopItems` and `SellItems` plus this plugin's `config.json`
  (without its `Plugin` section) are given to the mod's shop data actor (`ArkShopUI_CCA_FCAS_C`)
  as one JSON string, once it exists after the map has loaded, again on reload, and whenever the mod
  asks. The mod compresses it and sends it to the clients itself.
- **Permission groups.** When the window opens, the player's groups from the Permissions plugin are
  sent along, followed by `TribeSize:<n>` and `TribeOnline:<n>`.
- **Checking the mod.** The mod's classes and functions are found by name about five seconds after
  the map has loaded, and each function's parameters are compared with the layout the plugin was
  written against. If a mod update changed them, the plugin logs the differences and stays off;
  ArkShop then works through chat only.

## Differences from the ASA plugin

- Steam ids (`uint64`) instead of EOS ids; ArkShop's exports and Permissions' `GetPlayerGroups` are
  resolved by their ASE decorated names.
- No `CanUseMod`/`EnsureBuff` exports and no `HasMod` check: the ASE ArkShop doesn't call them and the
  ASE mod has no such property.
- No `GetChunkSize`: the ASE mod splits the data itself. `GetChunkSize` and `Plugin.RequireHasMod`
  are left out of the config.
- Cross-map and offline trade (`Plugin.CrossServerTrade`, off by default) works as on ASA, keyed by
  Steam id (17-digit SteamID64 as text). It needs ArkShop on MySQL (`Mysql.UseMysql`) with every map
  on the same database. ArkShop rows are read from the `SteamId` column (default table
  `shopase.arkshopplayers`). With `PlayerDirectorySource` `ExternalPlugins` it reads the ASE ports of
  ServerComms (`servercomms.players_online`, `player_key`) and PlayerLogin
  (`playerlogin.characters`, `steam_id`); with `BuiltIn` it uses its own table from
  `sql/arkshopui-builtin.sql` (`steam_id` column). Grants for ExternalPlugins are in
  `sql/arkshopui-user.sql`. Points move through ArkShop's exported `AddPoints`, `SpendPoints`,
  `GetPoints`, `IsPlayerExists` and `RefundPoints`.
- `ROS_ClaimVote`, `ROS_OnShopDataParsed` and `ROS_NotifyUiSet` are not handled.

## Commands (admin console and RCON)

- `ArkShopUI.Reload`: re-reads both config files and sends the shop data again.
- `ArkShopUI.Status`: hook, mod and shop data state, player and buff counts, command words.

## Build

Visual Studio 2026, Release x64. Set `AseApiDir` to an AseApi checkout (`/p:AseApiDir=...` or a
`Directory.Build.props` above the repo; default `extern\AseApi\`) whose `out_lib\ArkApi.lib` is built, or copy
`ArkApi.lib` from an [AseApi release](https://github.com/bushome/AseApi-Aquatica/releases). Dependencies come from
`vcpkg.json`.

The shared logic has standalone tests:

    cl /std:c++20 /EHsc /I <AseApi checkout>\version\Core\Public /I src tests\logic_tests.cpp && logic_tests.exe configs\config.json --shipped
