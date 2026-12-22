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

#include "LiveReloadDbc.h"
#include "LiveReloadDbcData.h"
#include "Log.h"
#include "StringFormat.h"
#include "World.h"
#include <algorithm>
#include <chrono>
#include <thread>

using namespace LiveReload;

namespace
{
    constexpr uint32 READ_ATTEMPTS = 3;
    constexpr std::chrono::milliseconds READ_RETRY_DELAY = std::chrono::milliseconds(50);
    constexpr std::size_t MAX_LISTED_IDS = 5;

    DBCFileInfo const* FindFileInfo(std::string const& name)
    {
        std::vector<DBCFileInfo> const& files = GetDBCFiles();
        auto itr = std::ranges::find_if(files, [&](DBCFileInfo const& file) { return name == file.Name; });
        return itr != files.end() ? &*itr : nullptr;
    }

    // The program that saved the file may still hold it for a moment
    std::string ReadFile(StagedFile& file)
    {
        std::string error;
        for (uint32 attempt = 0; attempt < READ_ATTEMPTS; ++attempt)
        {
            if (attempt)
                std::this_thread::sleep_for(READ_RETRY_DELAY);

            file.Fresh = file.Info->Store->CreateEmpty();
            if (LoadDBCFile(*file.Info, *file.Fresh, sWorld->GetDataPath(), error))
                return "";
        }

        return error;
    }

    std::string CheckRecordCount(StagedFile const& file)
    {
        DBCStorageBase const& live = *file.Info->Store;
        if (file.Info->RequiredId && !file.Fresh->HasEntry(file.Info->RequiredId))
            return Trinity::StringFormat("record {} is missing, the server would not start with this file", file.Info->RequiredId);

        if (!live.HasIndexColumn() && file.Fresh->GetNumRows() < live.GetNumRows())
            return Trinity::StringFormat("it has {} rows instead of {}, and the server finds rows by position", file.Fresh->GetNumRows(), live.GetNumRows());

        uint32 current = 0;
        for (uint32 id = 0; id < live.GetNumRows(); ++id)
            if (live.HasEntry(id) && !live.IsRemoved(id))
                ++current;

        if (file.Changes.Removed.size() * 2 > current)
            return Trinity::StringFormat("{} of {} records are gone, this looks like a damaged file", file.Changes.Removed.size(), current);

        return "";
    }

    std::string StageFile(std::string const& name, StagedFile& file, Report& report)
    {
        file.Info = FindFileInfo(name);
        if (!file.Info)
            return "the server does not load this file";

        std::string problem = ReadFile(file);
        if (!problem.empty())
            return problem;

        file.Changes = file.Info->Store->Compare(*file.Fresh);
        problem = CheckRecordCount(file);
        if (!problem.empty())
            return problem;

        KeepFixedValues(file, report);
        return "";
    }

    void Refuse(std::string const& name, std::string const& problem, Plan& plan, Report& report)
    {
        report.Refused(name + ": " + problem);
        plan.DbcFiles.erase(name);
    }

    // A refused file can take away records another one relies on, so the check starts over after each refusal
    bool RefuseOneBrokenFile(DbcStageData& data, Plan& plan, Report& report)
    {
        for (auto itr = data.Files.begin(); itr != data.Files.end(); ++itr)
        {
            std::string const problem = FindProblem(data, itr->second);
            if (problem.empty())
                continue;

            Refuse(itr->first, problem, plan, report);
            data.Files.erase(itr);
            return true;
        }

        return false;
    }

    void ReportFile(std::string const& name, DBCStorageChanges const& changes, Report& report)
    {
        report.Applied(Trinity::StringFormat("{}: {} changed, {} new", name, changes.Changed.size(), changes.Added.size()));
        if (!changes.Removed.empty())
            report.NeedsRestart(Trinity::StringFormat("{}: the removed records {} stay in memory", name, FormatIds(changes.Removed)));
    }
}

std::string LiveReload::FormatIds(std::vector<uint32> const& ids)
{
    std::string text;
    for (std::size_t i = 0; i < std::min(ids.size(), MAX_LISTED_IDS); ++i)
        text += (i ? ", " : "") + std::to_string(ids[i]);

    if (ids.size() > MAX_LISTED_IDS)
        text += Trinity::StringFormat(" and {} more", ids.size() - MAX_LISTED_IDS);

    return text;
}

std::vector<uint32> StagedFile::GetWrittenIds() const
{
    std::vector<uint32> ids = Changes.Changed;
    ids.insert(ids.end(), Changes.Added.begin(), Changes.Added.end());
    return ids;
}

StagedFile const* DbcStageData::Find(std::string const& file) const
{
    auto itr = Files.find(file);
    return itr != Files.end() ? &itr->second : nullptr;
}

bool DbcStageData::IsWritten(std::string const& file) const
{
    StagedFile const* staged = Find(file);
    return staged && (!staged->Changes.Changed.empty() || !staged->Changes.Added.empty());
}

bool DbcStageData::HasNewIds(std::string const& file) const
{
    StagedFile const* staged = Find(file);
    return staged && !staged->Changes.Added.empty();
}

DbcStage::DbcStage() : _data(std::make_unique<DbcStageData>()) { }

DbcStage::~DbcStage() = default;

std::vector<std::string> const& DbcStage::GetFileNames()
{
    static std::vector<std::string> const names = []
    {
        std::vector<std::string> result;
        for (DBCFileInfo const& file : GetDBCFiles())
            result.emplace_back(file.Name);

        return result;
    }();

    return names;
}

void DbcStage::Stage(Plan& plan, Report& report)
{
    std::set<std::string> const names = plan.DbcFiles;
    for (std::string const& name : names)
    {
        StagedFile file;
        std::string const problem = StageFile(name, file, report);
        if (!problem.empty())
            Refuse(name, problem, plan, report);
        else if (file.Changes.IsEmpty())
            report.Applied(name + ": nothing the server uses has changed");
        else
            _data->Files.emplace(name, std::move(file));
    }

    while (RefuseOneBrokenFile(*_data, plan, report));

    PlanFollowUps(*_data, plan, report);
}

bool DbcStage::IsEmpty() const
{
    return _data->Files.empty();
}

std::vector<uint32> DbcStage::GetChangedIds(std::string const& file) const
{
    StagedFile const* staged = _data->Find(file);
    return staged ? staged->GetWrittenIds() : std::vector<uint32>();
}

DBCStorageBase const* DbcStage::GetStagedStore(std::string const& file) const
{
    StagedFile const* staged = _data->Find(file);
    return staged ? staged->Fresh.get() : nullptr;
}

bool DbcStage::ChangesItemMods() const
{
    // The combat rating tables belong here because haste is taken off with the values of the moment
    static constexpr char const* files[] =
    {
        "GemProperties.dbc", "Item.dbc", "ItemRandomProperties.dbc", "ItemRandomSuffix.dbc", "ItemSet.dbc", "RandPropPoints.dbc",
        "ScalingStatDistribution.dbc", "ScalingStatValues.dbc", "SpellItemEnchantment.dbc", "SpellItemEnchantmentCondition.dbc",
        "gtCombatRatings.dbc", "gtOCTClassCombatRatingScalar.dbc"
    };

    return std::ranges::any_of(files, [&](char const* file) { return _data->IsWritten(file); });
}

void DbcStage::Commit(Report& report)
{
    std::set<std::string> names;
    for (auto& [name, file] : _data->Files)
    {
        MergeDBCFile(*file.Info, *file.Fresh, file.Changes);
        file.Fresh.reset();
        names.insert(name);
        ReportFile(name, file.Changes, report);
    }

    RebuildDBCContainers(names);
    RebuildManagers(*_data);
    ReportLimits(*_data, report);
}
