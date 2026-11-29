-- BuiltIn player directory. Run once as a database admin; adjust database/table, password and host
-- to match Plugin.CrossServerTrade. Keep the directory separate from ArkShop's own player table.
-- Every map uses the SAME table and a UNIQUE stable BuiltIn.ServerKey (or -ServerKey=).
-- No ServerComms or PlayerLogin tables/grants are needed in this mode.
-- For a remote MariaDB host, grant to each game server's actual client address instead of 127.0.0.1.

CREATE DATABASE IF NOT EXISTS shopase CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS shopase.arkshopui_players (
    steam_id VARCHAR(20) CHARACTER SET ascii COLLATE ascii_bin NOT NULL PRIMARY KEY,
    name TEXT NOT NULL,
    tribe_name TEXT NOT NULL,
    player_id VARCHAR(20) CHARACTER SET ascii NOT NULL,
    server_key VARCHAR(128) CHARACTER SET utf8mb4 COLLATE utf8mb4_bin NOT NULL,
    session_id CHAR(32) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    online TINYINT UNSIGNED NOT NULL DEFAULT 0,
    last_seen BIGINT UNSIGNED NOT NULL,
    INDEX online_seen (online, last_seen),
    INDEX server_session (server_key, session_id),
    INDEX last_seen (last_seen)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE USER IF NOT EXISTS 'arkshopui'@'127.0.0.1' IDENTIFIED BY 'change-me';
GRANT SELECT, INSERT, UPDATE ON shopase.arkshopui_players TO 'arkshopui'@'127.0.0.1';
GRANT SELECT ON shopase.arkshopplayers TO 'arkshopui'@'127.0.0.1';

-- Points are never written through this account. CREATE/DELETE/DROP privileges are not required.
-- History is retained; OfflineDays controls which offline accounts are offered, not deletion.
