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

#include "DBCDatabaseLoader.h"
#include "Common.h"
#include "DatabaseEnv.h"
#include "Errors.h"
#include "StringFormat.h"
#include <algorithm>
#include <cstring>

DBCDatabaseLoader::DBCDatabaseLoader(char const* tableName, char const* dbFormatString, char const* primaryKey, char const* dbcFormatString, std::vector<char*>& stringPool)
    : _sqlTableName(tableName), _formatString(dbFormatString), _indexName(primaryKey), _dbcFormat(dbcFormatString), _sqlIndexPos(0), _recordSize(0), _stringPool(stringPool)
{
    // Get sql index position
    int32 indexPos = -1;
    _recordSize = DBCFileLoader::GetFormatRecordSize(_dbcFormat, &indexPos);
    ASSERT(indexPos >= 0);
    ASSERT(_recordSize);

    uint32 uIndexPos = uint32(indexPos);
    char const* fmt = _formatString;
    while (uIndexPos)
    {
        switch (*fmt)
        {
            case FT_SQL_PRESENT:
                ++_sqlIndexPos;
                break;
            case FT_SQL_ABSENT:
                break;
            default:
                ABORT_MSG("Invalid DB format string for '%s'", tableName);
                break;
        }
        --uIndexPos;
        ++fmt;
    }
    ASSERT(*fmt == FT_SQL_PRESENT, "Index column not present in format string for '%s'", tableName);
}

static char const* nullStr = "";

// A failed query looks like an empty table, only a query that always returns a row can tell them apart
bool DBCDatabaseLoader::IsReadable() const
{
    std::string const query = Trinity::StringFormat("SELECT COUNT(*) FROM {}", _sqlTableName);
    return WorldDatabase.Query(query.c_str()) != nullptr;
}

std::string DBCDatabaseLoader::CheckResult(ResultSet& result, DBCLoadMode mode) const
{
    std::size_t const expected = std::count(_formatString, _formatString + strlen(_formatString), char(FT_SQL_PRESENT));
    if (result.GetFieldCount() != expected)
        return Trinity::StringFormat("table {} has {} columns, the server expects {}", _sqlTableName, result.GetFieldCount(), expected);

    // the query returns the largest id first
    uint32 const maxId = result.Fetch()[_sqlIndexPos].GetUInt32();
    if (maxId >= DBCFileLoader::GetIdLimit(mode))
        return Trinity::StringFormat("table {} has the invalid id {}", _sqlTableName, maxId);

    return "";
}

void DBCDatabaseLoader::GrowIndex(uint32& records, char**& indexTable, uint32 newSize)
{
    if (newSize <= records)
        return;

    char** newTable = new char*[newSize]();
    if (records)
        memcpy(newTable, indexTable, records * sizeof(char*));

    delete[] indexTable;
    indexTable = newTable;
    records = newSize;
}

char* DBCDatabaseLoader::Load(uint32& records, char**& indexTable, DBCLoadMode mode, std::string& error)
{
    ASSERT(strlen(_formatString) == strlen(_dbcFormat), "DB and DBC format strings do not have the same length for '%s'", _sqlTableName);

    std::string query = Trinity::StringFormat("SELECT * FROM {} ORDER BY {} DESC;", _sqlTableName, _indexName);

    // no error if empty set
    QueryResult result = WorldDatabase.Query(query.c_str());
    if (!result)
    {
        if (!IsReadable())
            error = Trinity::StringFormat("table {} can not be read", _sqlTableName);

        return nullptr;
    }

    error = CheckResult(*result, mode);
    if (!error.empty())
        return nullptr;

    GrowIndex(records, indexTable, (*result)[_sqlIndexPos].GetUInt32() + 1);

    std::unique_ptr<char[]> dataTable = std::make_unique<char[]>(result->GetRowCount() * _recordSize);
    char* record = dataTable.get();
    do
    {
        Field* fields = result->Fetch();
        uint32 const id = fields[_sqlIndexPos].GetUInt32();
        if (indexTable[id])
        {
            // The index already points to records of this block
            error = Trinity::StringFormat("id {} exists in the DBC file and in table {}", id, _sqlTableName);
            return dataTable.release();
        }

        FillRecord(fields, record);
        indexTable[id] = record;
        record += _recordSize;
    } while (result->NextRow());

    return dataTable.release();
}

void DBCDatabaseLoader::FillRecord(Field* fields, char* record)
{
    for (std::size_t i = 0; _dbcFormat[i]; ++i)
    {
        // An absent column leaves the zero the block was created with
        Field const* field = _formatString[i] == FT_SQL_PRESENT ? fields++ : nullptr;
        switch (_dbcFormat[i])
        {
            case FT_FLOAT:
                *reinterpret_cast<float*>(record) = field ? field->GetFloat() : 0.0f;
                record += sizeof(float);
                break;
            case FT_IND:
            case FT_INT:
                *reinterpret_cast<uint32*>(record) = field ? field->GetUInt32() : 0;
                record += sizeof(uint32);
                break;
            case FT_BYTE:
                *reinterpret_cast<uint8*>(record) = field ? field->GetUInt8() : 0;
                record += sizeof(uint8);
                break;
            case FT_STRING:
                *reinterpret_cast<char const**>(record) = field ? CloneStringToPool(field->GetString()) : nullStr;
                record += sizeof(char*);
                break;
            case FT_SORT:
                break;
            default:
                ASSERT(!field, "Unsupported data type '%c' marked present in table '%s'", _dbcFormat[i], _sqlTableName);
                break;
        }
    }
}

char* DBCDatabaseLoader::CloneStringToPool(std::string const& str)
{
    char* buf = new char[str.size() + 1];
    memcpy(buf, str.c_str(), str.size() + 1);
    _stringPool.push_back(buf);
    return buf;
}
