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

#ifndef DBCSTORE_H
#define DBCSTORE_H

#include "Common.h"
#include "DBCStorageIterator.h"
#include "Errors.h"
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <cstring>

enum class DBCLoadMode;

/// The records in which a freshly read store differs from the one in use
struct DBCStorageChanges
{
    std::vector<uint32> Changed;
    std::vector<uint32> Added;
    std::vector<uint32> Removed;                            // only those that were not reported before

    bool IsEmpty() const { return Changed.empty() && Added.empty() && Removed.empty(); }
};

/// What happens to a record that is already in use when a new version of it arrives
enum class DBCMergeMode
{
    Overwrite,                                              // everyone sees the new values
    Replace                                                 // whoever holds the old record keeps its old values
};

/// Interface class for common access
class TC_SHARED_API DBCStorageBase
{
    public:
        DBCStorageBase(char const* fmt);
        virtual ~DBCStorageBase();

        DBCStorageBase(DBCStorageBase const& right) = delete;
        DBCStorageBase& operator=(DBCStorageBase const& right) = delete;

        char const* GetFormat() const { return _fileFormat; }
        uint32 GetFieldCount() const { return _fieldCount; }
        uint32 GetNumRows() const { return _indexTableSize; }
        /// Without an index column the position of a row is its id
        bool HasIndexColumn() const;
        bool HasEntry(uint32 id) const { return id < _indexTableSize && GetIndexTable()[id]; }
        virtual uint32 GetRecordSize() const = 0;

        /// Creates a store of the same type without any records
        virtual std::unique_ptr<DBCStorageBase> CreateEmpty() const = 0;

        bool Load(char const* path, DBCLoadMode mode, std::string& error);
        bool LoadStringsFrom(char const* path, DBCLoadMode mode, std::string& error);
        bool LoadFromDB(char const* table, char const* format, char const* index, DBCLoadMode mode, std::string& error);

        /// Remembers the records as they were read. Needed for a store whose records the server edits,
        /// or every edited record would count as a difference between the file and the server.
        void KeepOriginals();

        DBCStorageChanges Compare(DBCStorageBase const& fresh) const;

        /// Takes over the changed and added records of fresh. Records that vanished stay in memory and can still
        /// be looked up. Pointers to records and strings handed out before stay valid.
        void Merge(DBCStorageBase const& fresh, DBCStorageChanges const& changes, DBCMergeMode mode);

        /// True for a record that is still in memory but no longer in the file
        bool IsRemoved(uint32 id) const { return _removed.contains(id); }

    protected:
        virtual char**& GetIndexTable() = 0;
        char* const* GetIndexTable() const { return const_cast<DBCStorageBase*>(this)->GetIndexTable(); }

        void GrowIndex(uint32 size);
        void KeepOriginal(uint32 id);
        char const* GetOriginal(uint32 id) const;

        uint32 _fieldCount;
        char const* _fileFormat;
        char* _dataTable;
        std::vector<char*> _stringPool;                     // strings, and records that did not come from the file at startup
        uint32 _indexTableSize;
        uint32 _fileRowCount;
        bool _keepOriginals;
        std::unordered_map<uint32, std::vector<char>> _originals;
        std::unordered_set<uint32> _removed;
        std::unordered_set<uint32> _external;               // records that came from a script, no file has them
};

template <class T>
class DBCStorage : public DBCStorageBase
{
    public:
        typedef DBCStorageIterator<T> iterator;

        explicit DBCStorage(char const* fmt) : DBCStorageBase(fmt)
        {
            _indexTable.AsT = nullptr;
        }

        ~DBCStorage()
        {
            delete[] reinterpret_cast<char*>(_indexTable.AsT);
        }

        T const* LookupEntry(uint32 id) const { return (id >= _indexTableSize) ? nullptr : _indexTable.AsT[id]; }
        T const* AssertEntry(uint32 id) const { return ASSERT_NOTNULL(LookupEntry(id)); }

        /// The record as it was read, before the server edited it. Only useful after KeepOriginals.
        T const* LookupOriginal(uint32 id) const { return reinterpret_cast<T const*>(GetOriginal(id)); }

#ifdef ELUNA
        void SetEntry(uint32 id, T* t)
        {
            GrowIndex(id + 1);
            if (T* entry = _indexTable.AsT[id])
            {
                // The record may be part of a larger block and objects may point to it
                KeepOriginal(id);
                *entry = *t;
                delete t;
            }
            else
            {
                _indexTable.AsT[id] = t;
                _external.insert(id);
            }
        }
#endif

        uint32 GetRecordSize() const override { return sizeof(T); }
        std::unique_ptr<DBCStorageBase> CreateEmpty() const override { return std::make_unique<DBCStorage<T>>(GetFormat()); }

        /// All records that are still in the file, for code that builds lookup tables
        std::vector<T const*> GetCurrentRecords() const { return GetRecords(false); }
        std::vector<T const*> GetRemovedRecords() const { return GetRecords(true); }

        iterator begin() { return iterator(_indexTable.AsT, _indexTableSize); }
        iterator end() { return iterator(_indexTable.AsT, _indexTableSize, _indexTableSize); }

    protected:
        char**& GetIndexTable() override { return _indexTable.AsChar; }

    private:
        std::vector<T const*> GetRecords(bool removed) const
        {
            std::vector<T const*> records;
            for (uint32 id = 0; id < _indexTableSize; ++id)
                if (T const* entry = _indexTable.AsT[id])
                    if (IsRemoved(id) == removed)
                        records.push_back(entry);

            return records;
        }

        union
        {
            T** AsT;
            char** AsChar;
        }
        _indexTable;

        friend class UnitTestDataLoader;
};

#endif
