-- mod-temucraft-player-settings: its commands (all under .temucraft) as RBAC permissions 103850-103899.
-- .temucraft settings (103850) and .temucraft graveyard (103851) are for every player on every realm, anywhere: linked
-- to the player roles 195 and 1010, and to the administrator roles 192 and 1014. (They used to be admin only, given to
-- the PTR role 1000 by data/sql/optional/mod_temucraft_player_settings_rbac_players.sql; that file is no longer needed.)
-- Re-runnable without touching other roles' links (e.g. role 1000): the permissions are updated in place (deleting
-- them would cascade to every link), only unused ids in the range are removed, and the links are added if missing.
-- To take a command away from players again, delete its 195 and 1010 links by hand (this file only adds links).
DELETE FROM `rbac_permissions` WHERE `id` BETWEEN 103852 AND 103899;
INSERT INTO `rbac_permissions` (`id`, `name`) VALUES
(103850, 'Command: temucraft settings'),
(103851, 'Command: temucraft graveyard')
ON DUPLICATE KEY UPDATE `name` = VALUES(`name`);
INSERT IGNORE INTO `rbac_linked_permissions` (`id`, `linkedId`) VALUES
(192, 103850), (1014, 103850),
(192, 103851), (1014, 103851),
(195, 103850), (1010, 103850),
(195, 103851), (1010, 103851);
