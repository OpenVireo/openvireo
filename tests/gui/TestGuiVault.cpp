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

#include "TestGuiVault.h"

#include "config-keepassx-tests.h"
#include "config-keepassx.h"
#include "core/Config.h"
#include "core/CustomData.h"
#include "core/Database.h"
#include "core/EntryAttachments.h"
#include "core/EntryAttributes.h"
#include "core/Group.h"
#include "core/KdbxImport.h"
#include "core/Metadata.h"
#include "core/Totp.h"
#include "crypto/Crypto.h"
#include "gui/AboutDialog.h"
#ifdef KPXC_FEATURE_BROWSER
#include "browser/BrowserAccessControlDialog.h"
#include "browser/BrowserKeyAssociationDialog.h"
#include "browser/BrowserPasskeysConfirmationDialog.h"
#endif
#include "gui/Application.h"
#include "gui/ApplicationSettingsWidget.h"
#include "gui/CategoryListWidget.h"
#include "gui/DatabaseTabWidget.h"
#include "gui/DatabaseWidget.h"
#include "gui/FileDialog.h"
#include "gui/MainWindow.h"
#include "gui/MessageBox.h"
#include "gui/PasswordGeneratorWidget.h"
#include "gui/PasswordWidget.h"
#include "gui/SearchWidget.h"
#include "gui/TotpSetupDialog.h"
#include "gui/entry/EditEntryWidget.h"
#include "gui/entry/EntryAttachmentsWidget.h"
#include "gui/entry/EntryListItemDelegate.h"
#include "gui/entry/EntryView.h"
#include "gui/group/GroupModel.h"
#include "gui/group/GroupView.h"
#include "gui/reports/ReportsDialog.h"
#include "gui/styles/FluentTheme.h"
#include "gui/vault/EntryDetailCard.h"
#include "gui/vault/VaultControls.h"
#include "gui/vault/VaultDialog.h"
#include "gui/vault/VaultEditShell.h"
#include "gui/vault/VaultEntryEditCard.h"
#include "gui/vault/VaultImportModal.h"
#include "gui/vault/VaultModal.h"
#include "gui/vault/VaultNewDatabaseModal.h"
#include "gui/vault/VaultPanes.h"
#include "gui/vault/VaultResponsive.h"
#include "gui/vault/VaultSettingsModal.h"
#include "gui/vault/VaultTable.h"
#include "gui/vault/VaultWidgets.h"
#include "gui/vault/VaultWindowFrame.h"
#include "gui/wizard/ImportWizard.h"

#include <components/basicinput/HyperlinkButton.h>
#include <components/dialogs_flyouts/ContentDialog.h>
#include <components/status_info/InfoBar.h>
#include <components/textfields/AutoSuggestBox.h>
#include <components/windowing/TitleBar.h>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTest>
#include <QTimer>
#include <QToolBar>

int main(int argc, char* argv[])
{
    Application app(argc, argv);
    app.setApplicationName("OpenVireo");
    app.setApplicationVersion(KEEPASSXC_VERSION);
    app.setQuitOnLastWindowClosed(false);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    app.applyTheme();
    // The window can be narrower than the wide layout on CI screens; TestGuiVault covers the others
    Vault::setLayoutForTests(Vault::Layout::Wide);
    QTEST_DISABLE_KEYPAD_NAVIGATION
    TestGuiVault tc;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tc, argc, argv);
}

namespace
{
    bool hasLabelWithText(QWidget* parent, const QString& text)
    {
        for (auto* label : parent->findChildren<QLabel*>()) {
            if (label->isVisibleTo(parent) && label->text() == text) {
                return true;
            }
        }
        return false;
    }

    QWidget* topLevelNamed(const QString& name)
    {
        for (auto* widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() == name && widget->isVisible()) {
                return widget;
            }
        }
        return nullptr;
    }
} // namespace

namespace
{
    // Screenshot themes: light, dark, and the light-on-dark high-contrast scheme whatever the system uses
    void applyScreenshotTheme(const QString& theme)
    {
        if (theme == QLatin1String("highcontrast")) {
            const auto colors = FluentTheme::highContrastColors(true);
            FluentTheme::applyHighContrast(colors);
        } else {
            config()->set(Config::GUI_ApplicationTheme, theme);
            kpxcApp->applyTheme();
        }
        QApplication::processEvents();
    }
} // namespace

void TestGuiVault::initTestCase()
{
    QVERIFY(Crypto::init());
    // A temporary local config too, so databases opened by a developer's own build don't reopen here
    Config::createConfigFromFile(TemporaryFile::createTempConfigFile(), TemporaryFile::createTempConfigFile());
    QLocale::setDefault(QLocale::c());
    Application::bootstrap();

    config()->set(Config::AutoSaveAfterEveryChange, false);
    config()->set(Config::AutoSaveOnExit, false);
    config()->set(Config::UpdateCheckMessageShown, true);
    config()->set(Config::Security_QuickUnlock, false);
    config()->set(Config::GUI_ShowExpiredEntriesOnDatabaseUnlock, false);

    // Today's local experience, without the account start screen

    config()->set(Config::Account_StartMode, "local");

    m_mainWindow.reset(new MainWindow());
    // Screenshots need capture allowed, and offscreen windows can't block it anyway
    m_mainWindow->setAllowScreenCapture(true);
    m_tabWidget = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    m_mainWindow->resize(1180, 720);
    m_mainWindow->show();
    m_mainWindow->activateWindow();
    QApplication::processEvents();

    QVERIFY(m_dbFile.copyFromFile(QDir(KEEPASSX_TEST_DATA_DIR).absoluteFilePath("NewDatabase.kdbx")));
    fileDialog()->setNextFileName(m_dbFile.fileName());
    m_mainWindow->findChild<QAction*>("actionDatabaseOpen")->trigger();
    QApplication::processEvents();

    m_dbWidget = m_tabWidget->currentDatabaseWidget();
    auto* openWidget = m_dbWidget->findChild<QWidget*>("databaseOpenWidget");
    QVERIFY(openWidget);
    auto* editPassword = openWidget->findChild<PasswordWidget*>("editPassword")->findChild<QLineEdit*>("passwordEdit");
    QVERIFY(editPassword);
    editPassword->setFocus();
    QTest::keyClicks(editPassword, "a");
    QTest::keyClick(editPassword, Qt::Key_Enter);
    QTRY_VERIFY(!m_dbWidget->isLocked());
    m_db = m_dbWidget->database();

    populate();
    selectGroup(m_workGroup);
}

void TestGuiVault::cleanupTestCase()
{
    m_db->markAsClean();
    MessageBox::setNextAnswer(MessageBox::No);
    m_mainWindow->findChild<QAction*>("actionDatabaseClose")->trigger();
    QApplication::processEvents();
    MessageBox::setNextAnswer(MessageBox::NoButton);
    m_dbFile.remove();
}

// Example content matching the Vault Index concept: a Work group with a TOTP
// entry, an expired entry and a weak password
void TestGuiVault::populate()
{
    m_workGroup = new Group();
    m_workGroup->setUuid(QUuid::createUuid());
    m_workGroup->setName("Work");
    m_workGroup->setParent(m_db->rootGroup());

    auto addEntry = [this](const QString& title, const QString& username, const QString& url, const QString& password) {
        auto* entry = new Entry();
        entry->setUuid(QUuid::createUuid());
        entry->setTitle(title);
        entry->setUsername(username);
        entry->setUrl(url);
        entry->setPassword(password);
        entry->setGroup(m_workGroup);
        return entry;
    };

    m_github = addEntry("GitHub", "bongani", "https://github.com/login", "c7#Lq9!vRz2@pWm8xKe4");
    m_github->setTotp(Totp::createSettings("JBSWY3DPEHPK3PXP"));
    m_github->setTags("work;2fa");
    m_github->setNotes("Recovery codes are attached. Passkey also registered on the YubiKey.");
    addEntry("Atlassian Cloud", "bongani@example.com", "https://id.atlassian.com", "Vt8$kq2#Nw5!zRp7Lc");
    auto* vpn = addEntry("Home VPN", "bongani", "https://vpn.home.lan", "Mx4!qZ8#tR2wLp6v");
    vpn->setExpires(true);
    vpn->setExpiryTime(QDateTime::currentDateTimeUtc().addDays(-3));
    addEntry("Postgres (staging)", "app_rw", "db-staging.acme.internal:5432", "staging1");
    addEntry("Slack - Acme", "bongani@acme.example", "https://acme.slack.com", "Hq7#vN3!pX9zKt2w");
    addEntry("Docker Hub", "bongani", "https://hub.docker.com", "Rz5!mK8#wQ2tVp4x");
}

void TestGuiVault::selectGroup(Group* group)
{
    auto* groupView = m_dbWidget->findChild<GroupView*>("groupView");
    groupView->setCurrentGroup(group);
    QApplication::processEvents();
}

VaultEntryEditCard* TestGuiVault::entryEditCard() const
{
    // New entries are edited in a modal over the window, so look beyond the database widget
    return m_mainWindow->findChild<VaultEntryEditCard*>("vaultEntryEditCard");
}

void TestGuiVault::selectEntry(Entry* entry)
{
    auto* entryView = m_dbWidget->findChild<EntryView*>("entryView");
    entryView->setCurrentEntry(entry);
    QApplication::processEvents();
}

void TestGuiVault::testLayout()
{
    QVERIFY(m_dbWidget->findChild<VaultNavPane*>());
    QVERIFY(m_dbWidget->findChild<VaultCommandBar*>());
    QVERIFY(m_dbWidget->findChild<EntryDetailCard*>());

    // Commands sit next to the entries, not in a toolbar; search is in the header
    QVERIFY(!m_mainWindow->findChild<QToolBar*>());
    auto* header = m_mainWindow->findChild<VaultHeaderBar*>();
    QVERIFY(header);
    QVERIFY(header->isVisible());
    QVERIFY(header->findChild<SearchWidget*>("SearchWidget"));
}

void TestGuiVault::testResponsiveLayout()
{
    // Lay out again as if the window were resized past a breakpoint
    auto relayout = [this](Vault::Layout layout) {
        Vault::setLayoutForTests(layout);
        const auto size = m_mainWindow->size();
        m_mainWindow->resize(size.width() + 1, size.height());
        QApplication::processEvents();
        m_mainWindow->resize(size);
        QApplication::processEvents();
    };
    // The other tests expect the wide layout, also when a check here fails
    auto restore = qScopeGuard([relayout] { relayout(Vault::Layout::Wide); });
    selectGroup(m_workGroup);
    selectEntry(m_github);

    auto* navPane = m_dbWidget->findChild<VaultNavPane*>();
    auto* groupView = m_dbWidget->findChild<GroupView*>("groupView");
    auto* entryView = m_dbWidget->findChild<EntryView*>("entryView");
    auto* details = m_dbWidget->findChild<EntryDetailCard*>();
    auto* groupsButton = m_dbWidget->findChild<QAbstractButton*>("vaultGroupsButton");
    auto* backButton = m_dbWidget->findChild<QAbstractButton*>("vaultBackButton");
    auto* newEntry = m_dbWidget->findChild<QAbstractButton*>("vaultNewEntryButton");
    auto* newEntryIcon = m_dbWidget->findChild<QAbstractButton*>("vaultNewEntryIconButton");
    auto* header = m_mainWindow->findChild<VaultHeaderBar*>();
    QVERIFY(navPane && groupView && entryView && details && groupsButton && backButton && newEntry && newEntryIcon);

    // Medium: the groups fold into the title, which opens them over the entries
    relayout(Vault::Layout::Medium);
    QVERIFY(!navPane->isVisible());
    QVERIFY(groupsButton->isVisible());
    QVERIFY(entryView->isVisible());
    QVERIFY(details->isVisible());
    QVERIFY(!header->isNarrow());
    auto* flyout = m_dbWidget->findChild<VaultGroupsFlyout*>();
    QVERIFY(flyout);
    QTest::mouseClick(groupsButton, Qt::LeftButton);
    QTRY_VERIFY(flyout->isVisible());
    QVERIFY(navPane->isVisible());
    QVERIFY(flyout->isAncestorOf(navPane));
    QVERIFY(flyout->panelRect().width() > 0);

    // Picking a group closes them
    const auto groupRect = groupView->visualRect(groupView->currentIndex());
    QTest::mouseClick(groupView->viewport(), Qt::LeftButton, {}, groupRect.center());
    QTRY_VERIFY(!flyout->isVisible());

    // So does Escape, without closing the database
    QTest::mouseClick(groupsButton, Qt::LeftButton);
    QTRY_VERIFY(flyout->isVisible());
    QTest::keyClick(groupView, Qt::Key_Escape);
    QTRY_VERIFY(!flyout->isVisible());
    QCOMPARE(m_tabWidget->currentDatabaseWidget(), m_dbWidget.data());

    // Narrow: one pane at a time, search on its own row
    relayout(Vault::Layout::Narrow);
    QVERIFY(header->isNarrow());
    QVERIFY(entryView->isVisible());
    QVERIFY(!details->isVisible());
    QVERIFY(newEntryIcon->isVisible());
    QVERIFY(!newEntry->isVisible());
    QVERIFY(!backButton->isVisible());

    // Picking an entry shows its details, with the captions above the values
    selectEntry(m_github);
    QTest::mouseClick(
        entryView->viewport(), Qt::LeftButton, {}, entryView->visualRect(entryView->currentIndex()).center());
    QTRY_VERIFY(details->isVisible());
    QVERIFY(!entryView->isVisible());
    QVERIFY(backButton->isVisible());
    QVERIFY(!newEntryIcon->isVisible());
    for (auto* row : details->findChildren<VaultFieldRow*>()) {
        // Rows of a previous entry linger until deleted later
        if (row->isVisibleTo(details)) {
            QVERIFY(row->isStacked());
        }
    }

    // Back returns to the list
    QTest::mouseClick(backButton, Qt::LeftButton);
    QTRY_VERIFY(entryView->isVisible());
    QVERIFY(!details->isVisible());

    // Wide again: all three panes, as before
    relayout(Vault::Layout::Wide);
    QVERIFY(!header->isNarrow());
    QVERIFY(navPane->isVisible());
    QVERIFY(!flyout->isVisible());
    QVERIFY(!flyout->isAncestorOf(navPane));
    QVERIFY(!groupsButton->isVisible());
    QVERIFY(entryView->isVisible());
    QVERIFY(details->isVisible());
    QVERIFY(newEntry->isVisible());
    for (auto* row : details->findChildren<VaultFieldRow*>()) {
        // Rows of a previous entry linger until deleted later
        if (row->isVisibleTo(details)) {
            QVERIFY(!row->isStacked());
        }
    }
}

void TestGuiVault::testEntryListMode()
{
    auto* entryView = m_dbWidget->findChild<EntryView*>("entryView");
    // One two-line row per entry: no header, and only the title column, which the delegate draws
    QVERIFY(entryView->header()->isHidden());
    for (int column = 0; column < entryView->model()->columnCount(); ++column) {
        QCOMPARE(entryView->isColumnHidden(column), column != EntryModel::Title);
    }
    QVERIFY(qobject_cast<EntryListItemDelegate*>(entryView->itemDelegateForColumn(EntryModel::Title)));
    QCOMPARE(entryView->model()->rowCount(), 6);
}

void TestGuiVault::testDetailCardFollowsSelection()
{
    auto* card = m_dbWidget->findChild<EntryDetailCard*>();
    selectEntry(m_github);
    QTRY_VERIFY(hasLabelWithText(card, "GitHub"));
    QVERIFY(hasLabelWithText(card, "bongani"));
    QVERIFY(hasLabelWithText(card, "https://github.com/login"));
    // Passwords stay hidden by default
    QVERIFY(!hasLabelWithText(card, m_github->password()));

    // Edits show up without reselecting
    m_github->setUsername("bongani-dev");
    QTRY_VERIFY(hasLabelWithText(card, "bongani-dev"));
    m_github->setUsername("bongani");
}

void TestGuiVault::testDetailCardAttributes()
{
    auto* card = m_dbWidget->findChild<EntryDetailCard*>();
    auto findButton = [card](const QString& toolTip) -> QAbstractButton* {
        for (auto* button : card->findChildren<QAbstractButton*>()) {
            if (button->toolTip() == toolTip && button->isVisible()) {
                return button;
            }
        }
        return nullptr;
    };

    // No custom attributes, no section
    selectEntry(m_github);
    QTRY_VERIFY(hasLabelWithText(card, "GitHub"));
    QVERIFY(!hasLabelWithText(card, "Additional attributes"));

    m_github->attributes()->set("Account ID", "acme-4821");
    m_github->attributes()->set("Recovery PIN", "735190", true);
    // New rows show on the next event loop pass
    QTRY_VERIFY(hasLabelWithText(card, "Recovery PIN"));
    QVERIFY(hasLabelWithText(card, "Additional attributes"));
    QVERIFY(hasLabelWithText(card, "Account ID"));
    QVERIFY(hasLabelWithText(card, "acme-4821"));
    // TOTP is stored as custom attributes but keeps its own row
    QVERIFY(!hasLabelWithText(card, "otp"));
    // Protected values stay hidden until revealed
    QVERIFY(!hasLabelWithText(card, "735190"));
    QVERIFY(!findButton("Show Account ID"));

    QAbstractButton* reveal = nullptr;
    QTRY_VERIFY((reveal = findButton("Show Recovery PIN")));
    QTest::mouseClick(reveal, Qt::LeftButton);
    QTRY_VERIFY(hasLabelWithText(card, "735190"));
    QTRY_VERIFY((reveal = findButton("Hide Recovery PIN")));
    QTest::mouseClick(reveal, Qt::LeftButton);
    QTRY_VERIFY(!hasLabelWithText(card, "735190"));

    // Copy puts the real value on the clipboard, protected or not
    QAbstractButton* copy = nullptr;
    QTRY_VERIFY((copy = findButton("Copy Recovery PIN")));
    QTest::mouseClick(copy, Qt::LeftButton);
    QCOMPARE(QApplication::clipboard()->text(), QString("735190"));

    m_github->attributes()->remove("Account ID");
    m_github->attributes()->remove("Recovery PIN");
    QTRY_VERIFY(!hasLabelWithText(card, "Additional attributes"));
}

void TestGuiVault::testCommandBar()
{
    auto* commandBar = m_dbWidget->findChild<VaultCommandBar*>();
    QVERIFY(hasLabelWithText(commandBar, "Work"));
    QVERIFY(hasLabelWithText(commandBar, "6 entries"));

    // New Entry opens the entry editor, same as the toolbar action
    auto* newEntry = commandBar->findChild<QAbstractButton*>("vaultNewEntryButton");
    QVERIFY(newEntry);
    QVERIFY(newEntry->isEnabled());
    QTest::mouseClick(newEntry, Qt::LeftButton);
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditEntryMode);
    auto* buttonBox = entryEditCard()->editor()->buttonBox();
    QVERIFY(buttonBox);
    QTest::mouseClick(buttonBox->button(QDialogButtonBox::Cancel), Qt::LeftButton);
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
}

void TestGuiVault::testEditEntryInPlace()
{
    selectGroup(m_workGroup);
    selectEntry(m_github);
    auto* card = entryEditCard();
    auto* details = m_dbWidget->findChild<EntryDetailCard*>();
    auto* entryView = m_dbWidget->findChild<EntryView*>("entryView");
    auto* navPane = m_dbWidget->findChild<VaultNavPane*>();
    QVERIFY(card);
    QVERIFY(!card->isVisible());

    m_dbWidget->switchToEntryEdit();
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditEntryMode);
    QVERIFY(m_dbWidget->isEntryEditActive());
    QVERIFY(!m_dbWidget->isEntryViewActive());
    QCOMPARE(m_dbWidget->currentSelectedEntry(), m_github.data());

    // The editor takes the detail card's place; the groups and the list stay in view but wait
    QVERIFY(card->isVisible());
    QVERIFY(!details->isVisible());
    QVERIFY(entryView->isVisible());
    QVERIFY(!entryView->isEnabled());
    QVERIFY(navPane->isVisible());
    QVERIFY(!navPane->isEnabled());
    QVERIFY(m_dbWidget->isAncestorOf(card));

    // Cancel and Save replace the entry commands in the command bar, and there is no Apply since saving
    // returns to the details
    auto* commandBar = m_dbWidget->findChild<VaultCommandBar*>();
    auto* save = commandBar->findChild<QAbstractButton*>("vaultEditSaveButton");
    QVERIFY(save->isVisible());
    QVERIFY(commandBar->findChild<QAbstractButton*>("vaultEditCancelButton")->isVisible());
    QVERIFY(!commandBar->findChild<QAbstractButton*>("vaultNewEntryButton")->isVisible());
    QApplication::processEvents();
    auto* bar = card->findChild<VaultButtonBar*>();
    for (auto* button : bar->findChildren<QAbstractButton*>(Qt::FindDirectChildrenOnly)) {
        QVERIFY(!button->isVisible());
    }

    auto* title = card->findChild<QLineEdit*>("titleEdit");
    title->setText("GitHub Enterprise");
    QTest::mouseClick(save, Qt::LeftButton);
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
    QCOMPARE(m_github->title(), QString("GitHub Enterprise"));
    QVERIFY(details->isVisible());
    QVERIFY(!card->isVisible());
    QVERIFY(entryView->isEnabled());
    QVERIFY(navPane->isEnabled());
    QVERIFY(!save->isVisible());
    QVERIFY(commandBar->findChild<QAbstractButton*>("vaultNewEntryButton")->isVisible());
    QTRY_VERIFY(hasLabelWithText(details, "GitHub Enterprise"));
    m_github->setTitle("GitHub");
}

void TestGuiVault::testNewEntryInPlace()
{
    selectGroup(m_workGroup);
    const auto entriesBefore = m_workGroup->entries().size();
    auto* card = entryEditCard();
    auto* details = m_dbWidget->findChild<EntryDetailCard*>();
    auto* commandBar = m_dbWidget->findChild<VaultCommandBar*>();
    QTest::mouseClick(commandBar->findChild<QAbstractButton*>("vaultNewEntryButton"), Qt::LeftButton);
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditEntryMode);
    QVERIFY(m_dbWidget->isEntryEditActive());

    // A new entry is edited in place, like an existing one, with Cancel and Save in the command bar
    QVERIFY(m_dbWidget->isAncestorOf(card));
    QVERIFY(card->isVisible());
    QVERIFY(!details->isVisible());
    QVERIFY(card->findChild<QLabel*>("vaultEditSubtitle")->isVisible());
    auto* save = commandBar->findChild<QAbstractButton*>("vaultEditSaveButton");
    auto* cancel = commandBar->findChild<QAbstractButton*>("vaultEditCancelButton");
    QVERIFY(save->isVisible());
    QVERIFY(cancel->isVisible());
    // The window's focus, which holds even while another app is active
    QTRY_COMPARE(m_mainWindow->focusWidget(), card->findChild<QLineEdit*>("titleEdit"));

    // Every group shows from the start, and a new entry picks a type
    auto* notes = card->findChild<QPlainTextEdit*>("notesEdit");
    QVERIFY(notes->isVisible());
    QVERIFY(card->findChild<QWidget*>("tagsList")->isVisible());
    QVERIFY(card->findChild<QWidget*>("vaultEditExpiryChoices")->isVisible());
    QVERIFY(card->findChild<QWidget*>("vaultEditTypes")->isVisible());
    QVERIFY(card->findChild<QAbstractButton*>("vaultEditType_login")->isChecked());

    // The title follows the site until the user types one
    auto* title = card->findChild<QLineEdit*>("titleEdit");
    auto* url = card->findChild<QLineEdit*>("urlEdit");
    QTest::keyClicks(url, "https://www.example.org/login");
    QCOMPARE(title->text(), QString("example.org"));
    title->setText("Example");
    QTest::keyClicks(url, "/");
    QCOMPARE(title->text(), QString("Example"));
    notes->setPlainText("Created in place");

    QTest::mouseClick(save, Qt::LeftButton);
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
    QCOMPARE(m_workGroup->entries().size(), entriesBefore + 1);
    auto* created = m_dbWidget->currentSelectedEntry();
    QVERIFY(created);
    QCOMPARE(created->title(), QString("Example"));
    QCOMPARE(created->url(), QString("https://www.example.org/login/"));
    QCOMPARE(created->notes(), QString("Created in place"));

    // Editing it shows no type chips: a type only picks what a new entry starts with
    m_dbWidget->switchToEntryEdit();
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditEntryMode);
    QVERIFY(!card->findChild<QWidget*>("vaultEditTypes")->isVisible());
    QTest::mouseClick(card->editor()->buttonBox()->button(QDialogButtonBox::Cancel), Qt::LeftButton);
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
    delete created;
    QCOMPARE(m_workGroup->entries().size(), entriesBefore);

    // Setting a new entry aside, with Cancel or Escape, leaves nothing behind
    for (bool escape : {false, true}) {
        QTest::mouseClick(commandBar->findChild<QAbstractButton*>("vaultNewEntryButton"), Qt::LeftButton);
        QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditEntryMode);
        if (escape) {
            QTest::keyClick(card->findChild<QLineEdit*>("titleEdit"), Qt::Key_Escape);
        } else {
            QTest::mouseClick(cancel, Qt::LeftButton);
        }
        QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
        QVERIFY(m_dbWidget->isAncestorOf(card));
        QCOMPARE(m_workGroup->entries().size(), entriesBefore);
    }
}

void TestGuiVault::testEditorFields()
{
    selectGroup(m_workGroup);
    const auto entriesBefore = m_workGroup->entries().size();
    auto* card = entryEditCard();
    auto* commandBar = m_dbWidget->findChild<VaultCommandBar*>();
    QTest::mouseClick(commandBar->findChild<QAbstractButton*>("vaultNewEntryButton"), Qt::LeftButton);
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditEntryMode);
    auto* editor = qobject_cast<EditEntryWidget*>(card->editor());
    QVERIFY(editor);

    // A card starts without the sign-in fields, and with its own attributes to fill in
    auto* signIn = card->findChild<QWidget*>("vaultEditSignIn");
    QTest::mouseClick(card->findChild<QAbstractButton*>("vaultEditType_card"), Qt::LeftButton);
    QTRY_VERIFY(!signIn->isVisible());
    QVERIFY(editor->editedAttributes()->contains("Number"));
    QVERIFY(editor->editedAttributes()->isProtected("Security code"));
    QVERIFY(card->findChild<QWidget*>("vaultEditAttributes")->isVisible());
    // Going back to a login takes away the attributes nobody filled in
    QTest::mouseClick(card->findChild<QAbstractButton*>("vaultEditType_login"), Qt::LeftButton);
    QTRY_VERIFY(signIn->isVisible());
    QVERIFY(!editor->editedAttributes()->contains("Number"));
    QTRY_VERIFY(!card->findChild<QWidget*>("vaultEditAttributes")->isVisible());

    card->findChild<QLineEdit*>("titleEdit")->setText("Fields");

    // Add field: an attribute, edited in its row, named in its caption
    auto pick = [card](const char* name) {
        QTest::mouseClick(card->findChild<QAbstractButton*>("vaultEditAddField"), Qt::LeftButton);
        QMenu* menu = nullptr;
        QTRY_VERIFY((menu = card->findChild<QMenu*>("vaultEditAddMenu")) && menu->isVisible());
        for (auto* action : menu->actions()) {
            if (action->objectName() == QString::fromLatin1(name)) {
                action->trigger();
            }
        }
        menu->close();
    };
    pick("vaultEditAddText");
    QLineEdit* nameEdit = nullptr;
    QTRY_VERIFY((nameEdit = card->findChild<QLineEdit*>("vaultEditAttributeName")) && nameEdit->isVisible());
    QCOMPARE(nameEdit->text(), QString("New attribute"));
    nameEdit->setText("Account number");
    emit nameEdit->editingFinished();
    QTRY_VERIFY(editor->editedAttributes()->contains("Account number"));
    QLineEdit* valueEdit = nullptr;
    QTRY_VERIFY((valueEdit = card->findChild<QLineEdit*>("vaultEditAttributeValue")) && valueEdit->isVisible());
    QTest::keyClicks(valueEdit, "0041");
    QCOMPARE(editor->editedAttributes()->value("Account number"), QString("0041"));

    // Another URL, and a one-time code from a bare secret, which is kept as an otpauth:// link
    pick("vaultEditAddUrl");
    QLineEdit* extraUrl = nullptr;
    QTRY_VERIFY((extraUrl = card->findChild<QWidget*>("vaultEditUrl_KP2A_URL")
                                ? card->findChild<QWidget*>("vaultEditUrl_KP2A_URL")->findChild<QLineEdit*>()
                                : nullptr));
    QTest::keyClicks(extraUrl, "https://second.example.org");
    pick("vaultEditAddTotp");
    QLineEdit* totp = nullptr;
    QTRY_VERIFY((totp = card->findChild<QLineEdit*>("vaultEditTotpEdit")) && totp->isVisible());
    QTest::keyClicks(totp, "JBSWY3DPEHPK3PXP");
    emit totp->editingFinished();
    QVERIFY(editor->editedAttributes()->value(Totp::ATTRIBUTE_OTP).startsWith("otpauth://totp/"));
    QTRY_VERIFY(card->findChild<QLabel*>("vaultEditTotpCode")->text().contains(QRegularExpression("\\d{3} \\d{3}")));

    // Expiry presets set the date the entry keeps
    QTest::mouseClick(card->findChild<QAbstractButton*>("vaultEditExpiry2"), Qt::LeftButton);
    QVERIFY(!card->findChild<QWidget*>("expireDatePicker")->isVisible());

    QTest::mouseClick(commandBar->findChild<QAbstractButton*>("vaultEditSaveButton"), Qt::LeftButton);
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
    QCOMPARE(m_workGroup->entries().size(), entriesBefore + 1);
    auto* created = m_dbWidget->currentSelectedEntry();
    QVERIFY(created);
    QCOMPARE(created->title(), QString("Fields"));
    QCOMPARE(created->attributes()->value("Account number"), QString("0041"));
    QCOMPARE(created->attributes()->value(EntryAttributes::AdditionalUrlAttribute), QString("https://second.example.org"));
    QVERIFY(created->hasTotp());
    QVERIFY(created->timeInfo().expires());
    QVERIFY(created->timeInfo().expiryTime() > QDateTime::currentDateTimeUtc().addMonths(11));

    // Editing it again lists the attribute, the URL and the code in their own rows, and removing works
    m_dbWidget->switchToEntryEdit();
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditEntryMode);
    QTRY_VERIFY(card->findChild<QLineEdit*>("vaultEditTotpEdit"));
    QTRY_VERIFY(card->findChild<QWidget*>("vaultEditUrl_KP2A_URL"));
    QTRY_VERIFY(card->findChild<QWidget*>("vaultEditAttributeRemove"));
    QCOMPARE(card->findChild<QAbstractButton*>("vaultEditExpiry3")->isChecked(), true);
    QTest::mouseClick(card->findChild<QAbstractButton*>("vaultEditAttributeRemove"), Qt::LeftButton);
    QTest::mouseClick(card->findChild<QAbstractButton*>("vaultEditRemoveTotp"), Qt::LeftButton);
    QTest::mouseClick(commandBar->findChild<QAbstractButton*>("vaultEditSaveButton"), Qt::LeftButton);
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
    QVERIFY(!created->attributes()->contains("Account number"));
    QVERIFY(!created->hasTotp());
    delete created;
}

void TestGuiVault::testEditorSections()
{
    selectGroup(m_workGroup);
    selectEntry(m_github);
    m_dbWidget->switchToEntryEdit();
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditEntryMode);

    // The other pages wait under a collapsed "More options" and open in place of the Entry page
    auto* card = entryEditCard();
    auto* sections = card->findChild<QWidget*>("vaultEditSections");
    QVERIFY(!sections->isVisible());
    QTest::mouseClick(card->findChild<QAbstractButton*>("vaultEditMoreOptions"), Qt::LeftButton);
    QVERIFY(sections->isVisible());
    QAbstractButton* advanced = nullptr;
    for (auto* row : sections->findChildren<QAbstractButton*>()) {
        if (row->text() == "Advanced") {
            advanced = row;
        }
    }
    QVERIFY(advanced);
    auto* back = card->findChild<QAbstractButton*>("vaultEditBackButton");
    QVERIFY(!back->isVisible());

    QTest::mouseClick(advanced, Qt::LeftButton);
    QCOMPARE(card->editor()->pageStack()->currentIndex(), 1);
    QVERIFY(back->isVisible());
    QVERIFY(hasLabelWithText(card, "Advanced"));

    QTest::mouseClick(back, Qt::LeftButton);
    QCOMPARE(card->editor()->pageStack()->currentIndex(), 0);
    QVERIFY(!back->isVisible());

    QTest::mouseClick(card->editor()->buttonBox()->button(QDialogButtonBox::Cancel), Qt::LeftButton);
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
}

void TestGuiVault::testAdvancedPage()
{
    selectGroup(m_workGroup);
    m_dbWidget->createEntry();
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditEntryMode);
    auto* card = entryEditCard();
    card->editor()->findChild<QListWidget*>("categoryList")->setCurrentRow(1);

    // The page reads as settings cards, with the options as switches
    auto* advanced = card->findChild<QWidget*>("EditEntryWidgetAdvanced");
    QVERIFY(advanced->findChild<QWidget*>("vaultSettingsPageForm"));
    QVERIFY(!advanced->findChild<QWidget*>("vaultSettingsPageForm")->isVisible());
    QVERIFY(card->findChild<QWidget*>("excludeReportsCheckBox")->isVisible());
    QVERIFY(card->findChild<QWidget*>("fgColorButton")->isVisible());

    // A new entry has no attributes: a note stands in for the empty list and value until one is added
    auto* none = card->findChild<QLabel*>("vaultNoAttributesLabel");
    auto* view = card->findChild<QAbstractItemView*>("attributesView");
    auto* value = card->findChild<QPlainTextEdit*>("attributesEdit");
    QVERIFY(none->isVisible());
    QVERIFY(!view->isVisible());
    QVERIFY(!value->isVisible());
    QTest::mouseClick(card->findChild<QAbstractButton*>("addAttributeButton"), Qt::LeftButton);
    QVERIFY(!none->isVisible());
    QVERIFY(view->isVisible());
    QVERIFY(value->isVisible());
    QVERIFY(view->y() < value->y());

    // The attachment buttons sit in a row above the attachments
    auto* attachments = card->findChild<QWidget*>("attachmentsView");
    auto* addFile = card->findChild<QWidget*>("addAttachmentButton");
    auto* removeFile = card->findChild<QWidget*>("removeAttachmentButton");
    QVERIFY(addFile->mapTo(card, QPoint()).y() < attachments->mapTo(card, QPoint()).y());
    QCOMPARE(addFile->mapTo(card, QPoint()).y(), removeFile->mapTo(card, QPoint()).y());

    // Adding the attribute changed the entry, so save it rather than answer the prompt to discard it
    const auto entriesBefore = m_workGroup->entries().size();
    QTest::mouseClick(m_mainWindow->findChild<QAbstractButton*>("vaultEditSaveButton"), Qt::LeftButton);
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
    QCOMPARE(m_workGroup->entries().size(), entriesBefore + 1);
    delete m_dbWidget->currentSelectedEntry();
}

void TestGuiVault::testAutoTypePage()
{
    selectGroup(m_workGroup);
    m_dbWidget->createEntry();
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditEntryMode);
    auto* card = entryEditCard();
    auto* categories = card->editor()->findChild<QListWidget*>("categoryList");
    categories->setCurrentItem(categories->findItems("Auto-Type", Qt::MatchExactly).first());

    // Auto-Type is a switch, and the sequence fields stay in the page
    auto* autoType = card->findChild<QWidget*>("EditEntryWidgetAutoType");
    QVERIFY(!autoType->findChild<QWidget*>("vaultSettingsPageForm")->isVisible());
    QVERIFY(card->findChild<QWidget*>("enableButton")->isVisible());
    QVERIFY(card->findChild<QWidget*>("sequenceEdit")->isVisible());
    QVERIFY(card->findChild<QWidget*>("openHelpButton")->isVisible());

    // Without associations, a note stands in for the list and the association's fields until one is added
    auto* none = card->findChild<QLabel*>("vaultNoWindowAssociationsLabel");
    auto* view = card->findChild<QAbstractItemView*>("assocView");
    auto* title = card->findChild<QComboBox*>("windowTitleCombo");
    auto* remove = card->findChild<QAbstractButton*>("assocRemoveButton");
    QVERIFY(none->isVisible());
    QVERIFY(!view->isVisible());
    QVERIFY(!title->isVisible());
    QVERIFY(!remove->isVisible());
    QTest::mouseClick(card->findChild<QAbstractButton*>("assocAddButton"), Qt::LeftButton);
    QVERIFY(!none->isVisible());
    QVERIFY(view->isVisible());
    QVERIFY(title->isVisible());
    QVERIFY(remove->isVisible());
    // The association's fields sit under the list rather than beside it
    QTRY_VERIFY(title->mapTo(card, QPoint()).y() > view->mapTo(card, QPoint()).y() + view->height());
    QTest::mouseClick(remove, Qt::LeftButton);
    QVERIFY(none->isVisible());
    QVERIFY(!view->isVisible());

    // The association came and went, which still counts as a change, so save rather than discard
    const auto entriesBefore = m_workGroup->entries().size();
    QTest::mouseClick(m_mainWindow->findChild<QAbstractButton*>("vaultEditSaveButton"), Qt::LeftButton);
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
    QCOMPARE(m_workGroup->entries().size(), entriesBefore + 1);
    delete m_dbWidget->currentSelectedEntry();
}

void TestGuiVault::testLeavingViewEndsEditing()
{
    selectGroup(m_workGroup);
    selectEntry(m_github);
    m_dbWidget->switchToEntryEdit();
    QTRY_COMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditEntryMode);

    // Opening the database settings ends inline editing, like the pages that replace the main view
    m_dbWidget->switchToDatabaseSettings();
    QCOMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::DatabaseSettingsMode);
    m_dbWidget->switchToMainView();
    QCOMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
    QVERIFY(m_dbWidget->findChild<EntryDetailCard*>()->isVisible());
    QVERIFY(!entryEditCard()->isVisible());
    QVERIFY(m_dbWidget->findChild<EntryView*>("entryView")->isEnabled());
    QVERIFY(m_dbWidget->findChild<VaultNavPane*>()->isEnabled());
}

void TestGuiVault::testSearchTitle()
{
    auto* commandBar = m_dbWidget->findChild<VaultCommandBar*>();
    m_dbWidget->search("docker");
    QTRY_VERIFY(hasLabelWithText(commandBar, "Search Results (1)"));
    QVERIFY(hasLabelWithText(commandBar, "1 entries"));
    m_dbWidget->endSearch();
    QTRY_VERIFY(hasLabelWithText(commandBar, "Work"));
}

// Saves Light and Dark captures when OPENVIREO_VAULT_SCREENSHOT_DIR is set, for visual review
void TestGuiVault::testFluentSearchBox()
{
    auto* header = m_mainWindow->findChild<VaultHeaderBar*>();
    auto* box = header->findChild<fluent::textfields::AutoSuggestBox*>("searchEdit");
    QVERIFY(box);
    QVERIFY(box->isVisible());

    // Typing searches after the usual delay, Escape clears it
    auto* commandBar = m_dbWidget->findChild<VaultCommandBar*>();
    box->setFocus();
    QTest::keyClicks(box, "postgres");
    QTRY_VERIFY(hasLabelWithText(commandBar, "Search Results (1)"));
    QTest::keyClick(box, Qt::Key_Escape);
    QTRY_VERIFY(box->text().isEmpty());
    QTRY_VERIFY(hasLabelWithText(commandBar, "Work"));
}

void TestGuiVault::testDatabasePicker()
{
    auto* header = m_mainWindow->findChild<VaultHeaderBar*>();
    auto* picker = header->databasePicker();
    QVERIFY(picker->isVisible());
    QCOMPARE(picker->text(), m_dbWidget->displayName());

    // Open a second database and leave it locked
    TemporaryFile secondFile;
    QVERIFY(secondFile.copyFromFile(QDir(KEEPASSX_TEST_DATA_DIR).absoluteFilePath("NewDatabase.kdbx")));
    fileDialog()->setNextFileName(secondFile.fileName());
    m_mainWindow->findChild<QAction*>("actionDatabaseOpen")->trigger();
    QApplication::processEvents();
    QCOMPARE(m_tabWidget->count(), 2);
    auto* second = m_tabWidget->currentDatabaseWidget();
    QVERIFY(second != m_dbWidget);
    QVERIFY(second->isLocked());

    // The picker replaces the tab bar and stays available while locked; search doesn't apply
    QVERIFY(m_tabWidget->tabBar()->isHidden());
    QVERIFY(header->isVisible());
    QCOMPARE(picker->text(), second->displayName());
    QVERIFY(!header->findChild<SearchWidget*>("SearchWidget")->isVisible());

    // Switch back from the picker's menu: open databases first, then database commands
    QStringList menuItems;
    bool firstChecked = true;
    QTimer::singleShot(0, this, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        QVERIFY(menu);
        for (auto* action : menu->actions()) {
            menuItems << (action->isSeparator() ? QStringLiteral("-") : action->objectName());
        }
        firstChecked = menu->actions().at(0)->isChecked();
        const auto dir = qEnvironmentVariable("OPENVIREO_VAULT_SCREENSHOT_DIR");
        if (!dir.isEmpty()) {
            QTest::qWait(300);
            m_mainWindow->grab().save(QDir(dir).absoluteFilePath("vault-picker.png"));
            menu->grab().save(QDir(dir).absoluteFilePath("vault-picker-menu.png"));
        }
        menu->actions().at(0)->trigger();
    });
    QTest::mouseClick(picker, Qt::LeftButton);
    QApplication::processEvents();

    QVERIFY(!firstChecked);
    QCOMPARE(menuItems.size(), 10);
    QCOMPARE(menuItems.mid(2),
             QStringList({"-",
                          "actionDatabaseNew",
                          "actionDatabaseOpen",
                          "-",
                          "actionDatabaseSettings",
                          "-",
                          "actionLockAllDatabases",
                          "actionDatabaseClose"}));
    QCOMPARE(m_tabWidget->currentDatabaseWidget(), m_dbWidget.data());
    QCOMPARE(picker->text(), m_dbWidget->displayName());
    QVERIFY(header->findChild<SearchWidget*>("SearchWidget")->isVisible());

    // Close the second database again
    QVERIFY(m_tabWidget->closeDatabaseTab(second));
    QCOMPARE(m_tabWidget->count(), 1);
    QCOMPARE(picker->text(), m_dbWidget->displayName());
}

void TestGuiVault::testWindowFrame()
{
    if (!VaultWindowFrame::isSupported()) {
        QSKIP("The Fluent window frame replaces the native title bar on macOS only");
    }

    // The header sits in a Fluent title bar at the very top of the window, beside the window controls
    auto* titleBar = m_mainWindow->findChild<fluent::windowing::TitleBar*>("vaultTitleBar");
    QVERIFY(titleBar);
    auto* header = m_mainWindow->findChild<VaultHeaderBar*>();
    QCOMPARE(header->parentWidget(), titleBar);
    QCOMPARE(titleBar->mapTo(m_mainWindow.data(), QPoint(0, 0)).y(), 0);
    QTRY_VERIFY(titleBar->systemReservedLeadingWidth() > 0);
    QVERIFY(header->x() >= titleBar->systemReservedLeadingWidth());
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    QVERIFY(m_mainWindow->windowFlags().testFlag(Qt::ExpandedClientAreaHint));
#endif

    // The title bar stays (and can move the window) when no database is shown
    auto* stackedWidget = m_mainWindow->centralWidget()->findChild<QStackedWidget*>("stackedWidget");
    stackedWidget->setCurrentIndex(MainWindow::WelcomeScreen);
    QApplication::processEvents();
    QVERIFY(!header->isVisible());
    QVERIFY(titleBar->isVisible());
    stackedWidget->setCurrentIndex(MainWindow::DatabaseTabScreen);
    QApplication::processEvents();
    QVERIFY(header->isVisible());
}

void TestGuiVault::testToolbarSettingsHidden()
{
    m_mainWindow->findChild<QAction*>("actionSettings")->trigger();
    auto* settingsWidget = m_mainWindow->findChild<ApplicationSettingsWidget*>();
    QVERIFY(settingsWidget);
    QTRY_VERIFY(settingsWidget->isVisible());

    // There is no toolbar to show, style or move
    QVERIFY(!settingsWidget->findChild<QWidget*>("toolbarShowCheckBox"));
    QVERIFY(!settingsWidget->findChild<QWidget*>("toolButtonStyleLabel"));
    QVERIFY(!settingsWidget->findChild<QWidget*>("toolButtonStyleComboBox"));
    QVERIFY(!settingsWidget->findChild<QWidget*>("toolbarMovableCheckBox"));
    QVERIFY(!settingsWidget->findChild<QWidget*>("languageComboBox")->isHidden());

    QTest::keyClick(settingsWidget, Qt::Key_Escape);
    QTRY_VERIFY(!settingsWidget->isVisible());
}

void TestGuiVault::testSettingsModal()
{
    auto* modal = m_mainWindow->findChild<VaultSettingsModal*>("vaultSettingsModal");
    QVERIFY(modal);
    QVERIFY(!modal->isOpen());
    auto* settingsAction = m_mainWindow->findChild<QAction*>("actionSettings");
    auto* stackedWidget = m_mainWindow->centralWidget()->findChild<QStackedWidget*>("stackedWidget");
    const int screen = stackedWidget->currentIndex();

    settingsAction->trigger();
    QTRY_VERIFY(modal->isOpen());
    QVERIFY(settingsAction->isChecked());
    // The modal sits over the window; the database stays behind it but can't be used
    QCOMPARE(modal->geometry(), m_mainWindow->rect());
    QCOMPARE(stackedWidget->currentIndex(), screen);
    QVERIFY(m_dbWidget->isVisible());
    QVERIFY(!m_mainWindow->findChild<QAction*>("actionEntryNew")->isEnabled());
    QVERIFY(m_mainWindow->windowTitle().startsWith("Settings"));

    auto* settingsWidget = m_mainWindow->findChild<ApplicationSettingsWidget*>();
    QVERIFY(modal->card()->isAncestorOf(settingsWidget));
    QVERIFY(settingsWidget->findChild<QWidget*>("categoryList")->isHidden());
    QVERIFY(settingsWidget->findChild<QDialogButtonBox*>("buttonBox")->isHidden());

    // The sidebar drives the settings pages
    auto* navigation = modal->navigation();
    auto* categories = settingsWidget->findChild<QListWidget*>("categoryList");
    QCOMPARE(navigation->model()->rowCount(), categories->count());
    QCOMPARE(m_mainWindow->focusWidget(), navigation);
    const auto securityRect = navigation->visualRect(navigation->model()->index(1, 0));
    QTest::mouseClick(navigation->viewport(), Qt::LeftButton, {}, securityRect.center());
    QCOMPARE(categories->currentRow(), 1);
    QCOMPARE(settingsWidget->findChild<QStackedWidget*>("stackedWidget")->currentIndex(), 1);

    // Tab stays inside the modal
    for (int i = 0; i < 40; ++i) {
        QTest::keyClick(m_mainWindow->focusWidget(), Qt::Key_Tab);
        QVERIFY(modal->isAncestorOf(m_mainWindow->focusWidget()));
    }

    // Cancel closes it and brings the database back
    QTest::mouseClick(modal->findChild<QPushButton*>("vaultSettingsCancel"), Qt::LeftButton);
    QTRY_VERIFY(!modal->isOpen());
    QVERIFY(!settingsAction->isChecked());
    QVERIFY(m_mainWindow->findChild<QAction*>("actionEntryNew")->isEnabled());
    QVERIFY(!m_mainWindow->windowTitle().startsWith("Settings"));

    // So do Save and the close button
    settingsAction->trigger();
    QTRY_VERIFY(modal->isOpen());
    QTest::mouseClick(modal->findChild<QPushButton*>("vaultSettingsSave"), Qt::LeftButton);
    QTRY_VERIFY(!modal->isOpen());
    settingsAction->trigger();
    QTRY_VERIFY(modal->isOpen());
    QTest::mouseClick(modal->findChild<QPushButton*>("vaultSettingsClose"), Qt::LeftButton);
    QTRY_VERIFY(!modal->isOpen());
    categories->setCurrentRow(0);
}

void TestGuiVault::testPasswordGeneratorModal()
{
    auto* modal = m_mainWindow->findChild<VaultModal*>("vaultPasswordGeneratorModal");
    QVERIFY(modal);
    QVERIFY(!modal->isOpen());
    auto* generatorAction = m_mainWindow->findChild<QAction*>("actionPasswordGenerator");
    auto* stackedWidget = m_mainWindow->centralWidget()->findChild<QStackedWidget*>("stackedWidget");
    const int screen = stackedWidget->currentIndex();

    generatorAction->trigger();
    QTRY_VERIFY(modal->isOpen());
    QVERIFY(generatorAction->isChecked());
    // Like the settings, the generator sits over the window with the database behind it
    QCOMPARE(modal->geometry(), m_mainWindow->rect());
    QCOMPARE(stackedWidget->currentIndex(), screen);
    QVERIFY(m_dbWidget->isVisible());
    QVERIFY(!m_mainWindow->findChild<QAction*>("actionEntryNew")->isEnabled());
    QVERIFY(m_mainWindow->windowTitle().startsWith("Password Generator"));

    auto* generator = m_mainWindow->findChild<PasswordGeneratorWidget*>("passwordGeneratorWidget");
    QVERIFY(modal->card()->isAncestorOf(generator));
    QVERIFY(generator->findChild<QWidget*>("buttonClose")->isHidden());
    QVERIFY(!generator->getGeneratedPassword().isEmpty());
    QVERIFY(modal->card()->height() < m_mainWindow->height());

    // Tab stays inside the modal
    for (int i = 0; i < 30; ++i) {
        QTest::keyClick(m_mainWindow->focusWidget(), Qt::Key_Tab);
        QVERIFY(modal->isAncestorOf(m_mainWindow->focusWidget()));
    }

    // The footer button, Escape and the close button all close it
    QTest::mouseClick(modal->findChild<QPushButton*>("vaultPasswordGeneratorDone"), Qt::LeftButton);
    QTRY_VERIFY(!modal->isOpen());
    QVERIFY(!generatorAction->isChecked());
    QVERIFY(m_mainWindow->findChild<QAction*>("actionEntryNew")->isEnabled());
    QVERIFY(!m_mainWindow->windowTitle().startsWith("Password Generator"));

    generatorAction->trigger();
    QTRY_VERIFY(modal->isOpen());
    QTest::keyClick(m_mainWindow->focusWidget(), Qt::Key_Escape);
    QTRY_VERIFY(!modal->isOpen());
    generatorAction->trigger();
    QTRY_VERIFY(modal->isOpen());
    QTest::mouseClick(modal->findChild<QPushButton*>("vaultPasswordGeneratorClose"), Qt::LeftButton);
    QTRY_VERIFY(!modal->isOpen());

    // Opening the settings replaces it instead of stacking a second modal
    generatorAction->trigger();
    QTRY_VERIFY(modal->isOpen());
    m_mainWindow->findChild<QAction*>("actionSettings")->trigger();
    auto* settingsModal = m_mainWindow->findChild<VaultSettingsModal*>("vaultSettingsModal");
    QTRY_VERIFY(settingsModal->isOpen());
    QVERIFY(!modal->isOpen());
    QTest::mouseClick(settingsModal->findChild<QPushButton*>("vaultSettingsCancel"), Qt::LeftButton);
    QTRY_VERIFY(!settingsModal->isOpen());
}

void TestGuiVault::testDatabaseModals()
{
    auto* settingsAction = m_mainWindow->findChild<QAction*>("actionDatabaseSettings");
    auto* reportsAction = m_mainWindow->findChild<QAction*>("actionReports");
    auto* entryView = m_dbWidget->findChild<EntryView*>("entryView");

    // Database settings open in a modal over the window, with the database behind it
    settingsAction->trigger();
    auto* settingsModal = m_mainWindow->findChild<VaultSettingsModal*>("vaultDatabaseSettingsModal");
    QVERIFY(settingsModal);
    QTRY_VERIFY(settingsModal->isOpen());
    QCOMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::DatabaseSettingsMode);
    QVERIFY(settingsAction->isChecked());
    QCOMPARE(settingsModal->geometry(), m_mainWindow->rect());
    QVERIFY(entryView->isVisible());
    QVERIFY(!m_mainWindow->findChild<QAction*>("actionEntryNew")->isEnabled());
    auto* settingsDialog = m_mainWindow->findChild<QWidget*>("databaseSettingsDialog");
    QVERIFY(settingsModal->card()->isAncestorOf(settingsDialog));
    // The pages fill the card beside the sidebar
    QVERIFY(settingsDialog->isVisible());
    QVERIFY(settingsDialog->width() > settingsModal->card()->width() / 2);
    QVERIFY(settingsDialog->findChild<QWidget*>("categoryList")->isHidden());
    QVERIFY(settingsModal->findChild<QPushButton*>("vaultDatabaseSettingsSave"));

    QTest::mouseClick(settingsModal->findChild<QPushButton*>("vaultDatabaseSettingsCancel"), Qt::LeftButton);
    QTRY_VERIFY(!settingsModal->isOpen());
    QCOMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
    QVERIFY(!settingsAction->isChecked());
    QVERIFY(m_mainWindow->findChild<QAction*>("actionEntryNew")->isEnabled());

    // Reports can only be closed
    reportsAction->trigger();
    auto* reportsModal = m_mainWindow->findChild<VaultSettingsModal*>("vaultReportsModal");
    QVERIFY(reportsModal);
    QTRY_VERIFY(reportsModal->isOpen());
    QCOMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ReportsMode);
    QVERIFY(reportsAction->isChecked());
    auto* reportsDialog = m_mainWindow->findChild<QWidget*>("reportsDialog");
    QVERIFY(reportsModal->card()->isAncestorOf(reportsDialog));
    QVERIFY(reportsDialog->isVisible());
    QVERIFY(reportsDialog->width() > reportsModal->card()->width() / 2);
    QVERIFY(!reportsModal->findChild<QPushButton*>("vaultReportsSave"));
    QTest::mouseClick(reportsModal->findChild<QPushButton*>("vaultReportsDone"), Qt::LeftButton);
    QTRY_VERIFY(!reportsModal->isOpen());
    QCOMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
    QVERIFY(!reportsAction->isChecked());

    // Escape closes them too, and so does another page taking the main view's place, such as locking
    reportsAction->trigger();
    QTRY_VERIFY(reportsModal->isOpen());
    QTest::keyClick(m_mainWindow->focusWidget(), Qt::Key_Escape);
    QTRY_VERIFY(!reportsModal->isOpen());
    settingsAction->trigger();
    QTRY_VERIFY(settingsModal->isOpen());
    m_dbWidget->switchToGroupEdit();
    QVERIFY(!settingsModal->isOpen());
    QCOMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditGroupMode);
    m_dbWidget->switchToMainView();
    QCOMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
}

void TestGuiVault::testGroupModals()
{
    selectGroup(m_workGroup);
    const auto childrenBefore = m_workGroup->children().size();
    auto* entryView = m_dbWidget->findChild<EntryView*>("entryView");

    // A new group opens in a modal over the window, with the database behind it
    m_mainWindow->findChild<QAction*>("actionGroupNew")->trigger();
    auto* modal = m_mainWindow->findChild<VaultSettingsModal*>("vaultGroupModal");
    QVERIFY(modal);
    QTRY_VERIFY(modal->isOpen());
    QCOMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditGroupMode);
    QVERIFY(m_dbWidget->isGroupEditActive());
    QCOMPARE(modal->geometry(), m_mainWindow->rect());
    QVERIFY(entryView->isVisible());
    QVERIFY(!m_mainWindow->findChild<QAction*>("actionGroupNew")->isEnabled());
    QCOMPARE(modal->findChild<QLabel*>("vaultGroupTitle")->text(), QString("New Group"));
    auto* editor = m_mainWindow->findChild<QWidget*>("editGroupWidget");
    QVERIFY(modal->card()->isAncestorOf(editor));
    QVERIFY(editor->isVisible());
    QVERIFY(editor->findChild<QWidget*>("categoryList")->isHidden());
    auto* name = editor->findChild<QLineEdit*>("editName");
    QTRY_COMPARE(m_mainWindow->focusWidget(), name);

    QTest::keyClicks(name, "Created in a modal");
    QTest::mouseClick(modal->findChild<QPushButton*>("vaultGroupSave"), Qt::LeftButton);
    QTRY_VERIFY(!modal->isOpen());
    QCOMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
    QCOMPARE(m_workGroup->children().size(), childrenBefore + 1);
    auto* created = m_dbWidget->currentGroup();
    QCOMPARE(created->name(), QString("Created in a modal"));
    QCOMPARE(created->parentGroup(), m_workGroup.data());

    // Editing the group uses the same modal under its own title; Escape sets changes aside
    m_mainWindow->findChild<QAction*>("actionGroupEdit")->trigger();
    QTRY_VERIFY(modal->isOpen());
    QCOMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::EditGroupMode);
    QCOMPARE(modal->findChild<QLabel*>("vaultGroupTitle")->text(), QString("Edit Group"));
    QCOMPARE(name->text(), QString("Created in a modal"));
    QVERIFY(editor->findChild<QLabel*>("headerLabel")->isHidden());
    QTest::keyClick(modal, Qt::Key_Escape);
    QTRY_VERIFY(!modal->isOpen());
    QCOMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);

    // Renaming saves through the modal too
    m_mainWindow->findChild<QAction*>("actionGroupEdit")->trigger();
    QTRY_VERIFY(modal->isOpen());
    name->setText("Renamed in a modal");
    QTest::mouseClick(modal->findChild<QPushButton*>("vaultGroupSave"), Qt::LeftButton);
    QTRY_VERIFY(!modal->isOpen());
    QCOMPARE(created->name(), QString("Renamed in a modal"));

    // A new group set aside with Cancel leaves nothing behind
    selectGroup(m_workGroup);
    m_mainWindow->findChild<QAction*>("actionGroupNew")->trigger();
    QTRY_VERIFY(modal->isOpen());
    QTest::mouseClick(modal->findChild<QPushButton*>("vaultGroupCancel"), Qt::LeftButton);
    QTRY_VERIFY(!modal->isOpen());
    QCOMPARE(m_dbWidget->currentMode(), DatabaseWidget::Mode::ViewMode);
    QCOMPARE(m_workGroup->children().size(), childrenBefore + 1);

    delete created;
    selectGroup(m_workGroup);
}

void TestGuiVault::testTotpSetupModal()
{
    auto* entry = new Entry();
    entry->setUuid(QUuid::createUuid());
    entry->setTitle("TOTP setup");
    entry->setGroup(m_workGroup);
    selectGroup(m_workGroup);
    selectEntry(entry);

    // Setting up TOTP opens a modal over the window, with Cancel and Save in its footer
    m_mainWindow->findChild<QAction*>("actionEntrySetupTotp")->trigger();
    auto* modal = m_mainWindow->findChild<VaultModal*>("vaultTotpSetupModal");
    QVERIFY(modal);
    QTRY_VERIFY(modal->isOpen());
    QCOMPARE(modal->geometry(), m_mainWindow->rect());
    auto* dialog = modal->findChild<TotpSetupDialog*>();
    QVERIFY(dialog);
    QVERIFY(!dialog->isWindow());
    QVERIFY(dialog->findChild<QDialogButtonBox*>("buttonBox")->isHidden());
    auto* seedEdit = dialog->findChild<QLineEdit*>("seedEdit");
    QTRY_COMPARE(m_mainWindow->focusWidget(), seedEdit);

    // Custom settings only show while they apply
    auto* customSettings = dialog->findChild<QWidget*>("customSettingsGroup");
    auto* algorithm = dialog->findChild<QWidget*>("algorithmComboBox");
    QVERIFY(!algorithm->isVisible());
    dialog->findChild<QRadioButton*>("radioCustom")->setChecked(true);
    QTRY_VERIFY(algorithm->isVisible());
    QVERIFY(customSettings->isEnabled());
    dialog->findChild<QRadioButton*>("radioDefault")->setChecked(true);
    QTRY_VERIFY(!algorithm->isVisible());

    // An invalid key shows an error in the modal instead of a message box, and keeps it open
    auto* errorBar = dialog->findChild<QWidget*>("totpErrorBar");
    QVERIFY(!errorBar->isVisible());
    QTest::keyClicks(seedEdit, "not base32!");
    QTest::mouseClick(modal->findChild<QPushButton*>("vaultTotpSetupSave"), Qt::LeftButton);
    QTRY_VERIFY(errorBar->isVisible());
    QVERIFY(modal->isOpen());
    QVERIFY(!entry->hasTotp());
    // Editing the key clears the error
    QTest::keyClick(seedEdit, Qt::Key_Backspace);
    QVERIFY(!errorBar->isVisible());

    // A valid key saves and closes the modal
    seedEdit->clear();
    QTest::keyClicks(seedEdit, "JBSWY3DPEHPK3PXP");
    QTest::mouseClick(modal->findChild<QPushButton*>("vaultTotpSetupSave"), Qt::LeftButton);
    QTRY_VERIFY(!m_mainWindow->findChild<VaultModal*>("vaultTotpSetupModal"));
    QVERIFY(entry->hasTotp());
    QCOMPARE(entry->totpSettings()->key, QString("JBSWY3DPEHPK3PXP"));

    // Escape sets changes aside
    m_mainWindow->findChild<QAction*>("actionEntrySetupTotp")->trigger();
    modal = m_mainWindow->findChild<VaultModal*>("vaultTotpSetupModal");
    QTRY_VERIFY(modal && modal->isOpen());
    seedEdit = modal->findChild<QLineEdit*>("seedEdit");
    QCOMPARE(seedEdit->text(), QString("JBSWY3DPEHPK3PXP"));
    seedEdit->setText("GEZDGNBVGY3TQOJQ");
    QTest::keyClick(modal, Qt::Key_Escape);
    QTRY_VERIFY(!m_mainWindow->findChild<VaultModal*>("vaultTotpSetupModal"));
    QCOMPARE(entry->totpSettings()->key, QString("JBSWY3DPEHPK3PXP"));

    delete entry;
    selectGroup(m_workGroup);
}

void TestGuiVault::testAboutModal()
{
    // About opens a modal over the window, with the app in a hero above a pivot of its pages
    m_mainWindow->findChild<QAction*>("actionAbout")->trigger();
    auto* modal = m_mainWindow->findChild<VaultModal*>("vaultAboutModal");
    QVERIFY(modal);
    QTRY_VERIFY(modal->isOpen());
    auto* dialog = modal->findChild<AboutDialog*>();
    QVERIFY(dialog);
    QVERIFY(!dialog->isWindow());
    QVERIFY(dialog->findChild<QDialogButtonBox*>("buttonBox")->isHidden());
    QVERIFY(dialog->findChild<QWidget*>("aboutHero")->isVisible());
    QVERIFY(dialog->findChild<QLabel*>("aboutVersion")->text().contains(KEEPASSXC_VERSION));

    // The pivot switches the pages
    auto* pivot = dialog->findChild<QTabBar*>("aboutPivot");
    auto* tabs = dialog->findChild<QTabWidget*>("tabWidget");
    QVERIFY(pivot->isVisible());
    QVERIFY(!tabs->tabBar()->isVisible());
    QCOMPARE(pivot->count(), 3);
    pivot->setCurrentIndex(2);
    QCOMPARE(tabs->currentIndex(), 2);

    // Copying the debug info confirms it on the button
    auto* copy = dialog->findChild<QPushButton*>("vaultCopyDebugInfo");
    QTRY_VERIFY(copy->isVisible());
    QTest::mouseClick(copy, Qt::LeftButton);
    QCOMPARE(QApplication::clipboard()->text(), dialog->findChild<QPlainTextEdit*>("debugInfo")->toPlainText());
    QCOMPARE(copy->text(), QString("Copied"));
    pivot->setCurrentIndex(0);

    // Close in the footer closes the modal
    QTest::mouseClick(modal->findChild<QPushButton*>("vaultAboutClose"), Qt::LeftButton);
    QTRY_VERIFY(!m_mainWindow->findChild<VaultModal*>("vaultAboutModal"));

    // So does Escape
    m_mainWindow->findChild<QAction*>("actionAbout")->trigger();
    modal = m_mainWindow->findChild<VaultModal*>("vaultAboutModal");
    QTRY_VERIFY(modal && modal->isOpen());
    QTest::keyClick(modal, Qt::Key_Escape);
    QTRY_VERIFY(!m_mainWindow->findChild<VaultModal*>("vaultAboutModal"));
}

void TestGuiVault::testFluentMessageBox()
{
    using fluent::dialogs_flyouts::ContentDialog;
    if (!VaultDialog::canShowContentDialogOver(m_dbWidget)) {
        QSKIP("Message boxes open in a window of their own on this platform");
    }
    const auto dir = qEnvironmentVariable("OPENVIREO_VAULT_SCREENSHOT_DIR");

    // A question shows as a content dialog over the window, with the rejecting button as its close command
    bool shown = false;
    QTimer::singleShot(0, this, [&] {
        auto* dialog = m_mainWindow->findChild<ContentDialog*>();
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->isVisible());
        shown = true;
        QCOMPARE(dialog->title(), QStringLiteral("Delete entry?"));
        QCOMPARE(dialog->primaryButtonText(), QMessageBox::tr("Delete"));
        QCOMPARE(dialog->secondaryButtonText(), QString());
        QVERIFY(!dialog->closeButtonText().isEmpty());
        QCOMPARE(dialog->defaultButton(), int(ContentDialog::Close));
        if (!dir.isEmpty()) {
            QTest::qWait(300);
            m_mainWindow->grab().save(QDir(dir).absoluteFilePath("vault-message-box.png"));
        }
        // Escape answers with the rejecting button
        QTest::keyClick(dialog, Qt::Key_Escape);
    });
    auto answer = MessageBox::question(m_dbWidget,
                                       "Delete entry?",
                                       "Do you really want to delete the entry \"GitHub\" for good?",
                                       MessageBox::Delete | MessageBox::Cancel,
                                       MessageBox::Cancel);
    QVERIFY(shown);
    QCOMPARE(answer, MessageBox::Cancel);
    QTRY_VERIFY(!m_mainWindow->findChild<ContentDialog*>());

    // The dialog shows a standard button's label without its mnemonic (Qt 6.11 gives "&Yes", for one)
    auto standardText = [](QMessageBox::StandardButton button) {
        return QMessageBox().addButton(button)->text().remove('&');
    };

    // Primary and secondary commands answer with their buttons
    QTimer::singleShot(0, this, [&] {
        auto* dialog = m_mainWindow->findChild<ContentDialog*>();
        QVERIFY(dialog);
        QCOMPARE(dialog->primaryButtonText(), standardText(QMessageBox::Yes));
        QCOMPARE(dialog->secondaryButtonText(), standardText(QMessageBox::No));
        emit dialog->secondaryButtonClicked();
        dialog->done(ContentDialog::ResultSecondary);
    });
    answer = MessageBox::question(
        m_dbWidget, "Save?", "Save changes?", MessageBox::Yes | MessageBox::No | MessageBox::Cancel);
    QCOMPARE(answer, MessageBox::No);

    // Enter presses the default button
    QTimer::singleShot(0, this, [&] {
        auto* dialog = m_mainWindow->findChild<ContentDialog*>();
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->isVisible());
        QTest::keyClick(dialog, Qt::Key_Return);
    });
    answer = MessageBox::warning(m_dbWidget, "Warning", "Something happened.");
    QCOMPARE(answer, MessageBox::Ok);

    // Four buttons: the third command joins the bar between secondary and close, and answers with its button
    QString primaryText;
    int defaultCommand = -1;
    bool ignoreVisible = false;
    QTimer::singleShot(0, this, [&] {
        auto* dialog = m_mainWindow->findChild<ContentDialog*>();
        if (!dialog) {
            return;
        }
        static_cast<void>(QTest::qWaitFor([dialog] { return dialog->isVisible(); }));
        primaryText = dialog->primaryButtonText();
        defaultCommand = dialog->defaultButton();
        QPushButton* ignore = nullptr;
        for (auto* button : dialog->findChildren<QPushButton*>()) {
            if (button->text() == standardText(QMessageBox::Ignore)) {
                ignore = button;
            }
        }
        if (!dir.isEmpty()) {
            QTest::qWait(300);
            m_mainWindow->grab().save(QDir(dir).absoluteFilePath("vault-message-box-four.png"));
        }
        if (!ignore) {
            dialog->done(ContentDialog::ResultNone);
            return;
        }
        ignoreVisible = ignore->isVisible();
        ignore->click();
    });
    answer = MessageBox::question(m_dbWidget,
                                  "Reload database",
                                  "The database file was modified externally.<br>How would you like to proceed?",
                                  MessageBox::Merge | MessageBox::Discard | MessageBox::Ignore | MessageBox::Cancel,
                                  MessageBox::Merge);
    QCOMPARE(primaryText, QMessageBox::tr("Merge"));
    QCOMPARE(defaultCommand, int(ContentDialog::Primary));
    QVERIFY(ignoreVisible);
    QCOMPARE(answer, MessageBox::Ignore);

    // A relabelled button keeps its label only while the override exists
    QTimer::singleShot(0, this, [&] {
        auto* dialog = m_mainWindow->findChild<ContentDialog*>();
        primaryText = dialog ? dialog->primaryButtonText() : QString();
        if (dialog) {
            dialog->done(ContentDialog::ResultPrimary);
        }
    });
    {
        MessageBox::OverrideButtonText openAnyway(MessageBox::Ok, "Open database anyway");
        answer = MessageBox::warning(m_dbWidget, "Version", "Newer version.", MessageBox::Ok | MessageBox::Cancel);
    }
    QCOMPARE(primaryText, QStringLiteral("Open database anyway"));
    QCOMPARE(answer, MessageBox::Ok);
    QTimer::singleShot(0, this, [&] {
        auto* dialog = m_mainWindow->findChild<ContentDialog*>();
        primaryText = dialog ? dialog->primaryButtonText() : QString();
        if (dialog) {
            dialog->done(ContentDialog::ResultPrimary);
        }
    });
    MessageBox::warning(m_dbWidget, "Warning", "Something happened.");
    QCOMPARE(primaryText, standardText(QMessageBox::Ok));
}

void TestGuiVault::testPasskeyConfirmationDialog()
{
#ifdef KPXC_FEATURE_BROWSER
    using fluent::dialogs_flyouts::ContentDialog;
    if (!VaultDialog::canShowContentDialogOver(m_dbWidget)) {
        QSKIP("Browser prompts open in a window of their own on this platform");
    }
    const auto dir = qEnvironmentVariable("OPENVIREO_VAULT_SCREENSHOT_DIR");

    auto* first = new Entry();
    first->setTitle("Example");
    first->setUsername("alice");
    first->setGroup(m_workGroup);
    auto* second = new Entry();
    second->setTitle("Example (old)");
    second->setUsername("alice");
    second->setGroup(m_workGroup);

    // Registering over existing passkeys shows a content dialog over the window, with the passkeys as choices
    // and Update as its secondary command
    {
        BrowserPasskeysConfirmationDialog dialog(m_dbWidget);
        dialog.registerCredential("alice", "example.com", {first, second}, 60000);
        bool shown = false;
        QTimer::singleShot(0, this, [&] {
            auto* content = m_mainWindow->findChild<ContentDialog*>("passkeyConfirmationDialog");
            QVERIFY(content);
            QTRY_VERIFY(content->isVisible());
            shown = true;
            QCOMPARE(content->title(), BrowserPasskeysConfirmationDialog::tr("Existing passkey found"));
            QCOMPARE(content->primaryButtonText(), BrowserPasskeysConfirmationDialog::tr("Register new"));
            QCOMPARE(content->secondaryButtonText(), BrowserPasskeysConfirmationDialog::tr("Update"));
            QCOMPARE(content->defaultButton(), int(ContentDialog::Primary));
            QCOMPARE(content->findChild<QLabel*>("passkeyRelyingParty")->text(), QString("example.com"));
            QVERIFY(content->findChild<QWidget*>("passkeyUsername")->isVisible());
            QVERIFY(content->findChild<QWidget*>("passkeyHint")->isVisible());
            QVERIFY(content->findChild<QWidget*>("passkeyTimeoutProgress")->isVisible());
            QVERIFY(!content->findChild<QWidget*>("passkeyTimeout")->property("text").toString().isEmpty());
            auto choices = content->findChild<QWidget*>("passkeyEntryList")->findChildren<QRadioButton*>();
            QCOMPARE(choices.size(), 2);
            QVERIFY(choices[0]->isChecked());
            QVERIFY(choices[1]->isVisible());
            if (!dir.isEmpty()) {
                QTest::qWait(300);
                m_mainWindow->grab().save(QDir(dir).absoluteFilePath("vault-passkey-register.png"));
            }
            // Picking the old passkey and updating replaces it
            choices[1]->setChecked(true);
            emit content->secondaryButtonClicked();
            content->done(ContentDialog::ResultSecondary);
        });
        QCOMPARE(dialog.exec(), int(QDialog::Accepted));
        QVERIFY(shown);
        QVERIFY(dialog.isPasskeyUpdated());
        QCOMPARE(dialog.getSelectedEntry(), second);
    }
    QTRY_VERIFY(!m_mainWindow->findChild<ContentDialog*>("passkeyConfirmationDialog"));

    // Authenticating offers no update and no username, and Escape cancels
    {
        BrowserPasskeysConfirmationDialog dialog(m_dbWidget);
        dialog.authenticateCredential({first}, "example.com", 60000);
        QTimer::singleShot(0, this, [&] {
            auto* content = m_mainWindow->findChild<ContentDialog*>("passkeyConfirmationDialog");
            QVERIFY(content);
            QTRY_VERIFY(content->isVisible());
            QCOMPARE(content->title(), BrowserPasskeysConfirmationDialog::tr("Authenticate passkey"));
            QCOMPARE(content->secondaryButtonText(), QString());
            QVERIFY(!content->findChild<QWidget*>("passkeyUsername")->isVisible());
            QVERIFY(!content->findChild<QWidget*>("passkeyHint")->isVisible());
            QTest::keyClick(content, Qt::Key_Escape);
        });
        QCOMPARE(dialog.exec(), int(QDialog::Rejected));
        QVERIFY(!dialog.isPasskeyUpdated());
    }

    // Enter uses the chosen passkey
    {
        BrowserPasskeysConfirmationDialog dialog(m_dbWidget);
        dialog.authenticateCredential({first, second}, "example.com", 60000);
        QTimer::singleShot(0, this, [&] {
            auto* content = m_mainWindow->findChild<ContentDialog*>("passkeyConfirmationDialog");
            QVERIFY(content);
            QTRY_VERIFY(content->isVisible());
            QTest::keyClick(content, Qt::Key_Return);
        });
        QTimer::singleShot(5000, &dialog, &QDialog::reject);
        QCOMPARE(dialog.exec(), int(QDialog::Accepted));
        QCOMPARE(dialog.getSelectedEntry(), first);
    }

    // Registering without existing passkeys shows no choices, and running out of time cancels
    {
        BrowserPasskeysConfirmationDialog dialog(m_dbWidget);
        dialog.registerCredential("alice", "example.com", {}, 1000);
        QTimer::singleShot(0, this, [&] {
            auto* content = m_mainWindow->findChild<ContentDialog*>("passkeyConfirmationDialog");
            QVERIFY(content);
            QCOMPARE(content->title(), BrowserPasskeysConfirmationDialog::tr("Register passkey"));
            QCOMPARE(content->secondaryButtonText(), BrowserPasskeysConfirmationDialog::tr("Add to existing entry"));
            QVERIFY(content->findChild<QWidget*>("passkeyEntryList")->isHidden());
        });
        QElapsedTimer elapsed;
        elapsed.start();
        QCOMPARE(dialog.exec(), int(QDialog::Rejected));
        QVERIFY(elapsed.elapsed() < 5000);
        QCOMPARE(dialog.getSelectedEntry(), nullptr);
    }

    delete first;
    delete second;
#else
    QSKIP("Browser integration is not built");
#endif
}

void TestGuiVault::testPasskeyConfirmationWindow()
{
#ifdef KPXC_FEATURE_BROWSER
    // Without a visible window to show over (and always on Windows) the prompt is a Fluent window of its own, kept
    // above the browser. A hidden parent window takes that path on every platform.
    QWidget hiddenWindow;
    QVERIFY(!VaultDialog::canShowContentDialogOver(&hiddenWindow));
    auto* first = new Entry();
    first->setTitle("Example");
    first->setUsername("alice");
    first->setGroup(m_workGroup);

    auto findButton = [](QWidget* window, const QString& text) -> QPushButton* {
        for (auto* box : window->findChildren<QDialogButtonBox*>()) {
            for (auto* button : box->findChildren<QPushButton*>()) {
                if (button->text() == text) {
                    return button;
                }
            }
        }
        return nullptr;
    };

    // Update answers with the existing passkey and marks it updated
    {
        BrowserPasskeysConfirmationDialog dialog(&hiddenWindow);
        dialog.registerCredential("alice", "example.com", {first}, 60000);
        bool shown = false;
        QTimer::singleShot(0, this, [&] {
            QWidget* window = nullptr;
            QTRY_VERIFY(window = topLevelNamed("passkeyConfirmationDialog"));
            QVERIFY(qobject_cast<VaultDialog*>(window));
            QVERIFY(window->windowFlags().testFlag(Qt::WindowStaysOnTopHint));
            QCOMPARE(window->windowTitle(), BrowserPasskeysConfirmationDialog::tr("Existing passkey found"));
            QVERIFY(findButton(window, BrowserPasskeysConfirmationDialog::tr("Register new")));
            auto* update = findButton(window, BrowserPasskeysConfirmationDialog::tr("Update"));
            QVERIFY(update);
            shown = true;
            update->click();
        });
        QTimer::singleShot(10000, &dialog, &QDialog::reject);
        QCOMPARE(dialog.exec(), int(QDialog::Accepted));
        QVERIFY(shown);
        QVERIFY(dialog.isPasskeyUpdated());
    }

    // Authenticating offers no update, and running out of time closes the window
    {
        BrowserPasskeysConfirmationDialog dialog(&hiddenWindow);
        dialog.authenticateCredential({first}, "example.com", 1000);
        bool shown = false;
        QTimer::singleShot(0, this, [&] {
            QWidget* window = nullptr;
            QTRY_VERIFY(window = topLevelNamed("passkeyConfirmationDialog"));
            QVERIFY(!findButton(window, BrowserPasskeysConfirmationDialog::tr("Update")));
            shown = true;
        });
        QCOMPARE(dialog.exec(), int(QDialog::Rejected));
        QVERIFY(shown);
        QVERIFY(!dialog.isPasskeyUpdated());
        QTRY_VERIFY(!topLevelNamed("passkeyConfirmationDialog"));
    }

    delete first;
#else
    QSKIP("Browser integration is not built");
#endif
}

void TestGuiVault::testAccessControlDialog()
{
#ifdef KPXC_FEATURE_BROWSER
    if (!VaultDialog::canShowContentDialogOver(m_dbWidget)) {
        QSKIP("Browser prompts open in a window of their own on this platform");
    }
    using fluent::dialogs_flyouts::ContentDialog;
    const auto dir = qEnvironmentVariable("OPENVIREO_VAULT_SCREENSHOT_DIR");

    auto* first = new Entry();
    first->setTitle("Example");
    first->setUsername("alice");
    first->setGroup(m_workGroup);
    auto* second = new Entry();
    second->setTitle("Example (work)");
    second->setUsername("alice@work");
    second->setGroup(m_workGroup);
    auto* third = new Entry();
    third->setTitle("Example (old)");
    third->setUsername("bob");
    third->setGroup(m_workGroup);
    const QList<Entry*> entries{first, second, third};

    // The request shows as a content dialog over the window, with each entry checked and Remember as a toggle
    {
        BrowserAccessControlDialog dialog(m_dbWidget);
        dialog.setEntries(entries, "https://example.com/login", false);
        // A failed check above leaves the dialog open, so it closes itself rather than hang the test
        QTimer::singleShot(10000, &dialog, &QDialog::reject);
        bool shown = false;
        QTimer::singleShot(0, this, [&] {
            auto* content = m_mainWindow->findChild<ContentDialog*>("accessControlDialog");
            QVERIFY(content);
            QTRY_VERIFY(content->isVisible());
            shown = true;
            QCOMPARE(content->title(), BrowserAccessControlDialog::tr("Allow access?"));
            QCOMPARE(content->primaryButtonText(), BrowserAccessControlDialog::tr("Allow all"));
            QCOMPARE(content->secondaryButtonText(), QString());
            QCOMPARE(content->defaultButton(), int(ContentDialog::Primary));
            QVERIFY(content->findChild<QLabel*>("accessMessage")->text().contains("https://example.com"));
            auto* remember = content->findChild<QCheckBox*>("rememberDecisionCheckBox");
            QVERIFY(remember->isVisible());
            for (int i = 0; i < 3; ++i) {
                QVERIFY(content->findChild<QAbstractButton*>(QString("accessEntryChoice%1").arg(i))->isChecked());
            }
            if (!dir.isEmpty()) {
                QTest::qWait(300);
                m_mainWindow->grab().save(QDir(dir).absoluteFilePath("vault-access-control.png"));
            }

            // Unchecking one entry and disabling another allows the rest
            content->findChild<QAbstractButton*>("accessEntryChoice1")->setChecked(false);
            auto* disable = content->findChild<QAbstractButton*>("accessEntryDisable2");
            disable->click();
            auto* disabledChoice = content->findChild<QAbstractButton*>("accessEntryChoice2");
            QVERIFY(!disabledChoice->isEnabled());
            QVERIFY(!disabledChoice->isChecked());
            QVERIFY(content->findChild<QLabel*>("accessEntryTitle2")->font().strikeOut());
            // The row says it won't fill, its pill offers Undo, and Allow counts what's left
            QVERIFY(content->findChild<QLabel*>("accessEntryDisabledPill2")->isVisible());
            QCOMPARE(qobject_cast<QPushButton*>(disable)->text(), BrowserAccessControlDialog::tr("Undo"));
            QVERIFY(!content->findChild<QLabel*>("accessEntryDisabledPill0")->isVisible());
            if (!dir.isEmpty()) {
                QTest::qWait(300);
                m_mainWindow->grab().save(QDir(dir).absoluteFilePath("vault-access-control-disabled.png"));
            }
            QCOMPARE(content->findChild<QLabel*>("accessEntryUsername0")->text(), QString("alice"));
            remember->setChecked(true);
            QTest::keyClick(content, Qt::Key_Return);
        });
        QCOMPARE(dialog.exec(), int(QDialog::Accepted));
        QVERIFY(shown);
        QVERIFY(dialog.remember());
        const auto selected = dialog.getEntries(SelectionType::Selected);
        QCOMPARE(selected.size(), 1);
        QCOMPARE(selected.first()->row(), 0);
        const auto disabled = dialog.getEntries(SelectionType::Disabled);
        QCOMPARE(disabled.size(), 1);
        QCOMPARE(disabled.first()->row(), 2);
    }
    QTRY_VERIFY(!m_mainWindow->findChild<ContentDialog*>("accessControlDialog"));

    // Nothing to allow leaves only Deny All, and Escape denies; HTTP authentication has nothing to remember
    {
        BrowserAccessControlDialog dialog(m_dbWidget);
        dialog.setEntries({first}, "https://example.com", true);
        QTimer::singleShot(0, this, [&] {
            auto* content = m_mainWindow->findChild<ContentDialog*>("accessControlDialog");
            QVERIFY(content);
            QTRY_VERIFY(content->isVisible());
            QVERIFY(!content->findChild<QCheckBox*>("rememberDecisionCheckBox")->isVisible());
            QPushButton* allow = nullptr;
            for (auto* button : content->findChildren<QPushButton*>()) {
                if (button->text() == content->primaryButtonText()) {
                    allow = button;
                }
            }
            QVERIFY(allow);
            QVERIFY(allow->isEnabled());
            content->findChild<QAbstractButton*>("accessEntryChoice0")->setChecked(false);
            QVERIFY(!allow->isEnabled());
            QTest::keyClick(content, Qt::Key_Escape);
        });
        QCOMPARE(dialog.exec(), int(QDialog::Rejected));
        QVERIFY(!dialog.remember());
    }

    // Without a window to show over, the request shows as a Fluent window of its own with the same cards
    {
        BrowserAccessControlDialog dialog(nullptr);
        dialog.setEntries(entries, "https://example.com/login", false);
        QTimer::singleShot(10000, &dialog, &QDialog::reject);
        bool shown = false;
        QTimer::singleShot(0, this, [&] {
            QTRY_VERIFY(dialog.isVisible());
            shown = true;
            QVERIFY(!m_mainWindow->findChild<ContentDialog*>("accessControlDialog"));
            QVERIFY(dialog.findChild<QLabel*>("accessTitle")->isVisible());
            QVERIFY(!dialog.findChild<QTableWidget*>()->isVisible());
            auto* allow = dialog.findChild<QPushButton*>("accessAllow");
            QVERIFY(allow->isVisible());
            QVERIFY(allow->isEnabled());
            if (!dir.isEmpty()) {
                QTest::qWait(300);
                dialog.grab().save(QDir(dir).absoluteFilePath("vault-access-control-window.png"));
            }
            for (int i = 0; i < 3; ++i) {
                dialog.findChild<QAbstractButton*>(QString("accessEntryChoice%1").arg(i))->setChecked(false);
            }
            QVERIFY(!allow->isEnabled());
            dialog.findChild<QAbstractButton*>("accessEntryChoice1")->setChecked(true);
            QVERIFY(allow->isEnabled());
            allow->click();
        });
        QCOMPARE(dialog.exec(), int(QDialog::Accepted));
        QVERIFY(shown);
        const auto selected = dialog.getEntries(SelectionType::Selected);
        QCOMPARE(selected.size(), 1);
        QCOMPARE(selected.first()->row(), 1);
    }

    // Locking the database denies the request
    {
        BrowserAccessControlDialog dialog(m_dbWidget);
        dialog.setEntries({first}, "https://example.com", false);
        QTimer::singleShot(0, this, [&] {
            QVERIFY(m_mainWindow->findChild<ContentDialog*>("accessControlDialog"));
            dialog.reject();
        });
        QCOMPARE(dialog.exec(), int(QDialog::Rejected));
    }

    qDeleteAll(entries);
#else
    QSKIP("Browser integration is not built");
#endif
}

void TestGuiVault::testKeyAssociationDialog()
{
#ifdef KPXC_FEATURE_BROWSER
    using fluent::dialogs_flyouts::ContentDialog;
    const auto dir = qEnvironmentVariable("OPENVIREO_VAULT_SCREENSHOT_DIR");
    if (!VaultDialog::canShowContentDialogOver(m_dbWidget)) {
        QSKIP("Browser prompts open in a window of their own on this platform");
    }
    QVERIFY(BrowserKeyAssociationDialog::canShowOver(m_dbWidget));
    auto nameInUse = [](const QString& name) { return name == "firefox-desktop"; };

    auto findSave = [](ContentDialog* dialog) -> QPushButton* {
        for (auto* button : dialog->findChildren<QPushButton*>()) {
            if (button->text() == dialog->primaryButtonText()) {
                return button;
            }
        }
        return nullptr;
    };

    // The request names the database, the field takes focus, and saving waits for a name
    {
        BrowserKeyAssociationDialog dialog("Passwords", nameInUse, m_mainWindow.data());
        QTimer::singleShot(10000, &dialog, &QDialog::reject);
        bool shown = false;
        QTimer::singleShot(0, this, [&] {
            QTRY_VERIFY(dialog.isVisible());
            shown = true;
            QCOMPARE(dialog.title(), BrowserKeyAssociationDialog::tr("Connect a browser?"));
            QCOMPARE(dialog.defaultButton(), int(ContentDialog::Primary));
            QVERIFY(dialog.findChild<QLabel*>("keyAssociationMessage")->text().contains("Passwords"));
            auto* name = dialog.findChild<QLineEdit*>("keyAssociationName");
            // Focus within the dialog, which holds whether or not the test app is the active one
            QTRY_COMPARE(dialog.focusWidget(), static_cast<QWidget*>(name));
            auto* save = findSave(&dialog);
            QVERIFY(save);
            QVERIFY(!save->isEnabled());
            QTest::keyClicks(name, "   ");
            QVERIFY(!save->isEnabled());
            name->clear();

            // A name in use relabels the command and says what saving does
            QTest::keyClicks(name, "firefox-desktop");
            QVERIFY(save->isEnabled());
            QCOMPARE(save->text(), BrowserKeyAssociationDialog::tr("Replace and allow access"));
            QVERIFY(dialog.findChild<QLabel*>("keyAssociationHint")->text().contains("already exists"));
            QVERIFY(dialog.replacesExisting());
            QVERIFY(dialog.hintIsCaution());
            if (!dir.isEmpty()) {
                QTest::qWait(300);
                m_mainWindow->grab().save(QDir(dir).absoluteFilePath("vault-key-association-replace.png"));
            }

            name->clear();
            QTest::keyClicks(name, " chrome-laptop ");
            QCOMPARE(save->text(), BrowserKeyAssociationDialog::tr("Save and allow access"));
            QVERIFY(!dialog.replacesExisting());
            QVERIFY(!dialog.hintIsCaution());
            if (!dir.isEmpty()) {
                QTest::qWait(300);
                m_mainWindow->grab().save(QDir(dir).absoluteFilePath("vault-key-association.png"));
            }
            QTest::keyClick(name, Qt::Key_Return);
        });
        QCOMPARE(dialog.exec(), int(QDialog::Accepted));
        QVERIFY(shown);
        QCOMPARE(dialog.name(), QString("chrome-laptop"));
    }

    // Escape cancels
    {
        BrowserKeyAssociationDialog dialog("Passwords", nameInUse, m_mainWindow.data());
        QTimer::singleShot(0, this, [&] {
            QTRY_VERIFY(dialog.isVisible());
            QTest::keyClicks(dialog.findChild<QLineEdit*>("keyAssociationName"), "edge");
            QTest::keyClick(&dialog, Qt::Key_Escape);
        });
        QCOMPARE(dialog.exec(), int(QDialog::Rejected));
    }

    // Locking the database cancels, as BrowserService connects it
    {
        BrowserKeyAssociationDialog dialog("Passwords", nameInUse, m_mainWindow.data());
        connect(m_dbWidget, SIGNAL(databaseLockRequested()), &dialog, SLOT(reject()));
        QTimer::singleShot(0, this, [&] {
            QTRY_VERIFY(dialog.isVisible());
            dialog.reject();
        });
        QCOMPARE(dialog.exec(), int(QDialog::Rejected));
    }
#else
    QSKIP("Browser integration is not built");
#endif
}

void TestGuiVault::testNewDatabaseModal()
{
    const int tabsBefore = m_tabWidget->count();
    auto* newAction = m_mainWindow->findChild<QAction*>("actionDatabaseNew");

    // The modal waits like the wizard did, so drive it from inside its event loop
    QStringList titles;
    QList<int> steps;
    QString lastButton;
    bool backHiddenOnFirst = false;
    bool nameKept = false;
    bool coversWindow = false;
    QTimer::singleShot(0, this, [&] {
        auto* modal = m_mainWindow->findChild<VaultNewDatabaseModal*>("vaultNewDatabaseModal");
        if (!modal || !modal->isOpen()) {
            return;
        }
        coversWindow = modal->geometry() == m_mainWindow->rect();
        auto* title = modal->findChild<QLabel*>("vaultNewDatabaseStepTitle");
        auto* back = modal->findChild<QPushButton*>("vaultNewDatabaseBack");
        auto* next = modal->findChild<QPushButton*>("vaultNewDatabaseContinue");
        auto* name = modal->findChild<QLineEdit*>("databaseName");
        backHiddenOnFirst = back->isHidden();
        titles << title->text();
        steps << modal->currentStep();

        const auto dir = qEnvironmentVariable("OPENVIREO_VAULT_SCREENSHOT_DIR");
        QTest::keyClicks(name, "Created in a modal");
        if (!dir.isEmpty()) {
            m_mainWindow->grab().save(QDir(dir).absoluteFilePath("vault-new-database-general.png"));
        }
        QTest::mouseClick(next, Qt::LeftButton);
        titles << title->text();
        steps << modal->currentStep();
        if (!dir.isEmpty()) {
            m_mainWindow->grab().save(QDir(dir).absoluteFilePath("vault-new-database-encryption.png"));
        }

        // Back keeps what was entered
        QTest::mouseClick(back, Qt::LeftButton);
        steps << modal->currentStep();
        nameKept = name->text() == "Created in a modal";

        QTest::keyClick(name, Qt::Key_Enter);
        QTest::mouseClick(next, Qt::LeftButton);
        titles << title->text();
        steps << modal->currentStep();
        lastButton = next->text();

        auto* password = modal->findChild<PasswordWidget*>("enterPasswordEdit")->findChild<QLineEdit*>("passwordEdit");
        auto* repeat = modal->findChild<PasswordWidget*>("repeatPasswordEdit")->findChild<QLineEdit*>("passwordEdit");
        QTest::keyClicks(password, "test");
        QTest::keyClicks(repeat, "test");
        if (!dir.isEmpty()) {
            m_mainWindow->grab().save(QDir(dir).absoluteFilePath("vault-new-database-credentials.png"));
        }
        MessageBox::setNextAnswer(MessageBox::ContinueWithWeakPass);
        QTest::mouseClick(next, Qt::LeftButton);
    });
    newAction->trigger();

    QVERIFY(coversWindow);
    QVERIFY(backHiddenOnFirst);
    QCOMPARE(titles, QStringList({"General", "Encryption", "Database Credentials"}));
    QCOMPARE(steps, QList<int>({0, 1, 0, 2}));
    QVERIFY(nameKept);
    QCOMPARE(lastButton, QString("Create Database"));
    QTRY_VERIFY(!m_mainWindow->findChild<VaultNewDatabaseModal*>());
    QCOMPARE(m_tabWidget->count(), tabsBefore + 1);
    auto* created = m_tabWidget->currentDatabaseWidget();
    QCOMPARE(created->database()->metadata()->name(), QString("Created in a modal"));
    QVERIFY(created->database()->key());
    QVERIFY(created->database()->kdf());

    MessageBox::setNextAnswer(MessageBox::Discard);
    QVERIFY(m_tabWidget->closeDatabaseTab(created));
    QCOMPARE(m_tabWidget->count(), tabsBefore);

    // Escape sets it aside without a new database
    bool cancelled = false;
    QTimer::singleShot(0, this, [&] {
        auto* modal = m_mainWindow->findChild<VaultNewDatabaseModal*>("vaultNewDatabaseModal");
        if (modal && modal->isOpen()) {
            QTest::keyClick(m_mainWindow->focusWidget(), Qt::Key_Escape);
            cancelled = !modal->isOpen();
        }
    });
    newAction->trigger();
    QVERIFY(cancelled);
    QTRY_VERIFY(!m_mainWindow->findChild<VaultNewDatabaseModal*>());
    QCOMPARE(m_tabWidget->count(), tabsBefore);
    m_tabWidget->setCurrentWidget(m_dbWidget);
}

void TestGuiVault::testImportModal()
{
    const int tabsBefore = m_tabWidget->count();
    const int entriesBefore = m_db->rootGroup()->entriesRecursive().size();
    const auto groupsBefore = m_db->rootGroup()->children();
    // Wide enough for the tiles to share it in columns
    const auto sizeBefore = m_mainWindow->size();
    m_mainWindow->resize(1180, 720);
    auto* importAction = m_mainWindow->findChild<QAction*>("actionImport");
    const auto dir = qEnvironmentVariable("OPENVIREO_VAULT_SCREENSHOT_DIR");
    auto screenshot = [&](const QString& name) {
        if (!dir.isEmpty()) {
            m_mainWindow->grab().save(QDir(dir).absoluteFilePath(name));
        }
    };

    importAction->trigger();
    auto* modal = m_mainWindow->findChild<VaultImportModal*>("vaultImportModal");
    QVERIFY(modal);
    QVERIFY(modal->isOpen());
    QCOMPARE(modal->geometry(), m_mainWindow->rect());
    // The wizard shows in the modal, not in a window of its own
    auto* wizard = modal->findChild<ImportWizard*>();
    QVERIFY(wizard);
    QVERIFY(!wizard->isWindow());

    auto* title = modal->findChild<QLabel*>("vaultImportStepTitle");
    auto* back = modal->findChild<QPushButton*>("vaultImportBack");
    auto* next = modal->findChild<QPushButton*>("vaultImportContinue");
    auto* sources = modal->findChild<QListWidget*>("importTypeList");
    auto* fileEdit = modal->findChild<QLineEdit*>("importFileEdit");
    QVERIFY(title && back && next && sources && fileEdit);

    // Choosing the source is a step of its own
    QCOMPARE(modal->currentStep(), int(VaultImportModal::SourceStep));
    QCOMPARE(title->text(), QString("Choose a source"));
    QVERIFY(back->isHidden());
    QVERIFY(next->isEnabled());
    QVERIFY(sources->isVisible());
    QVERIFY(!fileEdit->isVisible());
    QCOMPARE(m_mainWindow->focusWidget(), sources);
    // The tiles share the width in columns
    QTRY_COMPARE(sources->visualItemRect(sources->item(1)).top(), sources->visualItemRect(sources->item(0)).top());
    for (int i = 0; i < sources->count(); ++i) {
        if (sources->item(i)->data(Qt::UserRole) == ImportWizard::IMPORT_BITWARDEN) {
            sources->setCurrentRow(i);
        }
    }
    screenshot("vault-import-source.png");

    // The tiles settle on a number of columns at any width instead of flipping between them
    for (int width = 900; width <= 1300; width += 10) {
        m_mainWindow->resize(width, 720);
        QTest::qWait(30);
        const auto settled = sources->gridSize();
        QTest::qWait(60);
        QVERIFY2(sources->gridSize() == settled, qPrintable(QString("Columns flip at a width of %1").arg(width)));
    }
    m_mainWindow->resize(1180, 720);
    QTRY_COMPARE(sources->visualItemRect(sources->item(1)).top(), sources->visualItemRect(sources->item(0)).top());

    // Double-clicking a tile moves on to its details, which ask for a file before continuing
    const auto tile = sources->visualItemRect(sources->currentItem()).center();
    QTest::mouseClick(sources->viewport(), Qt::LeftButton, Qt::NoModifier, tile);
    QTest::mouseDClick(sources->viewport(), Qt::LeftButton, Qt::NoModifier, tile);
    QCOMPARE(modal->currentStep(), int(VaultImportModal::DetailsStep));
    QCOMPARE(title->text(), QString("Bitwarden"));
    QVERIFY(!back->isHidden());
    QVERIFY(!sources->isVisible());
    QVERIFY(fileEdit->isVisible());
    QVERIFY(modal->findChild<PasswordWidget*>("passwordEdit")->isVisible());
    QVERIFY(!modal->findChild<QLineEdit*>("keyFileEdit")->isVisible());
    QVERIFY(!modal->findChild<QLineEdit*>("downloadCommand")->isVisible());
    QVERIFY(!modal->findChild<QLineEdit*>("serverUrlEdit")->isVisible());
    QVERIFY(!next->isEnabled());
    fileEdit->setText(QDir(KEEPASSX_TEST_DATA_DIR).absoluteFilePath("bitwarden_export.json"));
    QVERIFY(next->isEnabled());
    auto* existing = modal->findChild<QRadioButton*>("existingDatabaseRadio");
    QVERIFY(existing->isEnabled());
    QTest::mouseClick(existing, Qt::LeftButton);
    screenshot("vault-import-details.png");

    // The review previews what the file holds
    QTest::mouseClick(next, Qt::LeftButton);
    QCOMPARE(modal->currentStep(), int(VaultImportModal::ReviewStep));
    QCOMPARE(next->text(), QString("Import"));
    QVERIFY(next->isEnabled());
    auto* table = modal->findChild<QTableWidget*>("importPreviewTable");
    QVERIFY(table);
    QCOMPARE(table->rowCount(), 4);
    QVERIFY(!modal->findChild<QWidget*>("importErrorBar")->isVisible());
    screenshot("vault-import-review.png");

    // Back keeps what was entered, and a finished step in the sidebar goes back to it
    QTest::mouseClick(back, Qt::LeftButton);
    QCOMPARE(modal->currentStep(), int(VaultImportModal::DetailsStep));
    QCOMPARE(fileEdit->text(), QDir(KEEPASSX_TEST_DATA_DIR).absoluteFilePath("bitwarden_export.json"));
    QVERIFY(existing->isChecked());
    QTest::mouseClick(next, Qt::LeftButton);
    QCOMPARE(modal->currentStep(), int(VaultImportModal::ReviewStep));

    QTest::mouseClick(next, Qt::LeftButton);
    QTRY_VERIFY(!m_mainWindow->findChild<VaultImportModal*>());
    QCOMPARE(m_tabWidget->count(), tabsBefore);
    QCOMPARE(m_db->rootGroup()->entriesRecursive().size(), entriesBefore + 4);

    // A file that can't be read shows its error in the modal and can't be imported
    importAction->trigger();
    modal = m_mainWindow->findChild<VaultImportModal*>("vaultImportModal");
    QVERIFY(modal && modal->isOpen());
    next = modal->findChild<QPushButton*>("vaultImportContinue");
    sources = modal->findChild<QListWidget*>("importTypeList");
    for (int i = 0; i < sources->count(); ++i) {
        if (sources->item(i)->data(Qt::UserRole) == ImportWizard::IMPORT_PROTONPASS) {
            sources->setCurrentRow(i);
        }
    }
    QTest::keyClick(sources, Qt::Key_Enter);
    QCOMPARE(modal->currentStep(), int(VaultImportModal::DetailsStep));
    // Proton Pass exports aren't locked, so there are no credentials to ask for
    QVERIFY(!modal->findChild<PasswordWidget*>("passwordEdit")->isVisible());
    modal->findChild<QLineEdit*>("importFileEdit")
        ->setText(QDir(KEEPASSX_TEST_DATA_DIR).absoluteFilePath("missing_protonpass_export.json"));
    QTest::mouseClick(next, Qt::LeftButton);
    QCOMPARE(modal->currentStep(), int(VaultImportModal::ReviewStep));
    QTRY_VERIFY(modal->findChild<QWidget*>("importErrorBar")->isVisible());
    QVERIFY(!next->isEnabled());
    screenshot("vault-import-error.png");

    // Escape sets it aside
    QTest::keyClick(m_mainWindow->focusWidget(), Qt::Key_Escape);
    QTRY_VERIFY(!m_mainWindow->findChild<VaultImportModal*>());
    QCOMPARE(m_tabWidget->count(), tabsBefore);
    QCOMPARE(m_db->rootGroup()->entriesRecursive().size(), entriesBefore + 4);

    // A .kdbx into an existing database: Merge or Add as copies; without an account there is no new vault
    importAction->trigger();
    modal = m_mainWindow->findChild<VaultImportModal*>("vaultImportModal");
    QVERIFY(modal && modal->isOpen());
    next = modal->findChild<QPushButton*>("vaultImportContinue");
    sources = modal->findChild<QListWidget*>("importTypeList");
    for (int i = 0; i < sources->count(); ++i) {
        if (sources->item(i)->data(Qt::UserRole) == ImportWizard::IMPORT_KEEPASS2) {
            sources->setCurrentRow(i);
        }
    }
    QTest::keyClick(sources, Qt::Key_Enter);
    QCOMPARE(modal->currentStep(), int(VaultImportModal::DetailsStep));
    QVERIFY(modal->findChild<QLineEdit*>("keyFileEdit")->isVisible());
    QVERIFY(!modal->findChild<QRadioButton*>("newVaultRadio")->isVisible());
    auto* kdbxModes = modal->findChild<QWidget*>("importKdbxModes");
    QVERIFY(!kdbxModes->isVisible());
    QTest::mouseClick(modal->findChild<QRadioButton*>("existingDatabaseRadio"), Qt::LeftButton);
    QVERIFY(kdbxModes->isVisible());
    const auto kdbxPath = QDir(KEEPASSX_TEST_DATA_DIR).absoluteFilePath("MergeDatabase.kdbx");
    modal->findChild<QLineEdit*>("importFileEdit")->setText(kdbxPath);
    modal->findChild<ImportWizard*>()->setField("ImportPassword", "a");
    QTest::mouseClick(modal->findChild<QRadioButton*>("importCopiesRadio"), Qt::LeftButton);
    // The card holding the choices grows to show both
    QTRY_VERIFY(kdbxModes->height() >= kdbxModes->sizeHint().height());
    for (auto* scroll = kdbxModes->parentWidget(); scroll; scroll = scroll->parentWidget()) {
        if (auto* area = qobject_cast<QScrollArea*>(scroll)) {
            area->ensureWidgetVisible(kdbxModes);
            break;
        }
    }
    screenshot("vault-import-kdbx.png");
    QTest::mouseClick(next, Qt::LeftButton);
    QCOMPARE(modal->currentStep(), int(VaultImportModal::ReviewStep));
    QTRY_VERIFY(next->isEnabled());
    QString readError;
    const auto kdbxEntries = KdbxImport::read(kdbxPath, "a", {}, &readError)->rootGroup()->entriesRecursive().size();
    const auto entriesNow = m_db->rootGroup()->entriesRecursive().size();
    QTest::mouseClick(next, Qt::LeftButton);
    QTRY_VERIFY(!m_mainWindow->findChild<VaultImportModal*>());
    QVERIFY(kdbxEntries > 0);
    QCOMPARE(m_db->rootGroup()->entriesRecursive().size(), entriesNow + kdbxEntries);

    // Leave the database as the other tests expect it
    for (auto group : m_db->rootGroup()->children()) {
        if (!groupsBefore.contains(group)) {
            delete group;
        }
    }
    QCOMPARE(m_db->rootGroup()->entriesRecursive().size(), entriesBefore);
    m_mainWindow->resize(sizeBefore);
}

void TestGuiVault::testMenuClickSurvivesLostHighlight()
{
    VaultMenu menu;
    menu.addAction("First");
    auto* second = menu.addAction("Second");
    int triggered = 0;
    connect(second, &QAction::triggered, this, [&] { ++triggered; });
    menu.popup(m_mainWindow->mapToGlobal(QPoint(40, 40)));
    QTRY_VERIFY(menu.isVisible());

    // On macOS, raising the menu on press sends it a Leave that drops the highlight before the release
    const auto pos = menu.actionGeometry(second).center();
    QTest::mouseMove(&menu, pos);
    QTest::mousePress(&menu, Qt::LeftButton, {}, pos);
    menu.setActiveAction(nullptr);
    QTest::mouseRelease(&menu, Qt::LeftButton, {}, pos);
    QCOMPARE(triggered, 1);
    QVERIFY(!menu.isVisible());
}

void TestGuiVault::testAutoTypeSettingsPage()
{
    m_mainWindow->findChild<QAction*>("actionSettings")->trigger();
    auto* settingsWidget = m_mainWindow->findChild<ApplicationSettingsWidget*>();
    QTRY_VERIFY(settingsWidget->isVisible());

    // Auto-Type is a category of its own rather than a tab on the General page
    QVERIFY(!settingsWidget->findChild<QTabWidget*>("generalSettingsTabWidget"));
    auto* categories = settingsWidget->findChild<QListWidget*>("categoryList");
    QCOMPARE(categories->item(0)->text(), QString("General"));
    QCOMPARE(categories->item(1)->text(), QString("Security"));
    QCOMPARE(categories->item(2)->text(), QString("Auto-Type"));

    categories->setCurrentRow(2);
    auto* pages = settingsWidget->findChild<QStackedWidget*>("stackedWidget");
    QCOMPARE(pages->currentIndex(), 2);
    auto* autoTypePage = pages->currentWidget()->findChild<QWidget*>("ApplicationSettingsWidgetAutoType");
    QVERIFY(autoTypePage);
    QVERIFY(autoTypePage->findChild<QWidget*>("autoTypeShortcutWidget"));
    QVERIFY(autoTypePage->findChild<QWidget*>("autoTypeAskCheckBox")->isVisibleTo(settingsWidget));

    categories->setCurrentRow(0);
    QTest::keyClick(settingsWidget, Qt::Key_Escape);
    QTRY_VERIFY(!settingsWidget->isVisible());
}

void TestGuiVault::testFeatureSettingsPages()
{
    m_mainWindow->findChild<QAction*>("actionSettings")->trigger();
    auto* settingsWidget = m_mainWindow->findChild<ApplicationSettingsWidget*>();
    QTRY_VERIFY(settingsWidget->isVisible());
    auto* categories = settingsWidget->findChild<QListWidget*>("categoryList");
    auto* pages = settingsWidget->findChild<QStackedWidget*>("stackedWidget");

    // The Browser Integration and SSH Agent pages show settings cards in place of their forms
    const QList<QPair<QString, QString>> features = {
#ifdef KPXC_FEATURE_BROWSER
        {"Browser Integration", "enableBrowserSupport"},
#endif
#ifdef KPXC_FEATURE_SSHAGENT
        {"SSH Agent", "enableSSHAgentCheckBox"},
#endif
    };
    for (const auto& feature : features) {
        const auto items = categories->findItems(feature.first, Qt::MatchExactly);
        QCOMPARE(items.size(), 1);
        categories->setCurrentItem(items.first());
        auto* page = pages->currentWidget();
        auto* toggle = page->findChild<QAbstractButton*>(feature.second);
        QVERIFY(toggle);
        QVERIFY(toggle->isVisibleTo(settingsWidget));
        QVERIFY(page->findChild<QWidget*>(feature.second + "Switch")->isVisibleTo(settingsWidget));
        QVERIFY(!page->findChild<QWidget*>("vaultSettingsPageForm")->isVisibleTo(settingsWidget));
    }

    categories->setCurrentRow(0);
    QTest::keyClick(settingsWidget, Qt::Key_Escape);
    QTRY_VERIFY(!settingsWidget->isVisible());
}

void TestGuiVault::testBrowserExtensionLinks()
{
#ifndef KPXC_FEATURE_BROWSER
    QSKIP("Browser integration is not built");
#else
    m_mainWindow->findChild<QAction*>("actionSettings")->trigger();
    auto* settingsWidget = m_mainWindow->findChild<ApplicationSettingsWidget*>();
    QTRY_VERIFY(settingsWidget->isVisible());
    auto* categories = settingsWidget->findChild<QListWidget*>("categoryList");
    auto* pages = settingsWidget->findChild<QStackedWidget*>("stackedWidget");
    const auto items = categories->findItems("Browser Integration", Qt::MatchExactly);
    QCOMPARE(items.size(), 1);
    categories->setCurrentItem(items.first());
    auto* page = pages->currentWidget();

    // The stores for OpenVireo Browser sit under the switch
    auto* firefox = page->findChild<fluent::basicinput::HyperlinkButton*>("browserExtensionFirefoxLink");
    auto* chrome = page->findChild<fluent::basicinput::HyperlinkButton*>("browserExtensionChromeLink");
    QVERIFY(firefox);
    QVERIFY(chrome);
    QCOMPARE(firefox->url(), QUrl("https://addons.mozilla.org/firefox/addon/openvireo/"));
    QCOMPARE(chrome->url(), QUrl("https://chromewebstore.google.com/detail/ogecgkbokcjipobddojjhapbfcppghcf"));

    // With the integration on and no browser connected to the open vault, the page leads with the stores
    auto* toggle = page->findChild<QAbstractButton*>("enableBrowserSupport");
    auto* prompt = page->findChild<fluent::status_info::InfoBar*>("browserExtensionPrompt");
    QVERIFY(prompt);
    QVERIFY(prompt->findChild<QAbstractButton*>("browserExtensionPromptFirefox"));
    QVERIFY(prompt->findChild<QAbstractButton*>("browserExtensionPromptChrome"));
    const auto browserKey = CustomData::getKeyWithPrefix(CustomData::BrowserKeyPrefix, "testgui");
    QVERIFY(!m_db->metadata()->customData()->contains(browserKey));
    toggle->setChecked(false);
    QVERIFY(!prompt->isVisibleTo(settingsWidget));
    QVERIFY(firefox->isVisibleTo(settingsWidget));
    toggle->setChecked(true);
    QVERIFY(prompt->isVisibleTo(settingsWidget));
    // The prompt leads to the same stores, so the links under the switch make way for it
    QVERIFY(!firefox->isVisibleTo(settingsWidget));
    QVERIFY(!chrome->isVisibleTo(settingsWidget));

    // Once a browser has connected, the prompt goes and the links come back
    m_db->metadata()->customData()->set(browserKey, "key");
    toggle->setChecked(false);
    toggle->setChecked(true);
    QVERIFY(!prompt->isVisibleTo(settingsWidget));
    QVERIFY(firefox->isVisibleTo(settingsWidget));
    QVERIFY(chrome->isVisibleTo(settingsWidget));
    m_db->metadata()->customData()->remove(browserKey);

    categories->setCurrentRow(0);
    QTest::keyClick(settingsWidget, Qt::Key_Escape);
    QTRY_VERIFY(!settingsWidget->isVisible());
#endif
}

void TestGuiVault::testSidebarListsOnlyTags()
{
    // Searching happens in the header, so the sidebar lists tags without the searches
    auto* tagView = m_dbWidget->findChild<QListView*>("tagView");
    QVERIFY(tagView);
    QTRY_VERIFY(tagView->isVisible());
    QStringList rows;
    for (int row = 0; row < tagView->model()->rowCount(); ++row) {
        rows << tagView->model()->index(row, 0).data().toString();
    }
    QCOMPARE(rows, m_db->tagList());
    QVERIFY(!rows.contains("Clear Search"));
    QVERIFY(!tagView->selectionModel()->hasSelection());

    auto* tagWidget = m_dbWidget->findChild<QWidget*>("tagWidget");
    auto* tagsHeader = tagWidget->findChild<QAbstractButton*>("vaultTagsHeader");
    QVERIFY(tagsHeader);
    QCOMPARE(tagsHeader->text(), QString("Tags"));
    QVERIFY(tagsHeader->isChecked());

    // Clicking a tag still searches for it
    QTest::mouseClick(
        tagView->viewport(), Qt::LeftButton, {}, tagView->visualRect(tagView->model()->index(0, 0)).center());
    QTRY_VERIFY(m_dbWidget->isSearchActive());
    QVERIFY(m_dbWidget->getCurrentSearch().startsWith("tag:"));
    m_dbWidget->endSearch();
    QVERIFY(!tagView->selectionModel()->hasSelection());
    QVERIFY(!tagView->currentIndex().isValid());

    // The groups get the height the few tags don't need
    auto* groupView = m_dbWidget->findChild<QWidget*>("groupView");
    const int splitterWidth =
        groupView->parentWidget()->style()->pixelMetric(QStyle::PM_SplitterWidth, nullptr, groupView->parentWidget());
    QCOMPARE(groupView->height() + tagWidget->height() + splitterWidth, groupView->parentWidget()->height());

    // The title folds the tags away, and the groups take their room
    const int expandedGroupsHeight = groupView->height();
    QTest::mouseClick(tagsHeader, Qt::LeftButton);
    QVERIFY(!tagsHeader->isChecked());
    QVERIFY(config()->get(Config::GUI_VaultTagsCollapsed).toBool());
    QTRY_VERIFY(!tagView->isVisible());
    QVERIFY(tagsHeader->isVisible());
    QTRY_COMPARE(tagWidget->height(), tagsHeader->height());
    QVERIFY(groupView->height() > expandedGroupsHeight);
    QCOMPARE(groupView->height() + tagWidget->height() + splitterWidth, groupView->parentWidget()->height());

    // It stays folded when the tags change, and the setting reaches the header too
    const auto tags = m_github->tags();
    m_github->setTags(tags + ";folded");
    QVERIFY(!tagView->isVisible());
    m_github->setTags(tags);
    config()->set(Config::GUI_VaultTagsCollapsed, false);
    QVERIFY(tagsHeader->isChecked());
    QTRY_VERIFY(tagView->isVisible());
    QTRY_COMPARE(groupView->height(), expandedGroupsHeight);

    QTest::mouseClick(tagsHeader, Qt::LeftButton);
    QTRY_VERIFY(!tagView->isVisible());
    QTest::mouseClick(tagsHeader, Qt::LeftButton);
    QVERIFY(tagsHeader->isChecked());
    QVERIFY(!config()->get(Config::GUI_VaultTagsCollapsed).toBool());
    QTRY_VERIFY(tagView->isVisible());
}

void TestGuiVault::testListViews()
{
    // Groups, tags and entries scroll with Fluent scroll bars
    auto* groupView = m_dbWidget->findChild<QAbstractItemView*>("groupView");
    auto* tagView = m_dbWidget->findChild<QAbstractItemView*>("tagView");
    auto* entryView = m_dbWidget->findChild<EntryView*>("entryView");
    for (auto* view : {groupView, tagView, static_cast<QAbstractItemView*>(entryView)}) {
        QVERIFY(view);
        QVERIFY(qobject_cast<VaultScrollBar*>(view->verticalScrollBar()));
    }

    // A table with no rows shows what would be there instead of a blank box, and no header
    EntryAttachments attachments;
    EntryAttachmentsWidget widget;
    widget.linkAttachments(&attachments);
    widget.show();
    QVERIFY(QTest::qWaitForWindowExposed(&widget));
    auto* view = widget.findChild<QTableView*>("attachmentsView");
    QVERIFY(qobject_cast<VaultTableDelegate*>(view->itemDelegate()));
    QVERIFY(qobject_cast<VaultScrollBar*>(view->verticalScrollBar()));
    QCOMPARE(Vault::emptyText(view), QString("No attachments yet"));
    QTRY_VERIFY(Vault::isEmptyStateVisible(view));
    QVERIFY(view->horizontalHeader()->isHidden());
    auto* label = view->viewport()->findChild<QLabel*>("vaultEmptyState");
    QVERIFY(label);
    QCOMPARE(label->text(), QString("No attachments yet"));

    // The first row replaces it and brings the header back; the view keeps its model and selection
    attachments.set("notes.txt", QByteArray("hello"));
    QTRY_VERIFY(!Vault::isEmptyStateVisible(view));
    QVERIFY(!label->isVisible());
    QVERIFY(!view->horizontalHeader()->isHidden());
    QCOMPARE(view->model()->rowCount(), 1);
    view->selectRow(0);
    QCOMPARE(view->selectionModel()->selectedRows().size(), 1);
    // Rows are tall enough for Fluent list items, and the stock selection fill is off so the delegate draws it
    QVERIFY(view->rowHeight(0) >= VaultTableDelegate::MinimumRowHeight);
    QCOMPARE(view->palette().color(QPalette::Active, QPalette::Highlight).alpha(), 0);

    attachments.remove("notes.txt");
    QTRY_VERIFY(Vault::isEmptyStateVisible(view));
}

void TestGuiVault::testScreenshots()
{
    const auto dir = qEnvironmentVariable("OPENVIREO_VAULT_SCREENSHOT_DIR");
    if (dir.isEmpty()) {
        QSKIP("Set OPENVIREO_VAULT_SCREENSHOT_DIR to save screenshots");
    }

    selectGroup(m_workGroup);
    selectEntry(m_github);
    for (const auto& theme : {QStringLiteral("light"), QStringLiteral("dark"), QStringLiteral("highcontrast")}) {
        applyScreenshotTheme(theme);
        QApplication::processEvents();
        QTest::qWait(200);
        QVERIFY(m_mainWindow->grab().save(QDir(dir).absoluteFilePath(QString("vault-%1.png").arg(theme))));
        m_mainWindow->findChild<QAction*>("actionEntrySetupTotp")->trigger();
        QApplication::processEvents();
        QTest::qWait(100);
        QVERIFY(m_mainWindow->grab().save(QDir(dir).absoluteFilePath(QString("vault-totp-%1.png").arg(theme))));
        auto* totpModal = m_mainWindow->findChild<VaultModal*>("vaultTotpSetupModal");
        totpModal->findChild<QRadioButton*>("radioCustom")->setChecked(true);
        QApplication::processEvents();
        QTest::qWait(100);
        QVERIFY(m_mainWindow->grab().save(QDir(dir).absoluteFilePath(QString("vault-totp-custom-%1.png").arg(theme))));
        QTest::keyClick(totpModal, Qt::Key_Escape);
        QTRY_VERIFY(!m_mainWindow->findChild<VaultModal*>("vaultTotpSetupModal"));
        m_mainWindow->findChild<QAction*>("actionAbout")->trigger();
        auto* aboutModal = m_mainWindow->findChild<VaultModal*>("vaultAboutModal");
        auto* aboutPivot = aboutModal->findChild<QTabBar*>("aboutPivot");
        for (int i = 0; i < aboutPivot->count(); ++i) {
            aboutPivot->setCurrentIndex(i);
            QApplication::processEvents();
            QTest::qWait(100);
            QVERIFY(m_mainWindow->grab().save(
                QDir(dir).absoluteFilePath(QString("vault-about-%1-%2.png").arg(i).arg(theme))));
        }
        aboutPivot->setCurrentIndex(0);
        auto* aboutScroll = aboutModal->findChild<QWidget*>("aboutTab")->findChild<QScrollArea*>();
        aboutScroll->verticalScrollBar()->setValue(aboutScroll->verticalScrollBar()->maximum());
        QApplication::processEvents();
        QVERIFY(m_mainWindow->grab().save(QDir(dir).absoluteFilePath(QString("vault-about-end-%1.png").arg(theme))));
        QTest::keyClick(aboutModal, Qt::Key_Escape);
        QTRY_VERIFY(!m_mainWindow->findChild<VaultModal*>("vaultAboutModal"));
        m_mainWindow->findChild<QAction*>("actionSettings")->trigger();
        QApplication::processEvents();
        QTest::qWait(100);
        QVERIFY(m_mainWindow->grab().save(QDir(dir).absoluteFilePath(QString("vault-settings-%1.png").arg(theme))));
        m_mainWindow->findChild<ApplicationSettingsWidget*>()
            ->findChild<QListWidget*>("categoryList")
            ->setCurrentRow(2);
        QApplication::processEvents();
        QVERIFY(m_mainWindow->grab().save(
            QDir(dir).absoluteFilePath(QString("vault-settings-autotype-%1.png").arg(theme))));
        auto* categories =
            m_mainWindow->findChild<ApplicationSettingsWidget*>()->findChild<QListWidget*>("categoryList");
        for (const auto& name : {QStringLiteral("Browser Integration"), QStringLiteral("SSH Agent")}) {
            const auto items = categories->findItems(name, Qt::MatchExactly);
            if (items.isEmpty()) {
                continue;
            }
            categories->setCurrentItem(items.first());
            QApplication::processEvents();
            const auto file = QString("vault-settings-%1-%2.png").arg(name.toLower().remove(' '), theme);
            QVERIFY(m_mainWindow->grab().save(QDir(dir).absoluteFilePath(file)));
        }
        m_mainWindow->findChild<ApplicationSettingsWidget*>()
            ->findChild<QListWidget*>("categoryList")
            ->setCurrentRow(0);
        m_mainWindow->findChild<QAction*>("actionSettings")->trigger();
        QApplication::processEvents();
        // Includes the native window controls; needs screen recording permission
        const auto frame = m_mainWindow->frameGeometry();
        m_mainWindow->screen()
            ->grabWindow(0, frame.x(), frame.y(), frame.width(), frame.height())
            .save(QDir(dir).absoluteFilePath(QString("vault-window-%1.png").arg(theme)));
    }
}

// Screenshots of the views around the main window: editors, generator, reports, unlock and welcome
void TestGuiVault::testViewScreenshots()
{
    const auto dir = qEnvironmentVariable("OPENVIREO_VAULT_SCREENSHOT_DIR");
    if (dir.isEmpty()) {
        QSKIP("Set OPENVIREO_VAULT_SCREENSHOT_DIR to save screenshots");
    }

    auto save = [this, dir](const QString& name, const QString& theme) {
        QApplication::processEvents();
        QTest::qWait(150);
        QVERIFY(m_mainWindow->grab().save(QDir(dir).absoluteFilePath(QString("view-%1-%2.png").arg(name, theme))));
    };
    auto* stack = m_mainWindow->findChild<QStackedWidget*>("stackedWidget");
    // Locking reloads the database from disk, so keep the example content there
    QString error;
    QVERIFY2(m_db->save(Database::Atomic, {}, &error), qPrintable(error));
    auto reload = [this] {
        m_db = m_dbWidget->database();
        m_workGroup = m_db->rootGroup()->findGroupByPath("/Work");
        QVERIFY(m_workGroup);
        m_github = m_db->rootGroup()->findEntryByPath("/Work/GitHub");
        QVERIFY(m_github);
    };

    for (const auto& theme : {QStringLiteral("light"), QStringLiteral("dark"), QStringLiteral("highcontrast")}) {
        applyScreenshotTheme(theme);
        selectGroup(m_workGroup);
        selectEntry(m_github);

        m_dbWidget->switchToEntryEdit();
        save("entry", theme);
        auto* entryPage = qobject_cast<QScrollArea*>(entryEditCard()->editor()->pageStack()->widget(0));
        entryPage->verticalScrollBar()->setValue(entryPage->verticalScrollBar()->maximum());
        save("entry-more", theme);
        entryPage->verticalScrollBar()->setValue(0);
        auto* entryCategories = entryEditCard()->editor()->findChild<QListWidget*>("categoryList");
        entryCategories->setCurrentRow(1);
        save("entry-advanced", theme);
        auto* advancedPage = qobject_cast<QScrollArea*>(entryEditCard()->editor()->pageStack()->widget(1));
        advancedPage->verticalScrollBar()->setValue(advancedPage->verticalScrollBar()->maximum());
        save("entry-advanced-more", theme);
        advancedPage->ensureWidgetVisible(advancedPage->findChild<QWidget*>("attachmentsWidget"));
        save("entry-advanced-attachments", theme);
        entryCategories->setCurrentRow(3);
        save("entry-autotype", theme);
        QTest::mouseClick(entryEditCard()->findChild<QAbstractButton*>("assocAddButton"), Qt::LeftButton);
        entryEditCard()->findChild<QComboBox*>("windowTitleCombo")->setEditText("*GitHub*");
        auto* autoTypePage = qobject_cast<QScrollArea*>(entryEditCard()->editor()->pageStack()->widget(3));
        // Let the page grow by the association's fields before scrolling to them
        QApplication::processEvents();
        autoTypePage->verticalScrollBar()->setValue(autoTypePage->verticalScrollBar()->maximum());
        save("entry-autotype-window", theme);
        // The remaining pages: Icon, Browser Integration, Properties, History, SSH Agent
        for (int row = 4; row < entryCategories->count(); ++row) {
            entryCategories->setCurrentRow(row);
            save(QString("entry-page-%1").arg(row), theme);
        }
        entryCategories->setCurrentRow(0);
        m_dbWidget->switchToMainView();

        m_dbWidget->createEntry();
        QTest::keyClicks(entryEditCard()->findChild<QLineEdit*>("urlEdit"), "https://www.example.org");
        save("entry-new", theme);
        // A new entry's lists are empty: attachments and attributes, window associations
        auto* newCategories = entryEditCard()->editor()->findChild<QListWidget*>("categoryList");
        newCategories->setCurrentRow(1);
        auto* newAdvanced = qobject_cast<QScrollArea*>(entryEditCard()->editor()->pageStack()->widget(1));
        newAdvanced->ensureWidgetVisible(newAdvanced->findChild<QWidget*>("attachmentsWidget"));
        save("entry-new-advanced", theme);
        newCategories->setCurrentRow(3);
        save("entry-new-autotype", theme);
        newCategories->setCurrentRow(0);
        m_dbWidget->switchToMainView();

        m_dbWidget->switchToGroupEdit();
        save("group", theme);
        m_dbWidget->switchToMainView();

        m_dbWidget->switchToDatabaseSettings();
        save("dbsettings", theme);
        auto* dbModal = m_mainWindow->findChild<VaultModal*>("vaultDatabaseSettingsModal");
        QVERIFY(dbModal);
        auto* dbCategories = dbModal->findChild<QListWidget*>("categoryList");
        QVERIFY(dbCategories);
        // Security, Remote Sync, Browser Integration and Maintenance
        for (int row = 1; row < dbCategories->count(); ++row) {
            dbCategories->setCurrentRow(row);
            save(QString("dbsettings-%1").arg(row), theme);
        }
        dbCategories->setCurrentRow(0);
        m_dbWidget->switchToMainView();

        m_dbWidget->switchToDatabaseReports();
        save("reports", theme);
        // Health Check, Passkeys, Browser Statistics and HIBP
        auto* reports = m_mainWindow->findChild<ReportsDialog*>("reportsDialog");
        QVERIFY(reports);
        auto* reportPages = reports->categoryList()->listWidget();
        for (int row = 1; row < reportPages->count(); ++row) {
            reportPages->setCurrentRow(row);
            QTest::qWait(300);
            // A selected row shows the table's selection state
            for (auto* table : reports->findChildren<QTableView*>()) {
                if (table->isVisible() && table->model() && table->model()->rowCount() > 1) {
                    table->selectRow(1);
                }
            }
            save(QString("reports-%1").arg(row), theme);
        }
        reportPages->setCurrentRow(0);
        m_dbWidget->switchToMainView();

        m_mainWindow->findChild<QAction*>("actionPasswordGenerator")->trigger();
        save("generator", theme);
        auto* generator = m_mainWindow->findChild<PasswordGeneratorWidget*>("passwordGeneratorWidget");
        auto* advancedToggle = generator->findChild<QAbstractButton*>("advancedModeToggle");
        advancedToggle->setChecked(true);
        save("generator-advanced", theme);
        advancedToggle->setChecked(false);
        generator->findChild<QTabWidget*>("tabWidget")->setCurrentIndex(PasswordGeneratorWidget::Diceware);
        save("generator-passphrase", theme);
        generator->findChild<QTabWidget*>("tabWidget")->setCurrentIndex(PasswordGeneratorWidget::Password);
        m_mainWindow->findChild<QAction*>("actionPasswordGenerator")->trigger();

        QVERIFY(m_dbWidget->lock());
        save("unlock", theme);
        auto* editPassword =
            m_dbWidget->findChild<PasswordWidget*>("editPassword")->findChild<QLineEdit*>("passwordEdit");
        editPassword->setFocus();
        QTest::keyClicks(editPassword, "a");
        QTest::keyClick(editPassword, Qt::Key_Enter);
        QTRY_VERIFY(!m_dbWidget->isLocked());
        reload();

        const auto index = stack->currentIndex();
        stack->setCurrentIndex(MainWindow::WelcomeScreen);
        save("welcome", theme);
        stack->setCurrentIndex(index);
    }
}
