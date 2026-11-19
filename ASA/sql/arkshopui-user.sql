-- Read-only MariaDB user for ArkShopUI's cross-map trade (Plugin.CrossServerTrade).
-- PlayerDirectorySource = ExternalPlugins. For BuiltIn use arkshopui-builtin.sql instead.
-- Run once on the cluster's MariaDB server as an admin. Change the password, and the database and
-- table names if your cluster uses others (they must match Plugin.CrossServerTrade.Tables).
--
-- The plugin only reads: who is online on which map, characters seen recently with their names,
-- and which players have an ArkShop row. Points are never touched through this user; they are moved
-- through ArkShop's own functions.
--
-- The host part must match how the plugin connects. With Mysql.Host "127.0.0.1" the plugin connects
-- over TCP, and MariaDB sees it as '127.0.0.1' (with skip-name-resolve it never becomes 'localhost'),
-- so the user is created for '127.0.0.1'. If the database is on another machine, use that game
-- server's address instead.

CREATE USER IF NOT EXISTS 'arkshopui'@'127.0.0.1' IDENTIFIED BY 'change-me';

GRANT SELECT ON servercomms.players_online  TO 'arkshopui'@'127.0.0.1';
GRANT SELECT ON playerlogin.characters      TO 'arkshopui'@'127.0.0.1';
GRANT SELECT ON shopasa.arkshopplayers      TO 'arkshopui'@'127.0.0.1';

-- Check: SHOW GRANTS FOR 'arkshopui'@'127.0.0.1';
