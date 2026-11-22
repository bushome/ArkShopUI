```
  ___       _    _____ _                 _   _ _____
 / _ \     | |  /  ___| |               | | | |_   _|        .-----------------.
/ /_\ \_ __| | _\ `--.| |__   ___  _ __ | | | | | |          |  SHOP      [x]  |
|  _  | '__| |/ /`--. \ '_ \ / _ \| '_ \| | | | | |          |-----------------|
| | | | |  |   </\__/ / | | | (_) | |_) | |_| |_| |_         | [] [] [] [] []  |
\_| |_/_|  |_|\_\____/|_| |_|\___/| .__/ \___/ \___/         | [] [] [] [] []  |
                                  | |                        |  points: 9032   |
                                  |_|                        '-----------------'
```

Server plugin that connects [ArkShop](https://github.com/ArkServerApi/ASA-Plugins) to the in-game shop
window of the MX-E Ark Shop UI mod. ArkShop looks for a plugin of this name to open a player's shop
window and to keep the points and kits shown in it current; the mod reports what the player clicks.
This plugin passes each on to the other, and gives the mod the shop content from ArkShop's config. It
is built from source, so it works with a self-built ArkShop. Optionally the trade tab also offers players
on the cluster's other maps and offline players (`Plugin.CrossServerTrade`).

BEFORE ANYTHING ELSE KEEP IN MIND THIS IS AN INDEPENDENT, UNOFFICIAL PLUGIN. IT IS NOT AFFILIATED WITH,
ENDORSED BY OR SUPPORTED BY THE ARKSERVERAPI TEAM (ASAAPI, ARKSHOP), THE OFFICIAL ARKSHOPUI PLUGIN OR THE
AUTHOR OF THE MX-E ARK SHOP UI MOD IN ANY CAPACITY. DO NOT ASK THEM FOR SUPPORT WITH IT. YOU ACCEPT ANY AND
ALL RISK USING ANY PART OF THIS PROJECT FOR YOUR USE. THAT SAID, READ BELOW.....

**Status: in use on the live cluster.** Every feature tested in game: shop window (hotkey and `/shop`), buy item, buy kit, redeem, sell, trade, points, reload. Cross-map and offline trade (1.1) tested in game and in use on every server. The new build's first-login UI, online/offline recipient display and offline marker (`OfflineMarker`) were verified on the test server on Nov 18; live rollout of that build remains pending. Private use on the owner's own servers; not published.

Version 1.2 adds optional built-in player tracking for cross-map/offline trading without ServerComms
or PlayerLogin. `PlayerDirectorySource` defaults to `ExternalPlugins`, preserving existing configs.
BuiltIn tracking, correct database online/offline state and trade-list rendering were also reported
working on the test server on Nov 18. Its failure/recovery and remaining regression checks precede
live rollout; see [ASA setup](ASA/README.md#install). BuiltIn requires its own shared tracking table.

**Binary updates require a server restart.** DLL unload/reload with ItemsPlusAscended installed caused
a shared-hook stack overflow; the plugin now sets `PreventUnloading` as containment. Configuration
reload through `ArkShopUI.Reload` remains supported. See [DLL updates](ASA/README.md#dll-updates-and-unloading).

| Folder | Game | Server API | Player key |
|---|---|---|---|
| [`ASA`](ASA/README.md) | ARK: Survival Ascended | [AsaApi](https://github.com/ArkServerApi/AsaApi) (shared checkout through `AsaApiDir`) | EOS ID |

There is no ASE version: the mod it talks to is an ASA mod.
