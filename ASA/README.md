# ArkShopUI (ASA)

Connects ArkShop to the in-game shop window of the MX-E Ark Shop UI mod (`/FC_ArkShopUI/`, CurseForge
942249). The plugin folder and DLL must be named `ArkShopUI`: that is the name ArkShop looks for.

## How it works

- **ArkShop to the window.** ArkShop calls six functions in this plugin by name: `CanUseMod`,
  `RequestUI`, `UpdatePoints`, `PlayerKits`, `EnsureBuff`, `Reload`. Each finds the player's character
  and the mod's buff on it and calls the matching function of the buff (open the window, show points,
  show kits). `CanUseMod` is true when the buff is there and the player's client has reported the mod;
  otherwise ArkShop answers in chat as it does without a UI.
- **The window to ArkShop.** Every click in the window arrives on the server as a remote call on the
  player's buff. One hook on the engine's `UObject::ProcessEvent` sees them. A click becomes the chat
  command the player could have typed (`/buy <id> <amount>`, `/buykit <kit> <amount>`, `/kit <kit>`,
  `/sell <id> <amount>`, `/trade <player> <amount>`, and `/shop` for the hotkey) and is handed to the
  server's chat command handling. Whether a purchase is an item or a kit is decided by its id: an
  id found only in ArkShop's `ShopItems` is bought with `/buy`, one found only in `Kits` with
  `/buykit`. Only an id in both sections (or neither) goes by which tab the click came from; ids in
  both are named in a warning when the config is loaded. ArkShop therefore applies all of its own rules, limits, cooldowns and
  messages, and answers through the six functions. The command words are read from ArkShop's
  `config.json` (`Messages` section), so renamed commands keep working.
- **Shop content.** The mod builds the shop from one JSON string: ArkShop's `Kits`, `ShopItems` and
  `SellItems` sections as they are, plus this plugin's `config.json` (without its `Plugin` section)
  under `Config`. The plugin gives it to the mod once the mod's world object exists after the map has
  loaded, again on reload, and whenever the mod asks. The mod sends it on to the clients itself.
- **Permission groups.** When the window opens, the player's groups from the Permissions plugin are
  sent along, followed by `TribeSize:<n>` and `TribeOnline:<n>`; the mod hides entries the player's
  groups don't allow. Without Permissions the list is empty (restricted entries stay hidden).
- **Checking the mod.** The mod's classes and functions are found by name about five seconds after the
  map has loaded, and each function's parameters are compared with what the plugin was written
  against. If a mod update changed them, the plugin logs the differences and stays off; ArkShop then
  works through chat only.
- **Cross-map and offline trade** (`Plugin.CrossServerTrade`, off by default). ArkShop's `/trade`
  only finds a receiver on the same map. With this on, the trade tab also lists players online on the
  cluster's other maps and, with `IncludeOffline`, characters seen within `OfflineDays`, in
  that order after the players on this map. Offline players' names carry `OfflineMarker` (`* ` by
  default) in front. Only players with an ArkShop row are listed. The list is
  read on a worker thread and reused for `RefreshSeconds`; when it is
  older, opening the trade tab shows the cached list at once and the fresh one a moment later. Every
  trade list is capped at `MaxEntries` players and `MaxTradeListChars` characters.

  `PlayerDirectorySource: "ExternalPlugins"` preserves the existing read-only ServerComms/PlayerLogin
  integration. `"BuiltIn"` uses ArkShopUI's own shared player directory; neither external plugin is
  required. Only BuiltIn publishes tracking writes. All database work runs on the existing worker;
  game objects are read on the game thread. Login/logout and name/tribe changes are observed once per
  second, with writes coalesced to at most one snapshot per five seconds. Unchanged players are renewed
  every `BuiltIn.HeartbeatSeconds`. A transaction publishes each snapshot; values use prepared statements.
  Clean unload marks the session offline, and expired heartbeats classify crashed-server players as
  offline after `BuiltIn.OnlineTimeoutSeconds`. A later map claim is protected from the old session's
  logout. On respawn, known connected players keep their last metadata until their character returns.

  A trade to a player on this map still goes through `/trade`. A trade to anyone else is done by the
  plugin through ArkShop's exported functions (`IsPlayerExists`, `GetPoints`, `SpendPoints`,
  `AddPoints`, looked up at runtime), following `/trade`: the receiver must be one of the players the
  server offered, not the sender, and have an ArkShop row (refused rather than created: adding points
  to a missing row would report success and lose them); the sender needs enough points; points are
  taken, then given, and refunded if giving fails. The sender gets ArkShop's own messages; the
  receiver sees the new balance the next time they open the shop (no message reaches another map).
  Each trade is logged in the plugin log in ArkShop's trade-line format and, with
  `PostToArkShopDiscord`, posted to ArkShop's Discord webhook. Needs every map on the same ArkShop
  MySQL database.
- **Cost.** The hook runs for every `ProcessEvent` call on the server. For objects other than the
  mod's buff and world object it does one load and two compares.
- **Safety.** Lines issued for a player that no chat command takes (ArkShop not running) are swallowed
  instead of appearing in chat. Names sent by a client that contain spaces or control characters are
  dropped. All engine offsets are asked for while the plugin loads, so a server build that lacks one
  makes the plugin fail to load instead of stopping the server later.

## Build

**Shared API checkout (optional):** the project builds against `extern\AsaApi` by default. To build several plugins against one shared AsaApi checkout instead, set the MSBuild property `AsaApiDir` to that folder, for example in a `Directory.Build.props` placed above the repo; the submodule then doesn't need to be checked out.

Requirements: Visual Studio 2026 with the "Desktop development with C++" workload (v145 toolset).

This folder has no `extern\AsaApi` submodule yet, so `AsaApiDir` must point at an AsaApi checkout whose
`out_lib\AsaApi.lib` is built (in `C:\Dev` the shared `Directory.Build.props` already does this).

Open `ArkShopUI.sln`, select **Release / x64**, build.

`fmt` and `libmariadb` come from vcpkg through the manifest in `vcpkg.json` (Visual Studio's bundled
vcpkg; triplet `x64-windows-static-md`); libmariadb is linked statically, so nothing extra ships with
the plugin. Permissions and ArkShop are looked up at runtime.

The result is `out\ArkShopUI\`, containing `ArkShopUI.dll`, its `.pdb`, `PluginInfo.json`,
`config.json`, `config.commented.json`, `THIRD-PARTY-NOTICES.md`, `LICENSE-LGPL-2.1.txt` and
`arkshopui-user.sql` and `arkshopui-builtin.sql`.

After building, check the exports. ArkShop does not check that they exist:

```
dumpbin /exports out\ArkShopUI\ArkShopUI.dll
```

must list `CanUseMod`, `EnsureBuff`, `PlayerKits`, `Reload`, `RequestUI`, `UpdatePoints` (plus
`Plugin_Init` and `Plugin_Unload`), all without decoration.

## Install

**VC++ runtime:** built with the v145 toolset (Visual Studio 2026) and `_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR`, the same as AsaApi, so it also runs on servers with an older Visual C++ runtime. If the server crashes inside `std::mutex` or reports a missing `msvcp140.dll` entry point after installing, update the VC++ runtime DLLs in `ShooterGame\Binaries\Win64` (the latest files are in [ASABinaries](https://github.com/bushome/ASABinaries)) or install the current Visual C++ Redistributable (x64).

1. Remove any other `ArkApi\Plugins\ArkShopUI` folder from the server (keep its `config.json`).
2. Copy the `out\ArkShopUI` folder to `ShooterGame\Binaries\Win64\ArkApi\Plugins\`.
3. Put the kept `config.json` into it if there is one; a file without a `Plugin` section is fine.
4. Start the server. The API log shows `Shop UI mod found` and `Shop data given to the mod (N
   characters)` a few seconds after the map has loaded.

Needs the ArkShop and Permissions plugins and the shop UI mod on the server. PlayerLogin and
ServerComms are optional directory providers, so they are not unconditional PluginInfo dependencies.

**Cross-map trade (optional).** Before setting `Plugin.CrossServerTrade.Enabled` to `true`:

1. Every map's ArkShop `config.json` has `Mysql.UseMysql: true` and points at the same database.
2. Select one source on all maps:
   - **ExternalPlugins (default, existing installations):** ServerComms supplies `players_online`;
     with offline trading, PlayerLogin 1.2+ supplies `characters`. Run `arkshopui-user.sql` for SELECT
     grants. No new tracking writes or heartbeat work runs in this mode.
   - **BuiltIn:** run `arkshopui-builtin.sql` once as a database admin. Set `PlayerDirectorySource`
     to `"BuiltIn"`, and point every map at the same `Tables.Directory` and ArkShop player table.
     Give every map a **unique stable** `BuiltIn.ServerKey`, or provide `-ServerKey=` on its launch
     line. Map name alone is not used as tracking identity. Duplicate keys can overwrite presence.
     Use the same `OnlineTimeoutSeconds` on every map. The plugin needs SELECT/INSERT/UPDATE on its
     directory and SELECT on ArkShop's player table; CREATE, DELETE and point-write grants are not needed.
3. Adjust the selected SQL script's password, host and database/table names, then set `Mysql` to match.
4. Reload each map. `ArkShopUI.Status` reports the selected source, cache state and errors. BuiltIn
   additionally reports the server key, last successful snapshot and online-player count. Open the
   trade tab to refresh the recipient cache.

BuiltIn starts learning characters when enabled; it does not import the external directory. Only
characters it has observed can be offered offline. History is retained; `OfflineDays` limits display,
not retention. Source changes/reloads drain the old worker, mark its own BuiltIn session offline and
clear recipient caches before starting the selected source. Existing configs without a source key
continue using ExternalPlugins. An invalid source name rejects the config/reload.

**Other external plugins:** `PlayersOnline` and `Characters` can name read-only SQL views matching this
contract, instead of the two known plugins' actual tables. No custom SQL is executed from config.

| View | Required columns/behavior |
|---|---|
| `PlayersOnline` | `player_key` (32-hex EOS ID), `name`, `tribe_name`, `player_id`; only currently online players. The provider/view must expire stale presence. |
| `Characters` | `eos_id` (32-hex EOS ID), `name`, `tribe_name`, `player_id`, `in_transit` (0/1), `last_seen` (Unix seconds). Needed only with `IncludeOffline`. |

Steam IDs, multiple-character identity and transfer/presence semantics must be adapted by the view
owner; column aliases alone do not resolve those differences. The plugin reads the views with SELECT
permissions and still requires an ArkShop row for each recipient.

## config.json

Comments (`//` and `/* */`) are allowed in this file.

`configs\config.commented.json` holds the same settings and values as `config.json`, with an explanation
on every setting. It is a reference copy: the plugin only reads `config.json`.

Everything outside `Plugin` is handed to the mod unchanged, so any setting the mod understands can be
added (`ShopName`, `WebsiteUrl`, `DiscordUrl`, `UseSteamOverlay`, `VoteRewards`, `DisableSellButton`,
`DisableTradeButton`, `OverrideShopIcon`, `OverrideCurrencyIcon`, `OverrideLabels`; see the commented
file).

| Setting | Default | Meaning |
|---|---|---|
| `UiKey` | `"F3"` | Key that opens the shop, F1 to F12. |
| `HideBuffIcon` | `false` | Hide the shop's buff icon. |
| `HideMultiUse` | `false` | Hide the shop entry in the radial menu. |
| `GetChunkSize` | `30000` | Size of the pieces the mod sends the shop content to clients in, 1000 to 60000 characters. Lower it if players are disconnected or the shop stays empty while it loads. |
| `Plugin.MinActionIntervalMs` | `150` | Shortest time between two shop actions of the same kind by one player, 0 to 10000 ms; `0` = no limit. Faster clicks are dropped. |
| `Plugin.EnableTrade` | `true` | `false`: the trade tab lists nobody and trade requests are ignored. |
| `Plugin.RequireHasMod` | `true` | Only open the window for a player whose client has reported the mod. Set `false` if the window never opens although the mod is installed. |
| `Plugin.LogActions` | `false` | Write every shop action (the command issued for the player) to the plugin log. |
| `Plugin.CrossServerTrade.Enabled` | `false` | List players on other maps (and offline) in the trade tab and let the plugin carry out trades to them. See "How it works". |
| `Plugin.CrossServerTrade.PlayerDirectorySource` | `"ExternalPlugins"` | Existing read-only external directory, or `"BuiltIn"` to maintain ArkShopUI's own shared directory. |
| `Plugin.CrossServerTrade.BuiltIn.ServerKey` | `""` | Unique stable identity for this map; empty reads `-ServerKey=`. Required in BuiltIn mode. |
| `Plugin.CrossServerTrade.BuiltIn.HeartbeatSeconds` | `30` | Renew unchanged presence every 5–300 seconds. |
| `Plugin.CrossServerTrade.BuiltIn.OnlineTimeoutSeconds` | `120` | Expire stale online presence after at least three heartbeat intervals, up to 3600 seconds. |
| `Plugin.CrossServerTrade.IncludeOffline` | `false` | Also list offline players, most recently seen first. |
| `Plugin.CrossServerTrade.OfflineDays` | `14` | Offline players are listed if seen within this many days, 1 to 365. |
| `Plugin.CrossServerTrade.MaxEntries` | `100` | Most players in a trade list, 1 to 500. Applies to every trade list, also with `Enabled` false. |
| `Plugin.CrossServerTrade.MaxTradeListChars` | `16000` | A trade list is cut before its text passes this length, 2000 to 20000; a list with any non-ASCII name counts double. Applies to every trade list. |
| `Plugin.CrossServerTrade.RefreshSeconds` | `10` | The list from the database is reused this long, 2 to 300 s. |
| `Plugin.CrossServerTrade.PostToArkShopDiscord` | `true` | Post each cross-map trade to ArkShop's Discord webhook (ArkShop's `General.Discord`). |
| `Plugin.CrossServerTrade.OfflineMarker` | `"* "` | Put in front of offline players' names in the trade list. Display only; `""` for none. At most 32 characters. |
| `Plugin.CrossServerTrade.TradeFailedMessage` | red text | Shown when a trade could not be carried out; no points moved. |
| `Plugin.CrossServerTrade.Mysql` | `127.0.0.1:3306`, user `arkshopui` | Connection: `Host`, `Port`, `User`, `Password`, `Ssl`. BuiltIn needs directory write grants; ExternalPlugins needs reads only. |
| `Plugin.CrossServerTrade.Tables` | see config | `PlayersOnline`, `Characters`, `ShopPlayers`, `Directory` as `database.table`; Directory is used only by BuiltIn. |
| `Plugin.HideEmptyKits` | `true` | The stash view lists only kits the player holds at least one of. `false` lists every kit in ArkShop's config, including those at 0. Takes effect the next time the player's kits are sent (opening the shop, buying or redeeming a kit). |

A wrong value keeps its default (or the nearest allowed value) and logs a warning. A file that can't be
read leaves the previous settings in place; at server start the shop window then stays empty until a
reload succeeds.

## Commands

RCON and admin console (in game the player must be an admin).

| Command | What it does |
|---|---|
| `ArkShopUI.Reload` | Re-read this plugin's `config.json` and ArkShop's, give the new shop content to the mod and have every client fetch it again. Errors are reported and the old settings kept. |
| `ArkShopUI.Status` | Hook state, whether the mod was found, size of the shop content and whether it was sent, how many players carry the buff and have reported the mod, the cross-map trade cache (size, age, last database error) and the command words in use. |

`ArkShop.Reload` runs the same reload after ArkShop has re-read its own config.

### DLL updates and unloading

`PluginInfo.json` sets `PreventUnloading: true`. ArkShopUI hooks the shared `UObject.ProcessEvent`
path; an unload/load test with ItemsPlusAscended installed produced a hook-chain stack overflow.
The API therefore blocks `plugins.unload ArkShopUI` and defers `.dll.ArkApi` binary replacement until
the server restarts. Use a normal server restart to install DLL updates. This is containment for the
observed hook-chain interaction, not a correction to the API's hook rebuilding.

`ArkShopUI.Reload` and `ArkShop.Reload` still reload configuration/shop data without unloading the DLL.
The API reads PreventUnloading when it loads the plugin: updating PluginInfo on an already-running
instance does not change its stored flag. Install the metadata and restart normally; do not unload
the old instance to apply this protection.

## Troubleshooting

| Symptom | Cause and fix |
|---|---|
| Plugin does not load, API log names a missing offset | The server build lacks something the plugin reads. Nothing else is affected; report the name. |
| `The shop UI mod's classes were not found` | The mod is not installed or not active on this map. After fixing, `ArkShopUI.Reload` looks again. |
| `The shop UI mod does not match what this plugin was built for` | A mod update changed a function. The lines below the message say which. The plugin stays off until it is adapted. |
| `/shop` prints the item list in chat instead of opening the window | `CanUseMod` is false: the player has no character yet, the buff is missing, or the client has not reported the mod. `ArkShopUI.Status` shows the counts. If "with buff" is right but "reports the mod" stays 0, set `Plugin.RequireHasMod` to `false`. |
| Window opens but is empty | The shop content was not sent: `ArkShopUI.Status` shows its size and "(not sent)". Check the log for a config error, fix, reload. |
| Buttons do nothing, log says `No chat command took "..."` | ArkShop is not running (its log says why), or its command words were changed without a reload. |
| Buttons do nothing, no log line | Set `Plugin.LogActions` to `true` and reload: if no `Action:` lines appear, the hook is not installed (see `ArkShopUI.Status`). |
| `Cross-map trade list not refreshed: ...` | The database read failed; the previous list stays in use. "Access denied for user 'arkshopui'@'127.0.0.1'": the user was created for another host (MariaDB sees a TCP connection to 127.0.0.1 as '127.0.0.1', not 'localhost') or the password differs. "command denied": a grant is missing (`arkshopui-user.sql`). "doesn't exist": a name in `Tables`. The next success is logged. |
| Cross-map trade answers "Player doesn't exist" | The receiver has no ArkShop row, or the list was refreshed without them. |
| `Cross-map trade refused: ArkShop.dll has no export ...` | The ArkShop build does not export the point functions; trades to other maps answer with `TradeFailedMessage`. Same-map trade is unaffected. |
| `BuiltIn directory inactive: set a unique ...` | Supply a valid `BuiltIn.ServerKey` or `-ServerKey=` and reload. Local same-map trading still works. |
| `BuiltIn directory not updated: ...` | Check directory provisioning and INSERT/UPDATE grants from `arkshopui-builtin.sql`; Status shows the last error. Writes retry, and old presence expires. |
| Permission-restricted entries are missing for everyone | The Permissions plugin is not loaded; the log says so once. |

## Tests

`tests\logic_tests.cpp` covers config parsing and warnings, the command words and command lines, the
shop content string, the groups and trade strings, the action limiter, the function list, and the
cross-map trade logic (settings, queries, list building and size limit, texts, log line, checks). It needs
no game, server API DLL or Windows:

```
cl /std:c++20 /EHsc /I C:\Dev\Api\AsaApi\AsaApi\Core\Public /I src tests\logic_tests.cpp
logic_tests.exe configs\config.json --shipped
logic_tests.exe configs\config.commented.json --shipped
```

`tests\directory_db_tests.cpp` exercises prepared writes under multiple SQL modes, player transfer
ownership, logout/restart, expired heartbeats, multi-batch rollback and limited runtime grants against
an **isolated** MariaDB test instance provisioned with `sql/arkshopui-builtin.sql`. It accepts
`<host> <port> <test-user> <test-password>` and also expects a dummy `shopasa.arkshopplayers` table with
at least one EOS row. Its runtime user must have only the script's grants. Do not use a cluster database.
The fixture must start with an empty directory; the tests intentionally modify its rows and session.
Build it with the same include paths plus libmariadb's include/library paths, `/MD`, and static
`mariadbclient.lib`, `zs.lib`, `ws2_32.lib`, `secur32.lib`, `crypt32.lib`, `shlwapi.lib`, `bcrypt.lib`,
`advapi32.lib` (plus the usual compiler defaults).

The engine side (`src\Main.cpp`) can only be checked on a server. Before rollout test old configs in
ExternalPlugins mode, then BuiltIn on two maps without ServerComms/PlayerLogin: login/logout, rename,
respawn, cross-map/offline trade, insufficient funds, mode reload, database interruption/recovery and
server termination followed by presence expiry. Confirm unrelated servers survive one map unloading.

## Files

| File | Purpose |
|---|---|
| `src\Main.cpp` | Engine side: finding the mod, the `ProcessEvent` hook, calls on the mod's objects, the six functions ArkShop calls, commands. |
| `src\ShopUiLogic.h` | Game-free part: settings, command lines, shop content, the mod functions relied on. |
| `src\PermissionsApi.h` | Runtime lookup of the Permissions plugin's group list. |
| `src\ArkShopApi.h` | Runtime lookup of ArkShop's point functions (cross-map trade). |
| `src\Database.h` | MariaDB connection and worker thread (cross-map trade). |
| `src\PlayerDirectory.h` | BuiltIn directory snapshots, prepared writes and session-scoped logout. |
| `sql\arkshopui-user.sql` | Creates the read-only database user for cross-map trade. |
| `sql\arkshopui-builtin.sql` | Provisions the BuiltIn directory and its database grants. |
| `configs\config.json` | Shipped settings. |
| `configs\config.commented.json` | Same values with an explanation per setting. |
| `configs\PluginInfo.json` | Plugin description for AsaApi. |
| `tests\logic_tests.cpp` | Stand-alone tests for `ShopUiLogic.h` and the shipped config. |
