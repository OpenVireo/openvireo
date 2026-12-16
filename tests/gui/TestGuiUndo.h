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

#ifndef OPENVIREO_TESTGUIUNDO_H
#define OPENVIREO_TESTGUIUNDO_H

#include "gui/MainWindow.h"
#include "util/TemporaryFile.h"

#include <QPointer>

class Database;
class DatabaseWidget;
class Entry;
class Group;
class QAbstractButton;
class VaultSnackbar;

// Undo for moves: the Recycle Bin, restoring from it, and drags between groups
class TestGuiUndo : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();
    void cleanupTestCase();

    void testRecycleEntries();
    void testShortcut();
    void testRecycleGroup();
    void testRestoreFromBin();
    void testDragEntries();
    void testDragGroup();
    void testNewerMoveReplacesOlder();
    void testOtherMessageEndsUndo();
    void testLockEndsUndo();
    void testAutoSave();
    void testMissingParentAndEntries();
    void testMarkupInTitle();
    void testPermanentDeleteStillAsks();

private:
    Entry* addEntry(Group* group, const QString& title);
    QStringList titles(const Group* group) const;
    void selectEntries(const QList<Entry*>& entries);
    void recycle(const QList<Entry*>& entries);
    QAbstractButton* undoButton() const;
    void pressUndoShortcut();
    void drop(const QString& format, const QList<QUuid>& uuids, Group* target, int row = -1);

    QScopedPointer<MainWindow> m_mainWindow;
    QPointer<DatabaseWidget> m_dbWidget;
    QSharedPointer<Database> m_db;
    QPointer<VaultSnackbar> m_snackbar;
    QPointer<Group> m_work;
    QPointer<Group> m_shared;
    TemporaryFile m_dbFile;
};

#endif // OPENVIREO_TESTGUIUNDO_H
