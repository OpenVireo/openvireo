/*
 *  Copyright (C) 2026 Bongani Mbigi
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 2 or (at your option)
 *  version 3 of the License.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef OPENVIREO_UNDOMOVE_H
#define OPENVIREO_UNDOMOVE_H

#include <QList>
#include <QString>
#include <QUuid>

class Database;
class Entry;
class Group;

/**
 * Where entries and groups were before they were moved, to put them back. Everything is kept by UUID and looked up
 * again, because a background sync can change the database in the meantime.
 *
 * Undoing is a new change that moves things back, saved and synced like any other.
 */
class UndoMove
{
public:
    struct Result
    {
        int restored = 0;
        // Put back somewhere else, because the group they came from is gone
        int relocated = 0;
        QList<QUuid> entries;
    };

    // Call these for everything that moves before moving any of it, so the positions are the original ones
    void add(const Entry* entry);
    void add(const Group* group);

    bool isEmpty() const;
    int count() const;
    bool isGroup() const;
    // Title or name of the first item
    QString name() const;

    // Items that no longer exist are skipped
    Result undo(Database* db) const;

private:
    struct Item
    {
        QUuid uuid;
        QUuid parent;
        QUuid previousParent;
        int position = 0;
        bool recycled = false;
    };

    static Group* findParent(Database* db, const Item& item, bool& relocated);

    QList<Item> m_entries;
    QList<Item> m_groups;
    QString m_name;
};

#endif // OPENVIREO_UNDOMOVE_H
