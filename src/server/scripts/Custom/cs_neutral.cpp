/*
 * This file is part of the TrinityCore Project. See AUTHORS file for Copyright information
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 2 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <http://www.gnu.org/licenses/>.
 */


/* ScriptData
Name: neutral_commandscript
%Complete: 100
Comment: Shows or changes whether a character is neutral
Category: commandscripts
EndScriptData */

#include "ScriptMgr.h"
#include "CharacterCache.h"
#include "Chat.h"
#include "Player.h"
#include "RBAC.h"
#include "World.h"

using namespace Trinity::ChatCommands;

class neutral_commandscript : public CommandScript
{
public:
    neutral_commandscript() : CommandScript("neutral_commandscript") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable commandTable =
        {
            { "neutral", HandleNeutralCommand, rbac::RBAC_PERM_COMMAND_MODIFY_FACTION, Console::No },
        };
        return commandTable;
    }

    // .neutral [on|off]: the selected player, or yourself
    static bool HandleNeutralCommand(ChatHandler* handler, Optional<bool> on)
    {
        Player* target = handler->getSelectedPlayerOrSelf();
        if (!target || handler->HasLowerSecurity(target, ObjectGuid::Empty))
            return false;

        if (on)
        {
            target->SetNeutral(*on);
            target->SaveToDB();
        }

        if (!sWorld->getBoolConfig(CONFIG_NEUTRAL_ENABLE))
            handler->SendSysMessage("Neutral characters are switched off in worldserver.conf (Neutral.Enable).");

        handler->PSendSysMessage("%s is %s.", handler->GetNameLink(target).c_str(), target->IsNeutral() ? "neutral" : "not neutral");
        return true;
    }
};

void AddSC_neutral_commandscript()
{
    new neutral_commandscript();
}
