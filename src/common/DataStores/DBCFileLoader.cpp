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

#include "DBCFileLoader.h"
#include "Errors.h"
#include <algorithm>
#include <stdio.h>
#include <string.h>

namespace
{
    constexpr uint32 DBC_MAGIC = 0x43424457;                // 'WDBC'
    constexpr std::size_t DBC_HEADER_SIZE = 5 * sizeof(uint32);

    bool IsByteField(char type)
    {
        return type == FT_BYTE || type == FT_NA_BYTE;
    }

    bool IsUnusedField(char type)
    {
        return type == FT_NA || type == FT_NA_BYTE;
    }

    bool IsIndexField(char type)
    {
        return type == FT_IND || type == FT_SORT;
    }
}

DBCFileLoader::DBCFileLoader() : recordSize(0), recordCount(0), fieldCount(0), stringSize(0), fileSize(0), data(nullptr), stringTable(nullptr) { }

DBCFileLoader::~DBCFileLoader() = default;

bool DBCFileLoader::Load(char const* filename, char const* fmt, DBCLoadMode mode /*= DBCLoadMode::Tolerant*/, std::string* error /*= nullptr*/)
{
    Clear();

    std::string problem = ReadFile(filename);
    if (problem.empty())
        problem = ParseHeader(fmt, mode);
    if (problem.empty())
        problem = CheckRecords(fmt, mode);
    if (problem.empty())
        return true;

    Clear();
    if (error)
        *error = std::move(problem);

    return false;
}

void DBCFileLoader::Clear()
{
    recordSize = recordCount = fieldCount = stringSize = 0;
    fieldsOffset.clear();
    file.reset();
    fileSize = 0;
    data = nullptr;
    stringTable = nullptr;
}

// Reads everything at once: an editor cannot replace a file that is still open here
std::string DBCFileLoader::ReadFile(char const* filename)
{
    FILE* f = fopen(filename, "rb");
    if (!f)
        return "the file is missing or can not be opened";

    fseek(f, 0, SEEK_END);
    long const size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < long(DBC_HEADER_SIZE))
    {
        fclose(f);
        return "the file is too short for a DBC file";
    }

    fileSize = std::size_t(size);
    file = std::make_unique<unsigned char[]>(fileSize);
    bool const complete = fread(file.get(), fileSize, 1, f) == 1;
    fclose(f);

    return complete ? "" : "the file could not be read to its end";
}

std::string DBCFileLoader::ParseHeader(char const* fmt, DBCLoadMode mode)
{
    uint32 header[5];
    static_assert(sizeof(header) == DBC_HEADER_SIZE);
    memcpy(header, file.get(), DBC_HEADER_SIZE);
    for (uint32& value : header)
        EndianConvert(value);

    if (header[0] != DBC_MAGIC)
        return "the file does not start with WDBC";

    recordCount = header[1];
    fieldCount = header[2];
    recordSize = header[3];
    stringSize = header[4];

    std::size_t const expectedFields = strlen(fmt);
    if (fieldCount != expectedFields)
        return "the file has " + std::to_string(fieldCount) + " fields, the server expects " + std::to_string(expectedFields);

    uint64 const contentSize = uint64(recordCount) * recordSize + stringSize;
    if (!contentSize)
        return "the file is empty";

    uint64 const expectedSize = DBC_HEADER_SIZE + contentSize;
    if (fileSize < expectedSize || (mode == DBCLoadMode::Strict && fileSize != expectedSize))
        return "the file size does not match its header, it is damaged or not completely written";

    data = file.get() + DBC_HEADER_SIZE;
    stringTable = data + std::size_t(recordCount) * recordSize;
    if (mode == DBCLoadMode::Strict && GetTerminatedStringSize() != stringSize)
        return "the text block at the end of the file is damaged";

    return "";
}

std::string DBCFileLoader::CheckRecords(char const* fmt, DBCLoadMode mode)
{
    uint32 offset = 0;
    for (uint32 i = 0; i < fieldCount; ++i)
    {
        fieldsOffset.push_back(offset);
        offset += IsByteField(fmt[i]) ? sizeof(uint8) : sizeof(uint32);

        // Unused fields may lie outside, PowerDisplay.dbc has byte fields the format counts as four bytes
        if (!IsUnusedField(fmt[i]) && offset > recordSize)
            return "the records are too short for the fields the server reads";
    }

    uint32 const idLimit = GetIdLimit(mode);
    uint32 const textLimit = GetTerminatedStringSize();
    for (uint32 field = 0; field < fieldCount; ++field)
    {
        bool const isIndex = IsIndexField(fmt[field]);
        if (!isIndex && fmt[field] != FT_STRING)
            continue;

        uint32 const limit = isIndex ? idLimit : textLimit;
        for (uint32 row = 0; row < recordCount; ++row)
        {
            uint32 const value = getRecord(row).getUInt(field);
            if (value >= limit)
                return "row " + std::to_string(row) + (isIndex ? " has the invalid id " : " has the invalid text offset ") + std::to_string(value);
        }
    }

    return "";
}

// A text that starts behind the last terminator has no end
uint32 DBCFileLoader::GetTerminatedStringSize() const
{
    uint32 size = stringSize;
    while (size && stringTable[size - 1] != '\0')
        --size;

    return size;
}

DBCFileLoader::Record DBCFileLoader::getRecord(size_t id)
{
    ASSERT(data);
    return Record(*this, data + id * recordSize);
}

uint32 DBCFileLoader::GetFormatRecordSize(char const* format, int32* index_pos)
{
    uint32 recordsize = 0;
    int32 i = -1;
    for (uint32 x = 0; format[x]; ++x)
    {
        switch (format[x])
        {
            case FT_FLOAT:
                recordsize += sizeof(float);
                break;
            case FT_INT:
                recordsize += sizeof(uint32);
                break;
            case FT_STRING:
                recordsize += sizeof(char*);
                break;
            case FT_SORT:
                i = x;
                break;
            case FT_IND:
                i = x;
                recordsize += sizeof(uint32);
                break;
            case FT_BYTE:
                recordsize += sizeof(uint8);
                break;
            case FT_NA:
            case FT_NA_BYTE:
                break;
            case FT_LOGIC:
                ABORT_MSG("Attempted to load DBC files that do not have field types that match what is in the core. Check DBCfmt.h or your DBC files.");
                break;
            default:
                ABORT_MSG("Unknown field format character in DBCfmt.h");
                break;
        }
    }

    if (index_pos)
        *index_pos = i;

    return recordsize;
}

char* DBCFileLoader::AutoProduceData(char const* format, uint32& records, char**& indexTable)
{
    /*
    format STRING, NA, FLOAT, NA, INT <=>
    struct{
    char* field0,
    float field1,
    int field2
    }entry;

    this func will generate  entry[rows] data;
    */

    typedef char* ptr;
    if (strlen(format) != fieldCount)
        return nullptr;

    //get struct size and index pos
    int32 i;
    uint32 recordsize = GetFormatRecordSize(format, &i);

    if (i >= 0)
    {
        uint32 maxi = 0;
        //find max index
        for (uint32 y = 0; y < recordCount; ++y)
        {
            uint32 ind = getRecord(y).getUInt(i);
            if (ind > maxi)
                maxi = ind;
        }

        ++maxi;
        records = maxi;
        indexTable = new ptr[maxi];
        memset(indexTable, 0, maxi * sizeof(ptr));
    }
    else
    {
        records = recordCount;
        indexTable = new ptr[recordCount];
    }

    char* dataTable = new char[recordCount * recordsize];

    uint32 offset = 0;

    for (uint32 y = 0; y < recordCount; ++y)
    {
        if (i >= 0)
            indexTable[getRecord(y).getUInt(i)] = &dataTable[offset];
        else
            indexTable[y] = &dataTable[offset];

        for (uint32 x=0; x < fieldCount; ++x)
        {
            switch (format[x])
            {
                case FT_FLOAT:
                    *((float*)(&dataTable[offset])) = getRecord(y).getFloat(x);
                    offset += sizeof(float);
                    break;
                case FT_IND:
                case FT_INT:
                    *((uint32*)(&dataTable[offset])) = getRecord(y).getUInt(x);
                    offset += sizeof(uint32);
                    break;
                case FT_BYTE:
                    *((uint8*)(&dataTable[offset])) = getRecord(y).getUInt8(x);
                    offset += sizeof(uint8);
                    break;
                case FT_STRING:
                    *((char**)(&dataTable[offset])) = nullptr;   // will replace non-empty or "" strings in AutoProduceStrings
                    offset += sizeof(char*);
                    break;
                case FT_LOGIC:
                    ABORT_MSG("Attempted to load DBC files that do not have field types that match what is in the core. Check DBCfmt.h or your DBC files.");
                    break;
                case FT_NA:
                case FT_NA_BYTE:
                case FT_SORT:
                    break;
                default:
                    ABORT_MSG("Unknown field format character in DBCfmt.h");
                    break;
            }
        }
    }

    return dataTable;
}

char* DBCFileLoader::AutoProduceStrings(char const* format, char* dataTable, uint32 rows)
{
    if (strlen(format) != fieldCount)
        return nullptr;

    char* stringPool = new char[stringSize];
    memcpy(stringPool, stringTable, stringSize);

    uint32 offset = 0;

    for (uint32 y = 0, count = std::min(rows, recordCount); y < count; ++y)
    {
        for (uint32 x = 0; x < fieldCount; ++x)
        {
            switch (format[x])
            {
                case FT_FLOAT:
                    offset += sizeof(float);
                    break;
                case FT_IND:
                case FT_INT:
                    offset += sizeof(uint32);
                    break;
                case FT_BYTE:
                    offset += sizeof(uint8);
                    break;
                case FT_STRING:
                {
                    // fill only not filled entries
                    char** slot = (char**)(&dataTable[offset]);
                    if (!*slot || !**slot)
                    {
                        const char * st = getRecord(y).getString(x);
                        *slot = stringPool + (st - (char const*)stringTable);
                    }
                    offset += sizeof(char*);
                    break;
                 }
                 case FT_LOGIC:
                     ABORT_MSG("Attempted to load DBC files that does not have field types that match what is in the core. Check DBCfmt.h or your DBC files.");
                     break;
                 case FT_NA:
                 case FT_NA_BYTE:
                 case FT_SORT:
                     break;
                 default:
                     ABORT_MSG("Unknown field format character in DBCfmt.h");
                     break;
            }
        }
    }

    return stringPool;
}
