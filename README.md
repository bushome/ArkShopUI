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

## Why this exists

The original ArkShopUI plugin is closed source and only works with the current official ArkShop
release. Servers running any other ArkShop build, such as a self-built or fixed one, lose the shop
window, and without the source the original can't be rebuilt to match. So this plugin was written
from scratch, from the ground up: from the mod's server-side interface and ArkShop's open source.
It contains no code from the original plugin, and because it is built from source it can be rebuilt
against whichever ArkShop a server runs.

**Status: in use on the author's (IE bushome's) ASA and ASE clusters.** Every feature has been tested in game on ASA: shop window (hotkey and `/shop`), buy item, buy kit, redeem, sell, trade, points, reload, and cross-map and offline trade. The ASE port has been tested on an Aquatica-build ASE cluster: shop window, purchases and cross-map trade.

**Downloads** are on the [Releases](https://github.com/bushome/ArkShopUI/releases) page, one zip per game (`ArkShopUI-ASA-<version>.zip`, `ArkShopUI-ASE-<version>.zip`), built by GitHub Actions against the [AsaApi](https://github.com/bushome/AsaApi) and [AseApi](https://github.com/bushome/AseApi-Aquatica) forks. Copy the zip's `ArkShopUI` folder into `ShooterGame\Binaries\Win64\ArkApi\Plugins`. ArkShop and Permissions must be installed; the shop mod must be on the server and the players' clients.

Version 1.2 (ASA) adds optional built-in player tracking for cross-map/offline trading without ServerComms
or PlayerLogin. `PlayerDirectorySource` defaults to `ExternalPlugins`, preserving existing configs.
BuiltIn requires its own shared tracking table; see [ASA setup](ASA/README.md#install).

**Binary updates require a server restart.** DLL unload/reload with ItemsPlusAscended installed caused
a shared-hook stack overflow; the plugin sets `PreventUnloading` as containment. Configuration
reload through `ArkShopUI.Reload` remains supported. See [DLL updates](ASA/README.md#dll-updates-and-unloading).

**Last maintenance release before the server API's fmt/spdlog update.** Version 1.4 works on every API version and
fork that uses the old spdlog 0.16 / fmt 4.1, and stays available under Releases. The updated API is planned to keep
loading plugins built for the old one. Once the next version of this plugin is out, 1.4 is marked as deprecated and
gets no more patches.

| Folder | Game | Mod | Server API | Player key |
|---|---|---|---|---|
| [`ASA`](ASA/README.md) | ARK: Survival Ascended | MX-E Ark Shop UI (CurseForge 942249) | [AsaApi](https://github.com/bushome/AsaApi) (`AsaApiDir`) | EOS ID |
| [`ASE`](ASE/README.md) | ARK: Survival Evolved (Aquatica build) | Ark Shop UI (Steam Workshop 2693727499) | [AseApi](https://github.com/bushome/AseApi-Aquatica) (`AseApiDir`) | Steam ID |

## License

The plugin is MIT licensed (`LICENSE`). It links MariaDB Connector/C, which is LGPL 2.1 (`LICENSE-LGPL-2.1.txt`); `THIRD-PARTY-NOTICES.md` lists every bundled library and its licence.

## Version 1.4

[Download](https://github.com/bushome/ArkShopUI/releases/tag/v1.4). ASA and ASE. Existing configs and databases keep working.

- No functional change. Built together with the other plugins of this release.

## Development

Developed with AI assistance (Claude Opus 5.5). Every change was reviewed and tested on a dedicated test server
before going live.
Work from 2026-12-21 onward uses Claude Opus 5.6 in place of Opus 5.5.

Coding conventions and the review and testing process: [bushome/standards](https://github.com/bushome/standards).
