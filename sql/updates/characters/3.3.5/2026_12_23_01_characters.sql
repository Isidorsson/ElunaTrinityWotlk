-- Guild bank tabs 7 to 12: what each member has taken from them today, beside tab0 to tab5.
ALTER TABLE `guild_member_withdraw`
  ADD COLUMN `tab6` int unsigned NOT NULL DEFAULT '0' AFTER `tab5`,
  ADD COLUMN `tab7` int unsigned NOT NULL DEFAULT '0' AFTER `tab6`,
  ADD COLUMN `tab8` int unsigned NOT NULL DEFAULT '0' AFTER `tab7`,
  ADD COLUMN `tab9` int unsigned NOT NULL DEFAULT '0' AFTER `tab8`,
  ADD COLUMN `tab10` int unsigned NOT NULL DEFAULT '0' AFTER `tab9`,
  ADD COLUMN `tab11` int unsigned NOT NULL DEFAULT '0' AFTER `tab10`;
