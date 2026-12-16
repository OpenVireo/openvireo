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

#include "UndoMove.h"

#include "core/Database.h"
#include "core/Entry.h"
#include "core/Group.h"
#include "core/Metadata.h"

#include <algorithm>

void UndoMove::add(const Entry* entry)
{
    Q_ASSERT(entry && entry->group());
    const auto* group = entry->group();
    if (isEmpty()) {
        m_name = entry->resolvePlaceholder(entry->title());
    }
    m_entries.append({entry->uuid(),
                      group->uuid(),
                      entry->previousParentGroupUuid(),
                      static_cast<int>(group->entries().indexOf(const_cast<Entry*>(entry))),
                      group->isRecycled()});
}

void UndoMove::add(const Group* group)
{
    Q_ASSERT(group && group->parentGroup());
    const auto* parent = group->parentGroup();
    if (isEmpty()) {
        m_name = group->name();
    }
    m_groups.append({group->uuid(),
                     parent->uuid(),
                     group->previousParentGroupUuid(),
                     static_cast<int>(parent->children().indexOf(const_cast<Group*>(group))),
                     parent->isRecycled()});
}

bool UndoMove::isEmpty() const
{
    return m_entries.isEmpty() && m_groups.isEmpty();
}

int UndoMove::count() const
{
    return static_cast<int>(m_entries.size() + m_groups.size());
}

bool UndoMove::isGroup() const
{
    return !m_groups.isEmpty();
}

QString UndoMove::name() const
{
    return m_name;
}

Group* UndoMove::findParent(Database* db, const Item& item, bool& relocated)
{
    auto* parent = db->rootGroup()->findGroupByUuid(item.parent);
    // Something taken out of the Recycle Bin goes back there, but nothing else ends up in it
    if (parent && (item.recycled || !parent->isRecycled())) {
        relocated = false;
        return parent;
    }
    relocated = true;
    auto* recycleBin = db->metadata()->recycleBin();
    return item.recycled && recycleBin ? recycleBin : db->rootGroup();
}

UndoMove::Result UndoMove::undo(Database* db) const
{
    Result result;
    const auto byPosition = [](const Item& a, const Item& b) { return a.position < b.position; };

    // In the order they were in, each item finds its old place again
    auto groups = m_groups;
    std::stable_sort(groups.begin(), groups.end(), byPosition);
    for (const auto& item : std::as_const(groups)) {
        auto* group = db->rootGroup()->findGroupByUuid(item.uuid);
        if (!group || group == db->rootGroup()) {
            continue;
        }
        bool relocated = false;
        auto* parent = findParent(db, item, relocated);
        if (group->findGroupByUuid(parent->uuid())) {
            // A sync moved the old parent into this group
            parent = db->rootGroup();
            relocated = true;
        }
        if (group->parentGroup() != parent) {
            const int last = static_cast<int>(parent->children().size());
            group->setParent(parent, relocated ? -1 : qBound(0, item.position, last), false);
        }
        group->setPreviousParentGroupUuid(item.previousParent);
        ++result.restored;
        result.relocated += relocated ? 1 : 0;
    }

    auto entries = m_entries;
    std::stable_sort(entries.begin(), entries.end(), byPosition);
    for (const auto& item : std::as_const(entries)) {
        auto* entry = db->rootGroup()->findEntryByUuid(item.uuid);
        if (!entry) {
            continue;
        }
        bool relocated = false;
        auto* parent = findParent(db, item, relocated);
        if (entry->group() != parent) {
            entry->setGroup(parent, false);
            if (!relocated) {
                parent->moveEntryTo(entry, item.position);
            }
        }
        entry->setPreviousParentGroupUuid(item.previousParent);
        ++result.restored;
        result.relocated += relocated ? 1 : 0;
        result.entries.append(item.uuid);
    }
    return result;
}
