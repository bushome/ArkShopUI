-- Read-only MariaDB user for ArkShopUI's cross-map trade (Plugin.CrossServerTrade).
-- Run once on the cluster's MariaDB server as an admin. Change the password, and the database and
-- table names if your cluster uses others (they must match Plugin.CrossServerTrade.Tables).
--
-- The plugin only reads: who is online on which map, characters seen recently with their names,
-- and which players have an ArkShop row. Points are never touched through this user; they are moved
-- through ArkShop's own functions.

CREATE USER IF NOT EXISTS 'arkshopui'@'localhost' IDENTIFIED BY 'change-me';

GRANT SELECT ON servercomms.players_online  TO 'arkshopui'@'localhost';
GRANT SELECT ON playerlogin.characters      TO 'arkshopui'@'localhost';
GRANT SELECT ON shopasa.arkshopplayers      TO 'arkshopui'@'localhost';

-- Check: SHOW GRANTS FOR 'arkshopui'@'localhost';
