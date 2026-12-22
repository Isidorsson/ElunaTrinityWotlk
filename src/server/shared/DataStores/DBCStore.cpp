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

#include "DBCStore.h"
#include "DBCDatabaseLoader.h"
#include <algorithm>
#include <string_view>

namespace
{
    /// A stretch of plain bytes or one string pointer in a record
    struct RecordPart
    {
        uint32 Offset = 0;
        uint32 Size = 0;
        bool IsString = false;
    };

    std::vector<RecordPart> GetRecordParts(char const* format)
    {
        std::vector<RecordPart> parts;
        uint32 offset = 0;
        for (; *format; ++format)
        {
            char const field[] = { *format, '\0' };
            uint32 const size = DBCFileLoader::GetFormatRecordSize(field);
            if (!size)
                continue;

            bool const isString = *format == FT_STRING;
            if (!isString && !parts.empty() && !parts.back().IsString)
                parts.back().Size += size;
            else
                parts.push_back({ offset, size, isString });

            offset += size;
        }

        return parts;
    }

    std::string_view GetString(char const* record, RecordPart const& part)
    {
        char const* text = *reinterpret_cast<char const* const*>(record + part.Offset);
        return text ? std::string_view(text) : std::string_view();
    }

    bool IsSamePart(char const* left, char const* right, RecordPart const& part)
    {
        if (part.IsString)
            return GetString(left, part) == GetString(right, part);

        return !memcmp(left + part.Offset, right + part.Offset, part.Size);
    }

    bool IsSameRecord(char const* left, char const* right, std::vector<RecordPart> const& parts)
    {
        for (RecordPart const& part : parts)
            if (!IsSamePart(left, right, part))
                return false;

        return true;
    }

    /// Copies a record. Strings that stay the same keep their address, the others are appended to strings.
    /// Without a buffer nothing is copied. Returns the size of the appended strings.
    std::size_t CopyRecord(char* target, char const* source, bool hasOldRecord, std::vector<RecordPart> const& parts, char* strings)
    {
        static char const emptyString[] = "";

        std::size_t size = 0;
        for (RecordPart const& part : parts)
        {
            if (!part.IsString)
            {
                if (strings)
                    memcpy(target + part.Offset, source + part.Offset, part.Size);
                continue;
            }

            if (hasOldRecord && IsSamePart(target, source, part))
                continue;

            std::string_view const text = GetString(source, part);
            char const* copy = emptyString;
            if (!text.empty())
            {
                if (strings)
                {
                    copy = strings + size;
                    memcpy(strings + size, text.data(), text.size());
                    strings[size + text.size()] = '\0';
                }
                size += text.size() + 1;
            }

            if (strings)
                *reinterpret_cast<char const**>(target + part.Offset) = copy;
        }

        return size;
    }
}

DBCStorageBase::DBCStorageBase(char const* fmt) : _fieldCount(0), _fileFormat(fmt), _dataTable(nullptr), _indexTableSize(0),
    _fileRowCount(0), _keepOriginals(false)
{
}

DBCStorageBase::~DBCStorageBase()
{
    delete[] _dataTable;
    for (char* strings : _stringPool)
        delete[] strings;
}

bool DBCStorageBase::HasIndexColumn() const
{
    int32 indexPos = -1;
    DBCFileLoader::GetFormatRecordSize(_fileFormat, &indexPos);
    return indexPos >= 0;
}

bool DBCStorageBase::Load(char const* path, DBCLoadMode mode, std::string& error)
{
    DBCFileLoader dbc;
    // Check if load was sucessful, only then continue
    if (!dbc.Load(path, _fileFormat, mode, &error))
        return false;

    _fieldCount = dbc.GetCols();
    _fileRowCount = dbc.GetNumRows();

    // load raw non-string data
    _dataTable = dbc.AutoProduceData(_fileFormat, _indexTableSize, GetIndexTable());

    // load strings from dbc data
    if (char* stringBlock = dbc.AutoProduceStrings(_fileFormat, _dataTable, _fileRowCount))
        _stringPool.push_back(stringBlock);

    return true;
}

bool DBCStorageBase::LoadStringsFrom(char const* path, DBCLoadMode mode, std::string& error)
{
    // DBC must be already loaded using Load
    if (!GetIndexTable())
        return false;

    DBCFileLoader dbc;
    // Check if load was successful, only then continue
    if (!dbc.Load(path, _fileFormat, mode, &error))
        return false;

    // load strings from another locale dbc data
    if (char* stringBlock = dbc.AutoProduceStrings(_fileFormat, _dataTable, _fileRowCount))
        _stringPool.push_back(stringBlock);

    return true;
}

bool DBCStorageBase::LoadFromDB(char const* table, char const* format, char const* index, DBCLoadMode mode, std::string& error)
{
    error.clear();
    DBCDatabaseLoader loader(table, format, index, _fileFormat, _stringPool);
    char* records = loader.Load(_indexTableSize, GetIndexTable(), mode, error);
    _stringPool.push_back(records);
    return error.empty();
}

void DBCStorageBase::GrowIndex(uint32 size)
{
    if (size <= _indexTableSize)
        return;

    char** newTable = new char*[size]();
    char**& indexTable = GetIndexTable();
    if (_indexTableSize)
        memcpy(newTable, indexTable, _indexTableSize * sizeof(char*));

    delete[] reinterpret_cast<char*>(indexTable);
    indexTable = newTable;
    _indexTableSize = size;
}

void DBCStorageBase::KeepOriginals()
{
    _keepOriginals = true;
    for (uint32 id = 0; id < _indexTableSize; ++id)
        if (HasEntry(id))
            KeepOriginal(id);
}

void DBCStorageBase::KeepOriginal(uint32 id)
{
    char const* record = GetIndexTable()[id];
    _originals.try_emplace(id, record, record + GetRecordSize());
}

char const* DBCStorageBase::GetOriginal(uint32 id) const
{
    if (auto itr = _originals.find(id); itr != _originals.end())
        return itr->second.data();

    return HasEntry(id) ? GetIndexTable()[id] : nullptr;
}

DBCStorageChanges DBCStorageBase::Compare(DBCStorageBase const& fresh) const
{
    ASSERT(_fileFormat == fresh._fileFormat);

    std::vector<RecordPart> const parts = GetRecordParts(_fileFormat);
    DBCStorageChanges changes;
    for (uint32 id = 0; id < std::max(_indexTableSize, fresh._indexTableSize); ++id)
    {
        if (!fresh.HasEntry(id))
        {
            if (HasEntry(id) && !IsRemoved(id) && !_external.contains(id))
                changes.Removed.push_back(id);
        }
        else if (!HasEntry(id) || IsRemoved(id))
            changes.Added.push_back(id);
        else if (!IsSameRecord(GetOriginal(id), fresh.GetIndexTable()[id], parts))
            changes.Changed.push_back(id);
    }

    return changes;
}

void DBCStorageBase::Merge(DBCStorageBase const& fresh, DBCStorageChanges const& changes, DBCMergeMode mode)
{
    ASSERT(_fileFormat == fresh._fileFormat);

    std::vector<uint32> ids = changes.Changed;
    ids.insert(ids.end(), changes.Added.begin(), changes.Added.end());

    GrowIndex(fresh._indexTableSize);
    char** indexTable = GetIndexTable();

    std::vector<RecordPart> const parts = GetRecordParts(_fileFormat);
    uint32 const recordSize = GetRecordSize();
    std::size_t newRecords = 0;
    std::size_t stringSize = 1;                             // CopyRecord needs a buffer even if there are no strings
    for (uint32 id : ids)
    {
        if (!indexTable[id] || mode == DBCMergeMode::Replace)
            ++newRecords;

        stringSize += CopyRecord(indexTable[id], fresh.GetIndexTable()[id], indexTable[id] != nullptr, parts, nullptr);
    }

    // Both blocks and the strings they replace stay in memory until shutdown, anything may point to them
    char* records = _stringPool.emplace_back(new char[newRecords * recordSize]);
    char* strings = _stringPool.emplace_back(new char[stringSize]);
    for (uint32 id : ids)
    {
        char* record = indexTable[id];
        bool const hasOldRecord = record != nullptr;
        if (!hasOldRecord || mode == DBCMergeMode::Replace)
        {
            if (hasOldRecord)
                memcpy(records, record, recordSize);

            record = records;
            records += recordSize;
        }

        strings += CopyRecord(record, fresh.GetIndexTable()[id], hasOldRecord, parts, strings);
        indexTable[id] = record;

        _removed.erase(id);
        _external.erase(id);
        _originals.erase(id);
        if (_keepOriginals)
            KeepOriginal(id);
    }

    _removed.insert(changes.Removed.begin(), changes.Removed.end());
}
