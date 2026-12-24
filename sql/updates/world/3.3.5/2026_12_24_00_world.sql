--
-- The hidden bag every character keeps the inventory in (DigitalStorage::INVENTORY_BAG). Without it nothing in the bag can be loaded.
-- Only when it is missing: a server can have its own version of it.
INSERT INTO `item_template` (`entry`, `class`, `subclass`, `name`, `displayid`, `Quality`, `BuyPrice`, `SellPrice`, `InventoryType`, `ItemLevel`, `stackable`, `ContainerSlots`, `Material`, `bonding`, `BagFamily`, `maxcount`, `Flags`)
SELECT 996005, 1, 0, 'Inventory', 1625, 1, 0, 0, 18, 60, 1, 254, 8, 1, 0, 1, 32 FROM DUAL
WHERE NOT EXISTS (SELECT 1 FROM `item_template` WHERE `entry` = 996005);
