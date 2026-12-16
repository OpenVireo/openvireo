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

#include "TestGuiUndo.h"

#include "config-keepassx-tests.h"
#include "core/Config.h"
#include "core/Entry.h"
#include "core/Group.h"
#include "core/Metadata.h"
#include "core/UndoMove.h"
#include "crypto/Crypto.h"
#include "gui/Application.h"
#include "gui/DatabaseTabWidget.h"
#include "gui/DatabaseWidget.h"
#include "gui/MessageBox.h"
#include "gui/PasswordWidget.h"
#include "gui/entry/EntryView.h"
#include "gui/group/GroupModel.h"
#include "gui/group/GroupView.h"
#include "gui/remote/SyncTokenStore.h"
#include "gui/vault/VaultResponsive.h"
#include "gui/vault/VaultSnackbar.h"

#include <QAbstractButton>
#include <QAction>
#include <QLineEdit>
#include <QMimeData>
#include <QTest>

int main(int argc, char* argv[])
{
    Application app(argc, argv);
    app.setApplicationName("OpenVireo");
    app.setApplicationVersion(KEEPASSXC_VERSION);
    app.setQuitOnLastWindowClosed(false);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    app.applyTheme();
    Vault::setLayoutForTests(Vault::Layout::Wide);
    TestGuiUndo tc;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tc, argc, argv);
}

void TestGuiUndo::initTestCase()
{
    SyncTokenStore::setBackend(SyncTokenStore::createMemoryBackend());
    QVERIFY(Crypto::init());
    Config::createConfigFromFile(TemporaryFile::createTempConfigFile(), TemporaryFile::createTempConfigFile());
    QLocale::setDefault(QLocale::c());
    Application::bootstrap();
    config()->set(Config::AutoSaveOnExit, false);
    config()->set(Config::UpdateCheckMessageShown, true);
    config()->set(Config::Security_QuickUnlock, false);
    config()->set(Config::UseAtomicSaves, false);
    config()->set(Config::GUI_ShowExpiredEntriesOnDatabaseUnlock, false);
    config()->set(Config::Account_StartMode, "local");

    m_mainWindow.reset(new MainWindow());
    m_mainWindow->setAllowScreenCapture(true);
    m_mainWindow->resize(1180, 720);
    m_mainWindow->show();
}

void TestGuiUndo::init()
{
    config()->set(Config::AutoSaveAfterEveryChange, false);
    QVERIFY(m_dbFile.copyFromFile(QDir(KEEPASSX_TEST_DATA_DIR).absoluteFilePath("NewDatabase.kdbx")));
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    tabs->addDatabaseTab(m_dbFile.fileName(), false, "a");
    m_dbWidget = tabs->currentDatabaseWidget();
    QVERIFY(m_dbWidget);
    QTRY_VERIFY(!m_dbWidget->isLocked());
    m_db = m_dbWidget->database();
    m_snackbar = m_dbWidget->findChild<VaultSnackbar*>("vaultSnackbar");
    QVERIFY(m_snackbar);
    m_snackbar->setAnimate(false);

    m_work = new Group();
    m_work->setUuid(QUuid::createUuid());
    m_work->setName("Work");
    m_work->setParent(m_db->rootGroup(), 0);
    m_shared = new Group();
    m_shared->setUuid(QUuid::createUuid());
    m_shared->setName("Shared");
    m_shared->setParent(m_db->rootGroup(), 1);
    for (const auto* title : {"One", "Two", "Three", "Four", "Five"}) {
        addEntry(m_work, title);
    }
    m_dbWidget->groupView()->setCurrentGroup(m_work);
    m_mainWindow->activateWindow();
    QApplication::processEvents();
}

void TestGuiUndo::cleanup()
{
    MessageBox::setNextAnswer(MessageBox::NoButton);
    if (m_dbWidget) {
        m_dbWidget->database()->markAsClean();
        m_db.reset();
        m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget")->closeCurrentDatabaseTab();
        QApplication::processEvents();
        delete m_dbWidget.data();
    }
}

void TestGuiUndo::cleanupTestCase()
{
    m_mainWindow.reset();
}

Entry* TestGuiUndo::addEntry(Group* group, const QString& title)
{
    auto* entry = new Entry();
    entry->setUuid(QUuid::createUuid());
    entry->setTitle(title);
    entry->setGroup(group);
    return entry;
}

QStringList TestGuiUndo::titles(const Group* group) const
{
    QStringList result;
    for (const auto* entry : group->entries()) {
        result << entry->title();
    }
    return result;
}

void TestGuiUndo::selectEntries(const QList<Entry*>& entries)
{
    auto* view = m_dbWidget->entryView();
    view->selectionModel()->clearSelection();
    for (auto* entry : entries) {
        view->selectionModel()->select(view->indexFromEntry(entry),
                                       QItemSelectionModel::Select | QItemSelectionModel::Rows);
    }
    view->setFocus();
}

void TestGuiUndo::recycle(const QList<Entry*>& entries)
{
    selectEntries(entries);
    m_dbWidget->deleteSelectedEntries();
}

QAbstractButton* TestGuiUndo::undoButton() const
{
    for (auto* button : m_snackbar->findChildren<QAbstractButton*>()) {
        if (button->text() == "Undo" && button->isVisible()) {
            return button;
        }
    }
    return nullptr;
}

void TestGuiUndo::pressUndoShortcut()
{
    auto* focus = qApp->focusWidget();
    QTest::keyClick(focus ? focus : m_mainWindow.data(), Qt::Key_Z, Qt::ControlModifier);
}

void TestGuiUndo::drop(const QString& format, const QList<QUuid>& uuids, Group* target, int row)
{
    QByteArray encoded;
    QDataStream stream(&encoded, QIODevice::WriteOnly);
    for (const auto& uuid : uuids) {
        stream << m_db->uuid() << uuid;
    }
    QMimeData data;
    data.setData(format, encoded);
    auto* model = qobject_cast<GroupModel*>(m_dbWidget->groupView()->model());
    QVERIFY(model->dropMimeData(&data, Qt::MoveAction, row, 0, model->index(target)));
}

void TestGuiUndo::testRecycleEntries()
{
    const auto before = titles(m_work);
    const auto entries = m_work->entries();

    // No dialog: an unanswered one would block the test
    recycle({entries[1]});
    QCOMPARE(m_db->metadata()->recycleBin()->entries().size(), 1);
    QCOMPARE(m_snackbar->text(), QString("Moved \"Two\" to the Recycle Bin."));
    QVERIFY(m_snackbar->accessibleName().contains("to undo"));
    QVERIFY(undoButton());
    undoButton()->click();
    QCOMPARE(titles(m_work), before);
    QVERIFY(m_db->metadata()->recycleBin()->entries().isEmpty());
    QVERIFY(entries[1]->previousParentGroupUuid().isNull());
    // The result stays, without a button
    QVERIFY(m_snackbar->isVisible());
    QCOMPARE(m_snackbar->text(), QString("Undone."));
    QVERIFY(!undoButton());
    QCOMPARE(m_dbWidget->currentSelectedEntry(), entries[1]);
    // The list shows the same order as the group
    auto* view = m_dbWidget->entryView();
    QCOMPARE(view->model()->rowCount(), 5);

    // Several, not next to each other and selected out of order
    recycle({entries[4], entries[0], entries[2]});
    QCOMPARE(titles(m_work), QStringList({"Two", "Four"}));
    QCOMPARE(m_db->metadata()->recycleBin()->entries().size(), 3);
    QCOMPARE(m_snackbar->text(), QString("Moved 3 entries to the Recycle Bin."));
    undoButton()->click();
    QCOMPARE(titles(m_work), before);
}

void TestGuiUndo::testShortcut()
{
    const auto before = titles(m_work);
    recycle({m_work->entries().at(3)});
    QTRY_VERIFY(m_dbWidget->entryView()->hasFocus());
    pressUndoShortcut();
    QCOMPARE(titles(m_work), before);

    // Once only
    pressUndoShortcut();
    QCOMPARE(titles(m_work), before);

    // Not after the message has gone
    recycle({m_work->entries().at(3)});
    m_dbWidget->hideMessage();
    QVERIFY(!m_snackbar->isVisible());
    pressUndoShortcut();
    QCOMPARE(m_work->entries().size(), 4);

    // Not while typing
    recycle({m_work->entries().at(0)});
    QCOMPARE(m_work->entries().size(), 3);
    QLineEdit field(m_mainWindow.data());
    field.show();
    field.setFocus();
    QTRY_VERIFY(field.hasFocus());
    QTest::keyClicks(&field, "abc");
    pressUndoShortcut();
    QVERIFY(field.text() != QString("abc"));
    QCOMPARE(m_work->entries().size(), 3);
    QVERIFY(undoButton());
}

void TestGuiUndo::testRecycleGroup()
{
    auto* child = new Group();
    child->setUuid(QUuid::createUuid());
    child->setName("Child");
    child->setParent(m_work);
    addEntry(child, "Nested");
    const auto order = m_db->rootGroup()->children();

    m_dbWidget->groupView()->setCurrentGroup(m_work);
    m_dbWidget->deleteGroup();
    QVERIFY(m_work->isRecycled());
    QCOMPARE(m_snackbar->text(), QString("Moved the group \"Work\" to the Recycle Bin."));
    undoButton()->click();
    QCOMPARE(m_work->parentGroup(), m_db->rootGroup());
    QCOMPARE(m_db->rootGroup()->children().mid(0, order.size()), order);
    QCOMPARE(child->parentGroup(), m_work.data());
    QCOMPARE(titles(child), QStringList({"Nested"}));
    QVERIFY(m_work->previousParentGroupUuid().isNull());
}

void TestGuiUndo::testRestoreFromBin()
{
    auto* entry = m_work->entries().at(0);
    recycle({entry});
    auto* bin = m_db->metadata()->recycleBin();
    m_dbWidget->groupView()->setCurrentGroup(bin);
    selectEntries({entry});
    m_dbWidget->restoreSelectedEntries();
    QCOMPARE(entry->group(), m_work.data());
    QCOMPARE(m_snackbar->text(), QString("Restored \"One\" to \"Work\"."));

    undoButton()->click();
    QCOMPARE(entry->group(), bin);
    // It still knows where it came from, so it can be restored again
    QCOMPARE(entry->previousParentGroup(), m_work.data());
    selectEntries({entry});
    m_dbWidget->restoreSelectedEntries();
    QCOMPARE(entry->group(), m_work.data());
}

void TestGuiUndo::testDragEntries()
{
    const auto before = titles(m_work);
    const auto entries = m_work->entries();
    drop("application/x-keepassx-entry", {entries[3]->uuid(), entries[1]->uuid()}, m_shared);
    QCOMPARE(m_shared->entries().size(), 2);
    QVERIFY(m_snackbar->text().contains("\"Shared\""));
    undoButton()->click();
    QCOMPARE(titles(m_work), before);
    QVERIFY(m_shared->entries().isEmpty());
}

void TestGuiUndo::testDragGroup()
{
    const auto order = m_db->rootGroup()->children();
    drop("application/x-keepassx-group", {m_work->uuid()}, m_shared);
    QCOMPARE(m_work->parentGroup(), m_shared.data());
    QCOMPARE(m_snackbar->text(), QString("Moved the group \"Work\" to \"Shared\"."));
    undoButton()->click();
    QCOMPARE(m_db->rootGroup()->children(), order);
    m_dbWidget->hideMessage();

    // Another place in the same parent isn't a move to another group
    drop("application/x-keepassx-group", {m_work->uuid()}, m_db->rootGroup(), 2);
    QVERIFY(!undoButton());
}

void TestGuiUndo::testNewerMoveReplacesOlder()
{
    const auto entries = m_work->entries();
    recycle({entries[0]});
    recycle({entries[1]});
    undoButton()->click();
    QVERIFY(entries[0]->isRecycled());
    QCOMPARE(entries[1]->group(), m_work.data());
    QVERIFY(!undoButton());
}

void TestGuiUndo::testOtherMessageEndsUndo()
{
    recycle({m_work->entries().at(0)});
    m_dbWidget->showErrorMessage("Something failed.");
    QVERIFY(!undoButton());
    m_dbWidget->undoLastMove();
    QCOMPARE(m_work->entries().size(), 4);
}

void TestGuiUndo::testLockEndsUndo()
{
    recycle({m_work->entries().at(0)});
    MessageBox::setNextAnswer(MessageBox::Discard);
    QVERIFY(m_dbWidget->lock());
    QVERIFY(!undoButton());
    // Nothing happens to the locked database
    m_dbWidget->undoLastMove();
    QVERIFY(m_dbWidget->isLocked());
}

void TestGuiUndo::testAutoSave()
{
    QVERIFY(m_dbWidget->save());
    const auto before = titles(m_work);
    config()->set(Config::AutoSaveAfterEveryChange, true);

    // The save after the change must not take the message away
    recycle({m_work->entries().at(0)});
    QTRY_VERIFY(!m_db->isModified());
    QVERIFY(undoButton());

    undoButton()->click();
    QCOMPARE(titles(m_work), before);
    QTRY_VERIFY(!m_db->isModified());

    auto saved = QSharedPointer<Database>::create(m_dbFile.fileName());
    QVERIFY(saved->open(m_db->key()));
    auto* work = saved->rootGroup()->findGroupByUuid(m_work->uuid());
    QVERIFY(work);
    QCOMPARE(titles(work), before);
}

void TestGuiUndo::testMissingParentAndEntries()
{
    // A sync can take away the old group or the entry while the message shows
    const auto entries = m_work->entries();
    recycle({entries[0]});
    delete m_work.data();
    undoButton()->click();
    QCOMPARE(entries[0]->group(), m_db->rootGroup());
    QCOMPARE(m_snackbar->messageType(), VaultInfoBar::Warning);

    m_dbWidget->groupView()->setCurrentGroup(m_shared);
    auto* first = addEntry(m_shared, "First");
    auto* second = addEntry(m_shared, "Second");
    recycle({first, second});
    delete first;
    undoButton()->click();
    QCOMPARE(titles(m_shared), QStringList({"Second"}));
    QVERIFY(m_snackbar->text().contains("1 of 2"));

    recycle({second});
    delete second;
    undoButton()->click();
    QVERIFY(m_snackbar->text().startsWith("Nothing was restored"));

    // The old group was put in the Recycle Bin: an undo must not leave the entry in there
    auto* third = addEntry(m_shared, "Third");
    UndoMove move;
    move.add(third);
    m_db->recycleEntry(third);
    m_db->recycleGroup(m_shared);
    const auto result = move.undo(m_db.data());
    QCOMPARE(result.relocated, 1);
    QCOMPARE(third->group(), m_db->rootGroup());

    // The old parent was moved into the group itself
    auto* a = new Group();
    a->setUuid(QUuid::createUuid());
    a->setParent(m_db->rootGroup());
    auto* b = new Group();
    b->setUuid(QUuid::createUuid());
    b->setParent(a);
    UndoMove groupMove;
    groupMove.add(b);
    b->setParent(m_db->rootGroup());
    a->setParent(b);
    QCOMPARE(groupMove.undo(m_db.data()).relocated, 1);
    QCOMPARE(b->parentGroup(), m_db->rootGroup());
    QCOMPARE(a->parentGroup(), b);
}

void TestGuiUndo::testMarkupInTitle()
{
    auto* entry = addEntry(m_work, "<b>Bank</b> & co");
    recycle({entry});
    QVERIFY(m_snackbar->accessibleName().contains("\"<b>Bank</b> & co\""));
    undoButton()->click();
    QCOMPARE(entry->group(), m_work.data());
}

void TestGuiUndo::testPermanentDeleteStillAsks()
{
    auto* entry = m_work->entries().at(0);
    recycle({entry});
    m_dbWidget->groupView()->setCurrentGroup(m_db->metadata()->recycleBin());
    m_dbWidget->hideMessage();

    MessageBox::setNextAnswer(MessageBox::Cancel);
    recycle({entry});
    QVERIFY(entry->isRecycled());
    MessageBox::setNextAnswer(MessageBox::Delete);
    recycle({entry});
    QVERIFY(m_db->metadata()->recycleBin()->entries().isEmpty());
    QVERIFY(!undoButton());
}
