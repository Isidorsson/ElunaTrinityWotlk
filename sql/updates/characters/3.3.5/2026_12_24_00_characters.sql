--
-- How a character arranged the inventory: groups, what is in them, and an own order.
-- No DROP TABLE: if this file ever runs twice, it must not undo what the players arranged.
CREATE TABLE IF NOT EXISTS `character_inventory_group` (
  `guid` int unsigned NOT NULL COMMENT 'characters.guid',
  `id` tinyint unsigned NOT NULL COMMENT '1-255, 0 stands for no group',
  `name` varchar(24) NOT NULL,
  `position` tinyint unsigned NOT NULL COMMENT 'Lowest first',
  PRIMARY KEY (`guid`, `id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci COMMENT='Player System';

CREATE TABLE IF NOT EXISTS `character_inventory_group_item` (
  `guid` int unsigned NOT NULL COMMENT 'characters.guid',
  `entry` int unsigned NOT NULL COMMENT 'item_template.entry',
  `group_id` tinyint unsigned NOT NULL COMMENT 'character_inventory_group.id',
  PRIMARY KEY (`guid`, `entry`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci COMMENT='Player System';

CREATE TABLE IF NOT EXISTS `character_inventory_place` (
  `guid` int unsigned NOT NULL COMMENT 'characters.guid',
  `entry` int unsigned NOT NULL COMMENT 'item_template.entry for what has one place for all stacks, else 0',
  `item` int unsigned NOT NULL COMMENT 'item_instance.guid for what can be worn, else 0',
  `position` bigint NOT NULL COMMENT 'Lowest first, with gaps',
  PRIMARY KEY (`guid`, `entry`, `item`),
  KEY `idx_item` (`item`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci COMMENT='Player System';
