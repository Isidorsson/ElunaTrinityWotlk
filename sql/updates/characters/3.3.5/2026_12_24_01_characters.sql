--
-- The slot of every item in the inventory window. `character_inventory_place` stays: it is read once, for characters that have no slots yet.
-- Nothing that exists is changed, so versions without slots can run on this database.
CREATE TABLE IF NOT EXISTS `character_inventory_slot` (
  `guid` int unsigned NOT NULL COMMENT 'characters.guid',
  `item` int unsigned NOT NULL COMMENT 'item_instance.guid, 0 for the slot remembered for the next stack of the entry',
  `entry` int unsigned NOT NULL COMMENT 'item_template.entry',
  `slot` int unsigned NOT NULL COMMENT 'From 0, in the group of the entry',
  PRIMARY KEY (`guid`, `item`, `entry`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci COMMENT='Player System';
