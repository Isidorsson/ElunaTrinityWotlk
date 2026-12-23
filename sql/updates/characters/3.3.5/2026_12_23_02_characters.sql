-- Account bank: items that all characters of a game account share. The items themselves stay in `item_instance`.
-- No DROP TABLE: if this file ever runs twice, it must not empty the banks of the players.
CREATE TABLE IF NOT EXISTS `account_bank_item` (
  `item` int unsigned NOT NULL COMMENT 'item_instance.guid',
  `account` int unsigned NOT NULL COMMENT 'account.id',
  `tab` tinyint unsigned NOT NULL,
  `slot` tinyint unsigned NOT NULL,
  `bound_guid` int unsigned NOT NULL DEFAULT '0' COMMENT 'characters.guid, 0 = every character can take it',
  PRIMARY KEY (`item`),
  UNIQUE KEY `account_slot` (`account`,`tab`,`slot`),
  KEY `idx_bound_guid` (`bound_guid`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci COMMENT='Player System';
