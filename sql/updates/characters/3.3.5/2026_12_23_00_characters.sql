--
-- Digital storage: items of a character that have no bag slot. The items themselves stay in `item_instance`.
-- No DROP TABLE: if this file ever runs twice, it must not empty the storage of the players.
CREATE TABLE IF NOT EXISTS `character_digital_storage` (
  `guid` int unsigned NOT NULL COMMENT 'characters.guid',
  `capacity` int unsigned NOT NULL COMMENT 'Number of stacks',
  `craft_source` tinyint unsigned NOT NULL DEFAULT '0' COMMENT 'Crafting takes from here first: 0 = bags, 1 = storage, 2 = account bank',
  PRIMARY KEY (`guid`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci COMMENT='Player System';

CREATE TABLE IF NOT EXISTS `character_digital_storage_item` (
  `item` int unsigned NOT NULL COMMENT 'item_instance.guid',
  `guid` int unsigned NOT NULL COMMENT 'characters.guid',
  `tag` varchar(24) NOT NULL DEFAULT '',
  PRIMARY KEY (`item`),
  KEY `idx_guid` (`guid`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci COMMENT='Player System';

CREATE TABLE IF NOT EXISTS `character_digital_storage_favorite` (
  `guid` int unsigned NOT NULL COMMENT 'characters.guid',
  `entry` int unsigned NOT NULL COMMENT 'item_template.entry, stays in the bags when others make room',
  PRIMARY KEY (`guid`, `entry`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci COMMENT='Player System';
