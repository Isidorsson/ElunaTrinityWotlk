-- The account bank grows by itself now: more tabs than a tinyint can count
ALTER TABLE `account_bank_item` MODIFY COLUMN `tab` smallint unsigned NOT NULL;
