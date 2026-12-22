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
Name: livereload_commandscript
%Complete: 100
Comment: Control of the live reload of world tables and DBC files
Category: commandscripts
EndScriptData */

#include "ScriptMgr.h"
#include "Chat.h"
#include "LiveReloadMgr.h"
#include "RBAC.h"

using namespace Trinity::ChatCommands;

class livereload_commandscript : public CommandScript
{
public:
    livereload_commandscript() : CommandScript("livereload_commandscript") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable liveReloadCommandTable =
        {
            { "status", HandleStatusCommand, rbac::RBAC_PERM_COMMAND_RELOAD_ALL, Console::Yes },
            { "pause",  HandlePauseCommand,  rbac::RBAC_PERM_COMMAND_RELOAD_ALL, Console::Yes },
            { "resume", HandleResumeCommand, rbac::RBAC_PERM_COMMAND_RELOAD_ALL, Console::Yes },
            { "now",    HandleNowCommand,    rbac::RBAC_PERM_COMMAND_RELOAD_ALL, Console::Yes },
        };
        static ChatCommandTable commandTable =
        {
            { "livereload", liveReloadCommandTable },
        };
        return commandTable;
    }

    static bool HandleStatusCommand(ChatHandler* handler)
    {
        for (std::string const& line : sLiveReloadMgr->GetStatus())
            handler->SendSysMessage(line);

        return true;
    }

    static bool HandlePauseCommand(ChatHandler* handler)
    {
        sLiveReloadMgr->SetPaused(true);
        handler->SendSysMessage("Live reload is paused. Changes are kept until .livereload resume.");
        return true;
    }

    static bool HandleResumeCommand(ChatHandler* handler)
    {
        sLiveReloadMgr->SetPaused(false);
        handler->SendSysMessage("Live reload is running.");
        return true;
    }

    static bool HandleNowCommand(ChatHandler* handler, std::string const& tableOrFile)
    {
        if (!sLiveReloadMgr->Request(tableOrFile))
        {
            handler->PSendSysMessage("Live reload is off or does not know '%s'.", tableOrFile.c_str());
            handler->SetSentErrorMessage(true);
            return false;
        }

        handler->PSendSysMessage("'%s' will be reloaded.", tableOrFile.c_str());
        return true;
    }
};

void AddSC_livereload_commandscript()
{
    new livereload_commandscript();
}
