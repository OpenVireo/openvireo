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

#include "TestGuiAccounts.h"

#include "../util/FakeAccountServer.h"
#include "../util/TemporaryFile.h"

#include "account/AccountManager.h"
#include "account/AccountOfflineCache.h"
#include "account/ServiceAccountAdmin.h"
#include "account/VaultKeyring.h"
#include "account/VaultSharing.h"
#include "core/Config.h"
#include "core/Database.h"
#include "core/Entry.h"
#include "core/Group.h"
#include "crypto/Crypto.h"
#include "crypto/kdf/AesKdf.h"
#include "gui/Application.h"
#include "gui/DatabaseTabWidget.h"
#include "gui/DatabaseWidget.h"
#include "gui/FileDialog.h"
#include "gui/MainWindow.h"
#include "gui/MessageBox.h"
#include "gui/account/AccountController.h"
#include "gui/account/AccountLockWidget.h"
#include "gui/account/AccountStartWidget.h"
#include "gui/account/EmergencyKit.h"
#include "gui/account/DeleteAccountDialog.h"
#include "gui/account/EmergencyKitDialog.h"
#include "gui/account/NewVaultDialog.h"
#include "gui/account/OrgAdminWidgets.h"
#include "gui/account/ServiceAccountsDialog.h"
#include "gui/account/ShareLinkDialog.h"
#include "gui/account/ShareVaultDialog.h"
#include "gui/account/SharedLinksDialog.h"
#include "gui/account/SignUpWizard.h"
#include "gui/notifications/NotificationCenter.h"
#include "gui/remote/DatabaseSettingsWidgetRemote.h"
#include "gui/remote/RemoteSettings.h"
#include "gui/remote/SyncServerClient.h"
#include "gui/remote/SyncTokenStore.h"
#include "gui/vault/AccountVaults.h"
#include "gui/vault/VaultControls.h"
#include "gui/vault/VaultDialog.h"
#include "gui/vault/VaultImportModal.h"
#include "gui/vault/VaultModal.h"
#include "gui/vault/VaultPanes.h"
#include "gui/wizard/ImportWizard.h"
#include "gui/vault/VaultResponsive.h"
#include "keys/PasswordKey.h"

#include "quickunlock/QuickUnlockInterface.h"
#include <components/dialogs_flyouts/ContentDialog.h>
#include <components/navigation/SelectorBar.h>

#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFile>
#include <QLabel>
#include <QDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>

using namespace FakeAccount;

int main(int argc, char* argv[])
{
    QStandardPaths::setTestModeEnabled(true);
    Application app(argc, argv);
    app.setApplicationName("OpenVireo");
    app.setQuitOnLastWindowClosed(false);
    app.applyTheme();
    // The window can be narrower than the wide layout on CI screens; TestGuiVault covers the others
    Vault::setLayoutForTests(Vault::Layout::Wide);
    TestGuiAccounts tc;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tc, argc, argv);
}

namespace
{
    const QString Email = QStringLiteral("alice@example.com");
    const QString Password = QStringLiteral("correct horse battery staple");

    template <typename T> T* child(QObject* parent, const QString& name)
    {
        auto* widget = parent ? parent->findChild<T*>(name) : nullptr;
        if (!widget) {
            qWarning("No %s", qPrintable(name));
        }
        return widget;
    }

    QStringList titles(Database* db)
    {
        QStringList result;
        for (const auto* entry : db->rootGroup()->entriesRecursive()) {
            result << entry->title();
        }
        result.sort();
        return result;
    }

    void addEntry(Database* db, const QString& title)
    {
        auto* entry = new Entry();
        entry->setUuid(QUuid::createUuid());
        entry->setTitle(title);
        entry->setGroup(db->rootGroup());
    }

    QLineEdit* lockPassword(MainWindow* window)
    {
        return child<QLineEdit>(window->accountLockScreen(), "accountLockPassword");
    }

    void clickUnlock(MainWindow* window)
    {
        QTest::mouseClick(child<QPushButton>(window->accountLockScreen(), "accountLockUnlock"), Qt::LeftButton);
    }

    bool hasNotification(MainWindow* window, const QString& text)
    {
        for (const auto& notification : window->notificationCenter()->notifications()) {
            if (notification.text.contains(text) || notification.title.contains(text)) {
                return true;
            }
        }
        return false;
    }

    QAction* accountAction(MainWindow* window, const QString& text)
    {
        auto* menu = window->findChild<QMenu*>("menuAccount");
        for (auto* action : menu ? menu->actions() : QList<QAction*>()) {
            if (action->text() == text) {
                return action;
            }
        }
        qWarning("No account action %s", qPrintable(text));
        return nullptr;
    }

    // The one-time token shows in a Fluent content dialog, which closes only once it has finished opening
    // The open text prompt: a content dialog over the main window, or a window of its own where those aren't shown
    QDialog* inputPrompt(MainWindow* window)
    {
        if (auto* dialog = window->findChild<fluent::dialogs_flyouts::ContentDialog*>("vaultInputDialog")) {
            return dialog;
        }
        for (auto* widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() == QStringLiteral("vaultInputDialog") && widget->isVisible()) {
                return qobject_cast<QDialog*>(widget);
            }
        }
        return nullptr;
    }

    void closeTokenDialog(ServiceAccountsDialog* dialog)
    {
        QTest::qWait(500);
        if (dialog->tokenDialog()) {
            dialog->tokenDialog()->reject();
        }
        QTRY_VERIFY(!dialog->tokenDialog());
    }

    VaultHeaderBar* header(MainWindow* window)
    {
        return window->findChild<VaultHeaderBar*>();
    }

    // The account button at the end of the header: shown while signed in to an account
    VaultAccountButton* accountButton(MainWindow* window)
    {
        return header(window)->accountButton();
    }

    struct MenuRow
    {
        QString text;
        bool enabled;
        bool checkable;
        bool heading;
    };

    // Clicks a header button, reads the menu it opens and closes it, triggering the row with `choose` if given
    QList<MenuRow> headerMenu(QAbstractButton* button, const QString& choose = {})
    {
        QList<MenuRow> rows;
        bool opened = false;
        QTimer::singleShot(0, button, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) {
                return;
            }
            opened = true;
            QPointer<QAction> chosen;
            for (auto* action : menu->actions()) {
                if (action->isSeparator()) {
                    continue;
                }
                rows << MenuRow{action->text(),
                                action->isEnabled(),
                                action->isCheckable(),
                                !action->isEnabled() && action->font().bold()};
                if (!choose.isEmpty() && action->text() == choose) {
                    chosen = action;
                }
            }
            menu->close();
            if (chosen) {
                chosen->trigger();
            } else if (!choose.isEmpty()) {
                qWarning("No menu row %s", qPrintable(choose));
            }
        });
        QTest::mouseClick(button, Qt::LeftButton);
        if (!opened) {
            qWarning("No menu opened");
        }
        return rows;
    }

    // The account's vaults as the header's database picker lists them: each section's heading, then its vaults
    QStringList pickerVaultRows(MainWindow* window, QStringList* headings = nullptr)
    {
        QStringList rows;
        bool inVaults = false;
        for (const auto& row : headerMenu(header(window)->databasePicker())) {
            if (row.heading) {
                inVaults = true;
                if (headings) {
                    *headings << row.text;
                }
            } else if (!inVaults) {
                continue;
            } else if (!row.checkable) {
                // The vault commands that follow the vaults
                break;
            }
            rows << row.text;
        }
        return rows;
    }
} // namespace

void TestGuiAccounts::initTestCase()
{
    QVERIFY(Crypto::init());
    Config::createConfigFromFile(TemporaryFile::createTempConfigFile(), TemporaryFile::createTempConfigFile());
    Application::bootstrap();
}

void TestGuiAccounts::init()
{
    config()->resetToDefaults();
    config()->set(Config::AutoSaveAfterEveryChange, false);
    config()->set(Config::AutoSaveOnExit, false);
    config()->set(Config::OpenPreviousDatabasesOnStartup, false);
    config()->set(Config::Account_ServerUrl, Issuer);
    // A fresh device and a fresh server for every test
    SyncTokenStore::setBackend(SyncTokenStore::createMemoryBackend());
    // The window lives as long as the test case (KeePassXC doesn't support a second main window), so the
    // server it talks to is emptied instead of replaced
    if (!m_server) {
        m_server = QSharedPointer<Server>::create();
    } else {
        *m_server = Server();
    }
    installSyncFactory(m_server);
    const auto server = m_server;
    AccountController::setAccountManagerFactory([server] { return createManager(server); });
    QDir(AccountController::vaultDirectory({}).section('/', 0, -2)).removeRecursively();
}

void TestGuiAccounts::cleanup()
{
    if (m_mainWindow) {
        // Nothing is saved, so locking and closing don't stop to ask (in the vault layout a Fluent content
        // dialog would wait for an answer)
        auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
        for (int i = 0; i < tabs->count(); ++i) {
            tabs->databaseWidgetFromIndex(i)->database()->markAsClean();
        }
        auto* controller = m_mainWindow->accountController();
        controller->lockAccount();
        controller->account()->signOut();
        for (auto* dialog : m_mainWindow->findChildren<QDialog*>()) {
            dialog->close();
        }
        for (int i = 0; i < tabs->count(); ++i) {
            tabs->databaseWidgetFromIndex(i)->database()->markAsClean();
        }
        tabs->closeAllDatabaseTabs();
    }
    restoreSyncFactory();
}

void TestGuiAccounts::cleanupTestCase()
{
    AccountController::setAccountManagerFactory(nullptr);
}

void TestGuiAccounts::createWindow(const QString& mode)
{
    if (mode.isEmpty()) {
        config()->remove(Config::Account_StartMode);
    } else {
        config()->set(Config::Account_StartMode, mode);
    }
    if (!m_mainWindow) {
        m_mainWindow.reset(new MainWindow());
        m_mainWindow->resize(1024, 768);
        m_mainWindow->show();
    } else {
        // What a launch with this mode does
        auto* controller = m_mainWindow->accountController();
        controller->setMode(AccountController::savedMode());
        controller->restore();
        if (controller->needsStartScreen()) {
            m_mainWindow->showStartScreen();
        } else {
            QMetaObject::invokeMethod(m_mainWindow.data(), "finishStartScreen");
        }
    }
    QApplication::processEvents();
}

QString TestGuiAccounts::registerElsewhere(const QString& email, bool mfa)
{
    QScopedPointer<AccountManager> other(createManager(m_server));
    other->setServer(serverConfig());
    QString secretKey;
    connect(other.data(), &AccountManager::registered, this, [&](const QString& key) { secretKey = key; });
    other->registerAccount(email, Password);
    if (!QTest::qWaitFor([&] { return other->state() == AccountManager::State::Unlocked; }, 10000)) {
        return {};
    }
    m_server->users[email.toLower()].mfa = mfa;
    other->signOut();
    // This device never saw the account
    SyncTokenStore::setBackend(SyncTokenStore::createMemoryBackend());
    return secretKey;
}

void TestGuiAccounts::signIn(const QString& email, const QString& secretKey)
{
    auto* start = m_mainWindow->startScreen();
    child<QLineEdit>(start, "emailEdit")->setText(email);
    child<QLineEdit>(start, "passwordEdit")->setText(Password);
    child<QLineEdit>(start, "secretKeyEdit")->setText(secretKey);
    QTest::mouseClick(child<QPushButton>(start, "signInButton"), Qt::LeftButton);
}

void TestGuiAccounts::testStartScreenShowsUntilAModeIsChosen()
{
    createWindow({});
    QVERIFY(m_mainWindow->isStartScreenShown());
    auto* welcome = m_mainWindow->findChild<QWidget*>("welcomeWidget");
    QVERIFY(welcome->isHidden());
    QCOMPARE(m_mainWindow->startScreen()->currentPage(), AccountStartWidget::Page::SignIn);
    QVERIFY(accountButton(m_mainWindow.data())->isHidden());
    // The hosted server comes from the build (KPXC_DEFAULT_ACCOUNT_SERVER) unless changed
    QCOMPARE(child<QLineEdit>(m_mainWindow->startScreen(), "serverEdit")->text(), Issuer);

    QTest::mouseClick(child<QPushButton>(m_mainWindow->startScreen(), "localButton"), Qt::LeftButton);
    QVERIFY(!m_mainWindow->isStartScreenShown());
    QVERIFY(!welcome->isHidden());
    QCOMPARE(config()->get(Config::Account_StartMode).toString(), QString("local"));

    // The welcome screen links back to signing in
    auto* signInLink = child<QLabel>(welcome, "signInLink");
    QVERIFY(signInLink->isVisible());
    emit signInLink->linkActivated("#");
    QVERIFY(m_mainWindow->isStartScreenShown());
    QCOMPARE(m_mainWindow->startScreen()->currentPage(), AccountStartWidget::Page::SignIn);
    QTest::mouseClick(child<QPushButton>(m_mainWindow->startScreen(), "localButton"), Qt::LeftButton);
    QVERIFY(!m_mainWindow->isStartScreenShown());

    // The choice is remembered: the next launch goes straight to the welcome screen
    DatabaseTabWidget tabs;
    AccountController nextLaunch(&tabs);
    QCOMPARE(nextLaunch.mode(), AccountController::Mode::Local);
    QVERIFY(!nextLaunch.needsStartScreen());
    createWindow("local");
    QVERIFY(!m_mainWindow->isStartScreenShown());

    // In account mode without a session the start screen comes back
    createWindow("account");
    QVERIFY(m_mainWindow->isStartScreenShown());
    createWindow("selfhosted");
    QVERIFY(!m_mainWindow->isStartScreenShown());
}

void TestGuiAccounts::testUseWithoutAnAccountMakesNoRequests()
{
    createWindow({});
    QTest::mouseClick(child<QPushButton>(m_mainWindow->startScreen(), "localButton"), Qt::LeftButton);

    // Today's local experience: create, save and reopen a database with a master password
    QTemporaryDir dir;
    auto db = QSharedPointer<Database>::create();
    auto kdf = QSharedPointer<AesKdf>::create();
    kdf->setRounds(1);
    db->setKdf(kdf);
    auto key = QSharedPointer<CompositeKey>::create();
    key->addKey(QSharedPointer<PasswordKey>::create("a"));
    db->setKey(key);
    addEntry(db.data(), "Local");
    QVERIFY(db->saveAs(dir.filePath("local.kdbx")));
    m_mainWindow->openDatabase(dir.filePath("local.kdbx"), "a");
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    QTRY_COMPARE(tabs->count(), 1);
    QTRY_VERIFY(!tabs->currentDatabaseWidget()->isLocked());
    QCOMPARE(titles(tabs->currentDatabaseWidget()->database().data()), QStringList{"Local"});
    QVERIFY(!m_mainWindow->accountController()->isAccountVault(tabs->currentDatabaseWidget()));

    // Nothing went to an account server or a sync server
    QVERIFY2(m_server->requests.isEmpty(), qPrintable(m_server->requests.join(", ")));
}

void TestGuiAccounts::testSignsInOnANewDeviceWithMfa()
{
    const auto secretKey = registerElsewhere(Email, true);
    QVERIFY(!secretKey.isEmpty());
    createWindow({});
    auto* start = m_mainWindow->startScreen();

    // A device that hasn't signed in before asks for the Secret Key
    child<QLineEdit>(start, "emailEdit")->setText(Email);
    QVERIFY(!child<QLineEdit>(start, "secretKeyEdit")->isHidden());
    signIn(Email, secretKey);
    QTRY_COMPARE_WITH_TIMEOUT(start->currentPage(), AccountStartWidget::Page::Mfa, 10000);
    // The sync server came from the account server's discovery document
    QVERIFY(m_server->requests.contains("GET .well-known/openvireo-configuration"));
    QCOMPARE(m_mainWindow->accountController()->account()->server().sync, SyncUrl);

    // A wrong code keeps the prompt
    child<QLineEdit>(start, "mfaCodeEdit")->setText("000000");
    QTest::mouseClick(child<QPushButton>(start, "mfaVerifyButton"), Qt::LeftButton);
    QTRY_VERIFY(m_server->requests.filter("auth/login/mfa").size() == 1);
    QTRY_COMPARE(m_mainWindow->accountController()->account()->state(), AccountManager::State::NeedsMfa);
    QCOMPARE(start->currentPage(), AccountStartWidget::Page::Mfa);
    QVERIFY(child<VaultInfoBar>(start, "messageWidget")->text().contains("wrong"));

    child<QLineEdit>(start, "mfaCodeEdit")->setText(FakeAccount::Totp);
    QTest::mouseClick(child<QPushButton>(start, "mfaVerifyButton"), Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    QCOMPARE(controller->account()->state(), AccountManager::State::Unlocked);
    QCOMPARE(controller->mode(), AccountController::Mode::Account);
    QCOMPARE(config()->get(Config::Account_StartMode).toString(), QString("account"));
    QVERIFY(!accountButton(m_mainWindow.data())->isHidden());
    // The device is trusted now: the next sign-in doesn't ask for the Secret Key
    QVERIFY(!AccountManager::storedSecretKey(serverConfig().serverId(), Email).isEmpty());
    m_mainWindow->showStartScreen();
    child<QLineEdit>(start, "emailEdit")->setText(Email);
    QVERIFY(child<QLineEdit>(start, "secretKeyEdit")->isHidden());
}

void TestGuiAccounts::testOtherMfaErrorsReturnToSignIn()
{
    const auto secretKey = registerElsewhere(Email, true);
    createWindow({});
    auto* start = m_mainWindow->startScreen();
    signIn(Email, secretKey);
    QTRY_COMPARE_WITH_TIMEOUT(start->currentPage(), AccountStartWidget::Page::Mfa, 10000);

    // The server dropped the MFA token (expired, or five wrong codes): that's a plain 401
    m_server->mfaTokens.clear();
    child<QLineEdit>(start, "mfaCodeEdit")->setText(FakeAccount::Totp);
    QTest::mouseClick(child<QPushButton>(start, "mfaVerifyButton"), Qt::LeftButton);
    QTRY_COMPARE(start->currentPage(), AccountStartWidget::Page::SignIn);
    QCOMPARE(m_mainWindow->accountController()->account()->state(), AccountManager::State::SignedOut);
    QVERIFY(m_mainWindow->isStartScreenShown());
    QVERIFY(child<QLineEdit>(start, "passwordEdit")->text().isEmpty());

    // A wrong password stays on the sign-in page too
    child<QLineEdit>(start, "passwordEdit")->setText("wrong");
    child<QLineEdit>(start, "secretKeyEdit")->setText(secretKey);
    QTest::mouseClick(child<QPushButton>(start, "signInButton"), Qt::LeftButton);
    QTRY_VERIFY(child<VaultInfoBar>(start, "messageWidget")->text().contains("wrong"));
    QCOMPARE(start->currentPage(), AccountStartWidget::Page::SignIn);
}

void TestGuiAccounts::testPairsWithASelfHostedServer()
{
    createWindow({});
    auto* start = m_mainWindow->startScreen();
    QTest::mouseClick(child<QPushButton>(start, "selfHostedButton"), Qt::LeftButton);
    QCOMPARE(start->currentPage(), AccountStartWidget::Page::SelfHosted);

    // A wrong code is refused and nothing is remembered
    child<QLineEdit>(start, "selfHostedUrlEdit")->setText(SelfHostedUrl);
    child<QLineEdit>(start, "pairingCodeEdit")->setText("NOPE1234");
    QTest::mouseClick(child<QPushButton>(start, "pairButton"), Qt::LeftButton);
    QTRY_VERIFY(child<VaultInfoBar>(start, "messageWidget")->text().contains("pair"));
    QVERIFY(m_mainWindow->isStartScreenShown());
    QCOMPARE(m_mainWindow->accountController()->mode(), AccountController::Mode::Unset);

    // Plain http works too, e.g. on a home network
    const QString httpUrl = "http://sync.home.example:8787";
    const auto code = m_server->addPairingCode();
    const auto token = m_server->pairingCodes.value(code);
    child<QLineEdit>(start, "selfHostedUrlEdit")->setText(httpUrl);
    child<QLineEdit>(start, "pairingCodeEdit")->setText(code);
    QTest::mouseClick(child<QPushButton>(start, "pairButton"), Qt::LeftButton);
    QTRY_VERIFY(!m_mainWindow->isStartScreenShown());
    QCOMPARE(m_mainWindow->accountController()->mode(), AccountController::Mode::SelfHosted);
    QVERIFY(m_server->requests.contains("sync GET health"));
    QVERIFY(m_server->requests.contains("sync POST devices/pairing/claim"));
    // A self-hosted server has no account, so no account button
    QVERIFY(accountButton(m_mainWindow.data())->isHidden());
    QString url, deviceToken;
    QVERIFY(AccountController::selfHostedServer(&url, &deviceToken));
    QCOMPARE(url, httpUrl);
    QCOMPARE(deviceToken, token);

    // New Remote Sync settings start with this server and this device's token
    auto db = QSharedPointer<Database>::create();
    DatabaseSettingsWidgetRemote remote;
    remote.loadSettings(db);
    child<QComboBox>(&remote, "typeComboBox")->setCurrentIndex(1);
    QCOMPARE(child<QLineEdit>(&remote, "serverUrlEdit")->text(), httpUrl);
    QCOMPARE(child<QLineEdit>(&remote, "serverTokenEdit")->text(), token);
    QCOMPARE(child<QLineEdit>(&remote, "serverDatabaseIdEdit")->text(),
             db->rootGroup()->uuid().toString(QUuid::WithoutBraces));
}

void TestGuiAccounts::testSignUpShowsTheSecretKeyOnce()
{
    createWindow({});
    QTest::mouseClick(child<QPushButton>(m_mainWindow->startScreen(), "createAccountButton"), Qt::LeftButton);
    SignUpWizard* wizard = nullptr;
    QTRY_VERIFY(wizard = m_mainWindow->findChild<SignUpWizard*>());
    child<QLineEdit>(wizard, "emailEdit")->setText(Email);
    child<QLineEdit>(wizard, "passwordEdit")->setText(Password);
    child<QLineEdit>(wizard, "confirmEdit")->setText("something else");
    auto* next = child<QPushButton>(wizard, "signUpNext");
    QTest::mouseClick(next, Qt::LeftButton);
    QVERIFY(child<VaultInfoBar>(wizard, "messageWidget")->text().contains("match"));
    QVERIFY(m_server->users.isEmpty());

    child<QLineEdit>(wizard, "confirmEdit")->setText(Password);
    QTest::mouseClick(next, Qt::LeftButton);
    auto* pages = child<QStackedWidget>(wizard, "pages");
    QTRY_COMPARE_WITH_TIMEOUT(pages->currentIndex(), 1, 10000);
    const auto secretKey = wizard->secretKey();
    QVERIFY(secretKey.startsWith("K1-"));
    QCOMPARE(child<QLabel>(wizard, "secretKeyLabel")->text(), secretKey);
    QVERIFY(m_server->users.contains(Email));
    // Finishing waits for the kit
    QVERIFY(!next->isEnabled());

    // Copy, as on the web app and iOS
    QTest::mouseClick(child<QPushButton>(wizard, "copyKeyButton"), Qt::LeftButton);
    QCOMPARE(QApplication::clipboard()->text(), secretKey);
    QVERIFY(!next->isEnabled());

    QTemporaryDir dir;
    const auto kitPath = dir.filePath("kit.pdf");
    fileDialog()->setNextFileName(kitPath);
    QTest::mouseClick(child<QPushButton>(wizard, "saveKitButton"), Qt::LeftButton);
    QFile kit(kitPath);
    QVERIFY(kit.open(QIODevice::ReadOnly));
    QVERIFY(kit.read(5) == "%PDF-");
    QVERIFY(EmergencyKit(Email, Issuer, secretKey).html().contains(secretKey));
    QVERIFY(child<QCheckBox>(wizard, "savedCheckBox")->isChecked());
    QVERIFY(next->isEnabled());

    QPointer<SignUpWizard> guard(wizard);
    QTest::mouseClick(next, Qt::LeftButton);
    QTRY_VERIFY(!guard || guard->isHidden());
    // Shown once: gone from the wizard, kept only in this device's keychain
    if (guard) {
        QVERIFY(guard->secretKey().isEmpty());
        QVERIFY(child<QLabel>(guard, "secretKeyLabel")->text().isEmpty());
    }
    QCOMPARE(AccountManager::storedSecretKey(serverConfig().serverId(), Email), secretKey);
    QVERIFY(!m_mainWindow->isStartScreenShown());
    QCOMPARE(m_mainWindow->accountController()->mode(), AccountController::Mode::Account);
    QCOMPARE(m_mainWindow->accountController()->account()->state(), AccountManager::State::Unlocked);
}

void TestGuiAccounts::testEmergencyKitShowsTheStoredSecretKey()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* action = m_mainWindow->findChild<QAction*>("actionAccountEmergencyKit");
    QVERIFY(action);
    QTRY_VERIFY(action->isEnabled());

    action->trigger();
    EmergencyKitDialog* dialog = nullptr;
    QTRY_VERIFY(dialog = m_mainWindow->findChild<EmergencyKitDialog*>());
    // A card over the main window, its buttons in the card's footer
    QVERIFY(m_mainWindow->findChild<VaultModal*>("vaultEmergencyKitModal"));
    // Masked until Show, but for the version prefix
    auto* keyLabel = child<QLabel>(dialog, "secretKeyLabel");
    QVERIFY(keyLabel->text() != secretKey);
    QVERIFY(keyLabel->text().startsWith(secretKey.section('-', 0, 0) + "-"));
    QCOMPARE(keyLabel->text().size(), secretKey.size());
    QTest::mouseClick(child<QPushButton>(dialog, "revealKeyButton"), Qt::LeftButton);
    QCOMPARE(keyLabel->text(), secretKey);

    QTest::mouseClick(child<QPushButton>(m_mainWindow.data(), "copyKeyButton"), Qt::LeftButton);
    QCOMPARE(QApplication::clipboard()->text(), secretKey);

    QTemporaryDir dir;
    const auto kitPath = dir.filePath("kit.pdf");
    fileDialog()->setNextFileName(kitPath);
    QTest::mouseClick(child<QPushButton>(m_mainWindow.data(), "saveKitButton"), Qt::LeftButton);
    QFile kit(kitPath);
    QVERIFY(kit.open(QIODevice::ReadOnly));
    QVERIFY(kit.read(5) == "%PDF-");
    QVERIFY(child<VaultInfoBar>(dialog, "messageWidget")->text().contains("saved"));
    dialog->close();

    // Never while locked
    m_mainWindow->accountController()->lockAccount();
    QTRY_VERIFY(!action->isEnabled());
}

void TestGuiAccounts::testUnlockOpensEveryVaultAndLockClearsKeys()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    auto* account = controller->account();
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");

    for (const auto& name : {QString("Personal"), QString("Work")}) {
        const auto before = tabs->count();
        controller->createVault(name);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), before + 1, 10000);
    }
    QTRY_COMPARE(account->keyring().vaults().size(), 2);
    // The header's database picker lists the account's vaults
    QTRY_COMPARE(pickerVaultRows(m_mainWindow.data()), QStringList({"Account vaults", "Personal", "Work"}));
    // Vault copies are kept out of the recent databases
    QVERIFY(config()->get(Config::LastDatabases).toStringList().isEmpty());

    // Locking from the account button closes the vaults and wipes the keys
    headerMenu(accountButton(m_mainWindow.data()), QStringLiteral("&Lock Account"));
    QTRY_COMPARE(account->state(), AccountManager::State::Locked);
    QTRY_COMPARE(tabs->count(), 0);
    QVERIFY(account->keyring().isEmpty());
    QVERIFY(account->keyset().isNull());
    QCOMPARE(pickerVaultRows(m_mainWindow.data()), QStringList({"Account vaults", "Unlock your account…"}));
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());
    QVERIFY(lockPassword(m_mainWindow.data())->isVisible());

    // One password unlocks the account and opens every vault, with no per-vault password
    const auto vaultRequests = m_server->requests.filter("sync GET vaults/").size();
    lockPassword(m_mainWindow.data())->setText(Password);
    clickUnlock(m_mainWindow.data());
    QTRY_COMPARE_WITH_TIMEOUT(account->state(), AccountManager::State::Unlocked, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 10000);
    for (int i = 0; i < tabs->count(); ++i) {
        auto* widget = tabs->databaseWidgetFromIndex(i);
        QVERIFY(!widget->isLocked());
        QVERIFY(controller->isAccountVault(widget));
    }
    // Both opened from their local copies
    QCOMPARE(m_server->requests.filter("sync GET vaults/").size(), vaultRequests);

    // Locking one vault (e.g. the inactivity timer) locks the account
    tabs->databaseWidgetFromIndex(0)->lock();
    QTRY_COMPARE(account->state(), AccountManager::State::Locked);
    QTRY_COMPARE(tabs->count(), 0);

    // A vault this device hasn't seen yet is downloaded once
    for (const auto& vault : m_server->vaults) {
        QFile::remove(AccountController::vaultDirectory(account->accountId()) + "/" + vault.id + ".kdbx");
    }
    controller->unlockAccount(Password);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 10000);
    QCOMPARE(m_server->requests.filter("sync GET vaults/").size(), vaultRequests + 2);
}

void TestGuiAccounts::testShareDialogRevokeRotatesTheKey()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    controller->createVault("Family");
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 10000);
    QTRY_COMPARE(controller->account()->keyring().vaults().size(), 1);
    const auto vaultId = controller->account()->keyring().vaults().first().id;
    QString bob;
    const auto bobKeys = m_server->addUser("bob@example.com", &bob);

    m_mainWindow->showShareVaultDialog(vaultId);
    ShareVaultDialog* dialog = nullptr;
    QTRY_VERIFY(dialog = m_mainWindow->findChild<ShareVaultDialog*>());
    auto* members = child<QTreeWidget>(dialog, "membersTree");
    QTRY_COMPARE(members->topLevelItemCount(), 1);
    QVERIFY(members->topLevelItem(0)->text(0).contains("(you)"));
    QCOMPARE(members->topLevelItem(0)->text(2), AccountCrypto::fingerprint(controller->account()->keyset().publicKeys));

    // Look the recipient up, compare fingerprints, share
    child<QLineEdit>(dialog, "emailEdit")->setText("bob@example.com");
    auto* share = child<QPushButton>(dialog, "shareButton");
    QVERIFY(!share->isEnabled());
    QTest::mouseClick(child<QPushButton>(dialog, "lookupButton"), Qt::LeftButton);
    QTRY_VERIFY(share->isEnabled());
    QVERIFY(child<QLabel>(dialog, "recipientLabel")->text().contains(AccountCrypto::fingerprint(bobKeys.publicKeys)));
    child<QComboBox>(dialog, "addRoleCombo")->setCurrentIndex(1);
    QTest::mouseClick(share, Qt::LeftButton);
    QTRY_COMPARE(members->topLevelItemCount(), 2);
    QCOMPARE(m_server->roleOf(vaultId, bob), QString("write"));
    QCOMPARE(members->topLevelItem(1)->text(2), AccountCrypto::fingerprint(bobKeys.publicKeys));

    // Removing Bob rotates the key in the same step
    members->topLevelItem(1)->setSelected(true);
    MessageBox::setNextAnswer(MessageBox::Remove);
    QTest::mouseClick(child<QPushButton>(dialog, "removeButton"), Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(!dialog->isBusy() && members->topLevelItemCount() == 1, 10000);
    QVERIFY(m_server->roleOf(vaultId, bob).isEmpty());
    QCOMPARE(m_server->vaults.value(vaultId).current, 2);
    const auto newKey = controller->account()->keyring().vaultKey(vaultId);
    QVERIFY(newKey != m_server->vaultKeyFor(vaultId, bob, bobKeys.encSk, 1));
    QVERIFY(VaultKeyring::readVault(m_server->blobs.value(vaultId).data, VaultKeyring::compositeKeyFor(newKey)));

    // The open vault follows the new key and keeps syncing
    auto* widget = controller->vaultWidget(vaultId);
    QVERIFY(widget);
    QTRY_VERIFY(widget->database()->key()->rawKey() == VaultKeyring::compositeKeyFor(newKey)->rawKey());
    addEntry(widget->database().data(), "After rotation");
    QVERIFY(widget->save());
    QTRY_VERIFY_WITH_TIMEOUT(
        [&] {
            auto db =
                VaultKeyring::readVault(m_server->blobs.value(vaultId).data, VaultKeyring::compositeKeyFor(newKey));
            return db && titles(db.data()).contains("After rotation");
        }(),
        10000);
    dialog->close();
}

void TestGuiAccounts::testMovesADatabaseToTheAccount()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");

    QTemporaryDir dir;
    const auto path = dir.filePath("local.kdbx");
    {
        auto db = QSharedPointer<Database>::create();
        auto kdf = QSharedPointer<AesKdf>::create();
        kdf->setRounds(1);
        db->setKdf(kdf);
        auto key = QSharedPointer<CompositeKey>::create();
        key->addKey(QSharedPointer<PasswordKey>::create("a"));
        db->setKey(key);
        addEntry(db.data(), "Bank");
        QVERIFY(db->saveAs(path));
    }
    QFile original(path);
    QVERIFY(original.open(QIODevice::ReadOnly));
    const auto originalBytes = original.readAll();
    original.close();
    m_mainWindow->openDatabase(path, "a");
    QTRY_COMPARE(tabs->count(), 1);
    QTRY_VERIFY(!tabs->currentDatabaseWidget()->isLocked());

    // Closing the database's tab asks about unsaved changes the way it always does; keep the file as it was
    MessageBox::setNextAnswer(MessageBox::Discard);
    QSignalSpy moved(controller, &AccountController::moveFinished);
    controller->moveToAccount(tabs->currentDatabaseWidget(), "Banking");
    QVERIFY(moved.wait(10000));
    QVERIFY2(moved.first().at(0).toBool(), qPrintable(moved.first().at(1).toString()));

    // The vault replaced the database's tab
    QTRY_COMPARE(tabs->count(), 1);
    auto* vaultWidget = tabs->currentDatabaseWidget();
    QVERIFY(controller->isAccountVault(vaultWidget));
    QCOMPARE(titles(vaultWidget->database().data()), QStringList{"Bank"});
    const auto vaultId = controller->vaultIdOf(vaultWidget);
    QCOMPARE(m_server->vaults.value(vaultId).current, 1);
    QCOMPARE(m_server->vaults.value(vaultId).access.first().principal, controller->account()->principal());
    QVERIFY(VaultKeyring::readVault(m_server->blobs.value(vaultId).data,
                                    controller->account()->keyring().compositeKey(vaultId)));
    // The original file is unchanged
    QVERIFY(original.open(QIODevice::ReadOnly));
    QCOMPARE(original.readAll(), originalBytes);
}

void TestGuiAccounts::testServiceAccountsDialog()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    controller->createVault("Deploy keys");
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 10000);
    QTRY_COMPARE(controller->account()->keyring().vaults().size(), 1);
    const auto vaultId = controller->account()->keyring().vaults().first().id;
    const auto orgId = m_server->addOrg("Acme", Email);

    m_mainWindow->showServiceAccounts();
    ServiceAccountsDialog* dialog = nullptr;
    QTRY_VERIFY(dialog = m_mainWindow->findChild<ServiceAccountsDialog*>());
    QTRY_COMPARE(dialog->currentOrg(), orgId);

    dialog->createServiceAccount("CI deploy");
    QTRY_VERIFY(dialog->tokenDialog());
    auto* tokenField = child<QLineEdit>(dialog->tokenDialog(), "serviceAccountToken");
    const auto token = tokenField->text();
    QVERIFY(token.startsWith("ov_sa_"));
    QTRY_COMPARE(dialog->currentServiceAccount().isEmpty(), false);
    const auto saId = dialog->currentServiceAccount();
    // Shown once, in a Fluent content dialog (a window of its own on Windows): closing it forgets it
    QCOMPARE(qobject_cast<fluent::dialogs_flyouts::ContentDialog*>(dialog->tokenDialog()) != nullptr,
             VaultDialog::canShowContentDialogOver(dialog));
    closeTokenDialog(dialog);

    // Grant the vault read-only, once the card has loaded what the new service account can open (the vault list
    // fills in after the dialog stops being busy: granting before that finds no vault to grant)
    QTRY_VERIFY(!dialog->isBusy());
    QTRY_COMPARE(child<QComboBox>(dialog, "vaultCombo")->count(), 1);
    child<QComboBox>(dialog, "vaultCombo")->setCurrentIndex(0);
    child<QComboBox>(dialog, "vaultRoleCombo")->setCurrentIndex(0);
    dialog->grantSelectedVault();
    QTRY_COMPARE(m_server->roleOf(vaultId, "sa:" + saId), QString("read"));
    // The card lists what it can open, and the vault isn't offered again
    QTRY_COMPARE(dialog->vaultAccess().value(vaultId), QString("read"));
    QCOMPARE(child<QTreeWidget>(dialog, "vaultAccessTree")->topLevelItemCount(), 1);
    QCOMPARE(child<QComboBox>(dialog, "vaultCombo")->count(), 0);
    QVERIFY(!child<QPushButton>(dialog, "grantButton")->isEnabled());

    // Removing its access gives the vault a new key, and the vault can be granted again
    QTRY_VERIFY(!dialog->isBusy());
    const int keyVersion = m_server->vaults.value(vaultId).current;
    dialog->revokeVault(vaultId);
    QTRY_VERIFY_WITH_TIMEOUT(m_server->roleOf(vaultId, "sa:" + saId).isEmpty(), 10000);
    QTRY_VERIFY(m_server->vaults.value(vaultId).current > keyVersion);
    QTRY_VERIFY(!dialog->isBusy());
    QTRY_VERIFY(dialog->vaultAccess().isEmpty());
    QTRY_COMPARE(child<QComboBox>(dialog, "vaultCombo")->count(), 1);
    dialog->grantSelectedVault();
    QTRY_COMPARE(m_server->roleOf(vaultId, "sa:" + saId), QString("read"));
    QTRY_VERIFY(!dialog->isBusy());

    // Another secret, with an expiry
    const auto expires = QDateTime::currentDateTimeUtc().addDays(30);
    dialog->issueSecret("staging", expires);
    QTRY_VERIFY(dialog->tokenDialog());
    QVERIFY(child<QLineEdit>(dialog->tokenDialog(), "serviceAccountToken")->text() != token);
    QTRY_COMPARE(child<QTreeWidget>(dialog, "secretsTree")->topLevelItemCount(), 2);
    closeTokenDialog(dialog);

    // Revoke the first one
    auto* secrets = child<QTreeWidget>(dialog, "secretsTree");
    for (int i = 0; i < secrets->topLevelItemCount(); ++i) {
        if (secrets->topLevelItem(i)->text(0) != "staging") {
            secrets->topLevelItem(i)->setSelected(true);
        }
    }
    MessageBox::setNextAnswer(MessageBox::Remove);
    dialog->revokeSelectedSecret();
    QTRY_COMPARE(secrets->topLevelItemCount(), 1);
    QCOMPARE(m_server->secrets.size(), 1);

    // Change the remaining secret's expiry from the dialog
    QCOMPARE(secrets->topLevelItem(0)->text(0), QString("staging"));
    secrets->topLevelItem(0)->setSelected(true);
    QTRY_VERIFY(child<QPushButton>(dialog, "secretExpiryButton")->isEnabled());
    const auto later = QDateTime::currentDateTimeUtc().addDays(60);
    dialog->setSelectedSecretExpiry(later);
    QTRY_COMPARE(m_server->secrets.constBegin()->expiresAt.toString(), later.toString(Qt::ISODate));
    QTRY_VERIFY(!dialog->isBusy());
    secrets->topLevelItem(0)->setSelected(true);
    dialog->setSelectedSecretExpiry({});
    QTRY_VERIFY(m_server->secrets.constBegin()->expiresAt.isNull());
    QTRY_COMPARE(secrets->topLevelItem(0)->text(3), QString("never"));
    QTRY_VERIFY(!dialog->isBusy());

    // Expire the whole service account
    dialog->setExpiry(QDateTime::currentDateTimeUtc().addDays(90));
    QTRY_VERIFY(m_server->serviceAccounts.value(saId).json.value("expires_at").isString());
    QTRY_VERIFY(!dialog->isBusy());

    // The audit log shows what happened, newest first, in words, with the server's name for the action kept
    auto* audit = child<QTreeWidget>(dialog, "auditTree");
    QTRY_VERIFY(audit->topLevelItemCount() >= 5);
    QTRY_COMPARE(audit->topLevelItem(0)->data(2, Qt::UserRole).toString(), QString("sa.update"));
    QCOMPARE(audit->topLevelItem(0)->text(2), QString("Service account changed"));
    QCOMPARE(audit->topLevelItem(1)->data(2, Qt::UserRole).toString(), QString("sa.secret.update"));
    // Filtering matches the words and the server's name alike
    auto* filter = child<QLineEdit>(dialog, "auditFilter");
    filter->setText("secret.issue");
    int shown = 0;
    for (int i = 0; i < audit->topLevelItemCount(); ++i) {
        shown += audit->topLevelItem(i)->isHidden() ? 0 : 1;
    }
    QCOMPARE(shown, 1);
    filter->clear();

    // Confirm an accepted member with the vault picked for them
    QString bob;
    m_server->addUser("bob@example.com", &bob);
    m_server->addOrgMember(orgId, "bob@example.com", "member", "accepted");
    m_server->vaults[vaultId].orgId = orgId;
    QSignalSpy reloaded(controller->account(), &AccountManager::vaultsChanged);
    controller->account()->reloadVaults();
    QVERIFY(reloaded.wait());
    dialog->loadMembers();
    QTRY_COMPARE(child<QTreeWidget>(dialog, "membersTree")->topLevelItemCount(), 2);
    dialog->confirmMember(bob.mid(5), {{vaultId, "write"}});
    QTRY_COMPARE(m_server->roleOf(vaultId, bob), QString("write"));
    dialog->close();
}

void TestGuiAccounts::testSignOutReturnsToTheStartScreen()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    // Signed in, the welcome screen has no link back to signing in
    QVERIFY(child<QLabel>(m_mainWindow.data(), "signInLink")->isHidden());
    auto* controller = m_mainWindow->accountController();
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    controller->createVault("Personal");
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 10000);

    // A restart picks the session up locked from the keychain, without touching the network
    controller->lockAccount();
    QTRY_COMPARE(tabs->count(), 0);
    {
        m_server->requests.clear();
        DatabaseTabWidget otherTabs;
        AccountController nextLaunch(&otherTabs);
        QVERIFY(!nextLaunch.needsStartScreen() || nextLaunch.account()->state() == AccountManager::State::SignedOut);
        nextLaunch.restore();
        QCOMPARE(nextLaunch.account()->state(), AccountManager::State::Locked);
        QVERIFY(!nextLaunch.needsStartScreen());
        QVERIFY(m_server->requests.isEmpty());
        nextLaunch.unlockAccount(Password);
        QTRY_COMPARE_WITH_TIMEOUT(otherTabs.count(), 1, 10000);
        nextLaunch.lockAccount();
        // The session this launch picked up is the same one, so don't end it on the server
        SyncServerClient::setAccountTokenProvider(controller->account()->accountId(),
                                                  controller->account()->tokenProvider());
    }
    controller->unlockAccount(Password);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 10000);

    headerMenu(accountButton(m_mainWindow.data()), QStringLiteral("Sign &Out"));
    QCOMPARE(controller->account()->state(), AccountManager::State::SignedOut);
    QTRY_COMPARE(tabs->count(), 0);
    QVERIFY(m_mainWindow->isStartScreenShown());
    QCOMPARE(controller->mode(), AccountController::Mode::Unset);
    QVERIFY(accountButton(m_mainWindow.data())->isHidden());
}

void TestGuiAccounts::testSwitchesAccountsWithoutSigningOut()
{
    const QString other("other@example.com");
    const auto secretKey = registerElsewhere(Email);
    const auto otherKey = registerElsewhere(other);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    auto* start = m_mainWindow->startScreen();

    // Locked, the lock screen offers the list, and adding an account keeps this one signed in
    controller->lockAccount();
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());
    m_mainWindow->accountLockScreen()->switchAccountRequested();
    QVERIFY(m_mainWindow->isStartScreenShown());
    QCOMPARE(start->currentPage(), AccountStartWidget::Page::Accounts);
    QTest::mouseClick(child<QPushButton>(start, "addAccountButton"), Qt::LeftButton);
    QTRY_COMPARE(start->currentPage(), AccountStartWidget::Page::SignIn);
    QCOMPARE(controller->account()->state(), AccountManager::State::SignedOut);
    signIn(other, otherKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    QCOMPARE(controller->account()->email(), other);

    // Back to the first: its lock screen, which asks only for the password
    controller->lockAccount();
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());
    m_mainWindow->accountLockScreen()->switchAccountRequested();
    m_server->requests.clear();
    QPushButton* row = nullptr;
    for (auto* button : start->findChildren<QPushButton*>("knownAccountRow")) {
        if (button->text().startsWith(Email)) {
            row = button;
        }
    }
    QVERIFY(row);
    QTest::mouseClick(row, Qt::LeftButton);
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());
    QCOMPARE(controller->account()->email(), Email);
    QCOMPARE(controller->account()->state(), AccountManager::State::Locked);
    QVERIFY(child<QLabel>(m_mainWindow->accountLockScreen(), "accountLockEmail")->text() == Email);
    for (const auto& request : m_server->requests) {
        QVERIFY(!request.contains("login"));
    }
    controller->unlockAccount(Password);
    QTRY_COMPARE_WITH_TIMEOUT(controller->account()->state(), AccountManager::State::Unlocked, 10000);
}

namespace
{
    ServiceAccountsDialog* openOrgDialog(MainWindow* window)
    {
        window->showServiceAccounts();
        ServiceAccountsDialog* dialog = nullptr;
        std::ignore = QTest::qWaitFor([&] { return (dialog = window->findChild<ServiceAccountsDialog*>()); }, 5000);
        return dialog;
    }

    QTreeWidgetItem* row(QTreeWidget* tree, const QString& text)
    {
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            if (tree->topLevelItem(i)->text(0) == text) {
                return tree->topLevelItem(i);
            }
        }
        return nullptr;
    }
} // namespace

void TestGuiAccounts::testCreatesAnOrgAndOrgVaults()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    auto* account = controller->account();
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    controller->createVault("Mine");
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 10000);

    // Create the org from the admin dialog; it is selected right away
    auto* dialog = openOrgDialog(m_mainWindow.data());
    QVERIFY(dialog);
    QTRY_VERIFY(!dialog->isBusy());
    QVERIFY(child<QPushButton>(dialog, "newOrgButton")->isEnabled());
    dialog->createOrg("Acme");
    QTRY_COMPARE(m_server->orgs.size(), 1);
    const auto orgId = m_server->orgs.constBegin()->id;
    QTRY_COMPARE(dialog->currentOrg(), orgId);
    QCOMPARE(dialog->currentRole(), QString("owner"));
    QTRY_COMPARE(child<QTreeWidget>(dialog, "membersTree")->topLevelItemCount(), 1);
    dialog->close();
    QTRY_VERIFY(account->org(orgId).canAdminister());

    // New vault: the dialog offers the org, and the vault is sealed to the org's other admin too
    QString carol;
    const auto carolKeys = m_server->addUser("carol@example.com", &carol);
    m_server->addOrgMember(orgId, "carol@example.com", "admin");
    m_mainWindow->createAccountVault();
    {
        // A card over the main window: the account and the org to pick from, the org picked to start with
        auto* newVault = m_mainWindow->findChild<NewVaultDialog*>("newAccountVaultDialog");
        QVERIFY(newVault);
        QTRY_VERIFY(newVault->isVisible());
        QVERIFY(m_mainWindow->findChild<QWidget*>("vaultNewVaultCard"));
        const auto orgRow = QStringLiteral("newVaultOwner-%1").arg(orgId);
        QVERIFY(child<QWidget>(newVault, "newVaultOwner-personal"));
        QVERIFY(child<QWidget>(newVault, orgRow));
        QCOMPARE(newVault->orgId(), orgId);
        // Create waits for a name
        auto* create = child<QPushButton>(m_mainWindow.data(), "newVaultCreate");
        QVERIFY(!create->isEnabled());
        child<QLineEdit>(newVault, "newVaultNameEdit")->setText("Mine");
        QVERIFY(create->isEnabled());
        // Picking the account says only the user can open it, and flags the name the account has already
        child<QAbstractButton>(newVault, "newVaultOwner-personalRadio")->click();
        QVERIFY(newVault->orgId().isEmpty());
        QVERIFY(child<QLabel>(newVault, "newVaultWhoTitle")->text().startsWith("Only you"));
        QVERIFY(child<QLabel>(newVault, "newVaultNameNote")->isVisibleTo(newVault));
        child<QAbstractButton>(newVault, orgRow + "Radio")->click();
        QVERIFY(child<QLabel>(newVault, "newVaultWhoTitle")->text().contains("Acme"));
        QVERIFY(!child<QLabel>(newVault, "newVaultNameNote")->isVisibleTo(newVault));
        child<QLineEdit>(newVault, "newVaultNameEdit")->setText("Deploy");
        create->click();
    }
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 10000);
    QTRY_COMPARE(account->keyring().vaults().size(), 2);
    QString vaultId;
    for (const auto& vault : m_server->vaults) {
        if (vault.orgId == orgId) {
            vaultId = vault.id;
        }
    }
    QVERIFY(!vaultId.isEmpty());
    QCOMPARE(m_server->roleOf(vaultId, carol), QString("manage"));
    QVERIFY(m_server->vaultKeyFor(vaultId, carol, carolKeys.encSk) == account->keyring().vaultKey(vaultId));

    // The database picker groups the vaults: personal ones first, then each org's under its name
    QTRY_COMPARE(pickerVaultRows(m_mainWindow.data()), QStringList({"Personal", "Mine", "Acme", "Deploy"}));
    // The headings can't be picked
    QStringList headings;
    pickerVaultRows(m_mainWindow.data(), &headings);
    QCOMPARE(headings, QStringList({"Personal", "Acme"}));
    const auto sections = AccountVaults::sections(account);
    QCOMPARE(sections.size(), 2);
    QCOMPARE(sections.at(1).orgId, orgId);

    // A confirmed admin the client can't seal to: the server answers 400, nothing is created
    QString erin;
    m_server->addUser("erin@example.com", &erin);
    m_server->directory.remove(erin);
    m_server->addOrgMember(orgId, "erin@example.com", "admin");
    QSignalSpy messages(controller, &AccountController::message);
    controller->createVault("Finance", orgId);
    QTRY_VERIFY(!messages.isEmpty());
    QCOMPARE(messages.last().at(1).value<VaultInfoBar::MessageType>(), VaultInfoBar::Error);
    QVERIFY2(messages.last().at(0).toString().contains("missing: " + erin),
             qPrintable(messages.last().at(0).toString()));
    QCOMPARE(m_server->vaults.size(), 2);
    QCOMPARE(tabs->count(), 2);
}

void TestGuiAccounts::testAcceptsAnInvitation()
{
    // Olivia owns an org on another device and invites Alice by email
    QScopedPointer<AccountManager> olivia(createManager(m_server));
    olivia->setServer(serverConfig());
    olivia->registerAccount("olivia@example.com", Password);
    QTRY_COMPARE_WITH_TIMEOUT(olivia->state(), AccountManager::State::Unlocked, 10000);
    const auto orgId = m_server->addOrg("Acme", "olivia@example.com");
    VaultSharing oliviaSharing(olivia.data());
    QString vaultId;
    oliviaSharing.createVault("Deploy", orgId, [&](const QString& id, const QSharedPointer<Database>&, const QString&) {
        vaultId = id;
    });
    QTRY_VERIFY_WITH_TIMEOUT(!vaultId.isEmpty() && olivia->keyring().contains(vaultId), 10000);
    ServiceAccountAdmin oliviaAdmin(olivia.data());
    bool invited = false;
    oliviaAdmin.invite(orgId, Email, "member", [&](bool ok, const QString&) { invited = ok; });
    QTRY_VERIFY(invited);
    const auto link = m_server->sentInvitations.last().second;

    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    auto* account = controller->account();

    // A pasted code that isn't one is refused before anything is sent
    QSignalSpy messages(controller, &AccountController::message);
    controller->acceptInvitation("https://app.openvireo.example/invitations");
    QTRY_COMPARE(messages.size(), 1);
    QCOMPARE(messages.last().at(1).value<VaultInfoBar::MessageType>(), VaultInfoBar::Error);
    QVERIFY(m_server->requests.filter("invitations/accept").isEmpty());

    // The link from the email, pasted into the Accept Invitation box
    QTimer::singleShot(0, this, [this, link] {
        // A Fluent content dialog with a text field, or a window of its own on Windows
        QDialog* input = nullptr;
        QTRY_VERIFY(input = inputPrompt(m_mainWindow.data()));
        auto* field = input->findChild<QLineEdit*>("vaultInputField");
        QVERIFY(field);
        field->setText(link);
        if (auto* content = qobject_cast<fluent::dialogs_flyouts::ContentDialog*>(input)) {
            content->done(fluent::dialogs_flyouts::ContentDialog::ResultPrimary);
        } else {
            input->accept();
        }
    });
    m_mainWindow->acceptAccountInvitation();
    QTRY_COMPARE(messages.size(), 2);
    QCOMPARE(messages.last().at(1).value<VaultInfoBar::MessageType>(), VaultInfoBar::Positive);
    QCOMPARE(m_server->orgMember(orgId, account->accountId())->status, QString("accepted"));
    // Alice waits for an admin: the org shows, without vaults
    QTRY_COMPARE(pickerVaultRows(m_mainWindow.data()), QStringList({"Acme (waiting for confirmation)"}));
    QVERIFY(!account->keyring().contains(vaultId));

    // Olivia confirms her with the vault; the access event makes this device reload
    ServiceAccountAdmin::Member alice;
    bool listed = false;
    oliviaAdmin.listMembers(orgId, [&](const QList<ServiceAccountAdmin::Member>& members, const QString&) {
        for (const auto& member : members) {
            if (member.email == Email) {
                alice = member;
            }
        }
        listed = true;
    });
    QTRY_VERIFY(listed);
    bool confirmed = false;
    oliviaAdmin.confirmMember(orgId, alice, {{vaultId, "write"}}, [&](bool ok, const QString&) { confirmed = ok; });
    QTRY_VERIFY(confirmed);
    account->handleAccessEvent({});
    QTRY_VERIFY_WITH_TIMEOUT(account->keyring().contains(vaultId), 10000);
    QTRY_COMPARE(pickerVaultRows(m_mainWindow.data()), QStringList({"Acme", "Deploy"}));
}

void TestGuiAccounts::testInvitesPromotesAndRemovesMembers()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    const auto orgId = m_server->addOrg("Acme", Email);
    controller->account()->reloadVaults();
    QTRY_VERIFY(controller->account()->org(orgId).canAdminister());
    controller->createVault("Deploy", orgId);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 10000);
    QTRY_COMPARE(controller->account()->keyring().vaults().size(), 1);
    const auto vaultId = controller->account()->keyring().vaults().first().id;
    QString bob;
    const auto bobKeys = m_server->addUser("bob@example.com", &bob);
    m_server->addOrgMember(orgId, "bob@example.com", "member", "accepted");

    auto* dialog = openOrgDialog(m_mainWindow.data());
    QVERIFY(dialog);
    QTRY_COMPARE(dialog->currentOrg(), orgId);
    auto* members = child<QTreeWidget>(dialog, "membersTree");
    auto* invitations = child<QTreeWidget>(dialog, "invitationsTree");
    QTRY_COMPARE(members->topLevelItemCount(), 2);

    // Invite by email, with a role; the pending invitation shows and can be cancelled
    QVERIFY(child<QPushButton>(dialog, "inviteButton")->isEnabled());
    dialog->invite("carol@example.com", "admin");
    QTRY_COMPARE(invitations->topLevelItemCount(), 1);
    QCOMPARE(invitations->topLevelItem(0)->text(1), QString("Admin"));
    QCOMPARE(m_server->sentInvitations.last().first, QString("carol@example.com"));
    QTRY_VERIFY(!dialog->isBusy());
    invitations->topLevelItem(0)->setSelected(true);
    QVERIFY(child<QPushButton>(dialog, "cancelInvitationButton")->isEnabled());
    dialog->cancelSelectedInvitation();
    QTRY_COMPARE(invitations->topLevelItemCount(), 0);
    QVERIFY(m_server->invitations.isEmpty());

    // Confirm Bob with the vault, then promote him: he gets manage on the org vaults
    QTRY_VERIFY(!dialog->isBusy());
    dialog->confirmMember(bob.mid(5), {{vaultId, "read"}});
    QTRY_COMPARE(m_server->roleOf(vaultId, bob), QString("read"));
    QTRY_VERIFY(!dialog->isBusy());
    QTRY_COMPARE(row(members, "bob@example.com")->text(2), QString("confirmed"));
    row(members, "bob@example.com")->setSelected(true);
    QVERIFY(child<QPushButton>(dialog, "changeRoleButton")->isEnabled());
    dialog->setMemberRole(bob.mid(5), "admin");
    QTRY_COMPARE(m_server->orgMember(orgId, bob.mid(5))->role, QString("admin"));
    QTRY_COMPARE(m_server->roleOf(vaultId, bob), QString("manage"));
    QTRY_COMPARE(row(members, "bob@example.com")->text(1), QString("Admin"));
    QTRY_VERIFY(!dialog->isBusy());
    dialog->setMemberRole(bob.mid(5), "member");
    QTRY_COMPARE(m_server->orgMember(orgId, bob.mid(5))->role, QString("member"));
    QTRY_VERIFY(!dialog->isBusy());

    // Removing him rotates the vault he could open
    const auto oldKey = controller->account()->keyring().vaultKey(vaultId);
    QTRY_VERIFY(row(members, "bob@example.com"));
    row(members, "bob@example.com")->setSelected(true);
    MessageBox::setNextAnswer(MessageBox::Remove);
    QTest::mouseClick(child<QPushButton>(dialog, "removeMemberButton"), Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(!dialog->isBusy() && members->topLevelItemCount() == 1, 10000);
    QVERIFY(!m_server->orgMember(orgId, bob.mid(5)));
    QCOMPARE(m_server->vaults.value(vaultId).current, 2);
    QTRY_VERIFY(controller->account()->keyring().vaultKey(vaultId) != oldKey);
    QVERIFY(m_server->vaultKeyFor(vaultId, bob, bobKeys.encSk, 2).empty());
    // The open vault follows the new key
    auto* widget = controller->vaultWidget(vaultId);
    QVERIFY(widget);
    QTRY_VERIFY(widget->database()->key()->rawKey()
                == VaultKeyring::compositeKeyFor(controller->account()->keyring().vaultKey(vaultId))->rawKey());
    // Only the owner is left; the last owner can't leave
    members->topLevelItem(0)->setSelected(true);
    QCOMPARE(child<QPushButton>(dialog, "removeMemberButton")->text(), QString("Leave…"));
    QVERIFY(!child<QPushButton>(dialog, "changeRoleButton")->isEnabled());
    auto* audit = child<QTreeWidget>(dialog, "auditTree");
    QStringList actions;
    QTRY_VERIFY([&] {
        actions.clear();
        for (int i = 0; i < audit->topLevelItemCount(); ++i) {
            actions << audit->topLevelItem(i)->data(2, Qt::UserRole).toString();
        }
        return actions.contains("org.member.remove");
    }());
    QVERIFY(actions.contains("org.member.role"));
    QVERIFY(actions.contains("org.invitation.cancel"));
    dialog->close();
}

void TestGuiAccounts::testOrgDialogGuidesOwnersAndAdmins()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);

    // Without an org, the window says how to get one instead of showing empty sections
    auto* dialog = openOrgDialog(m_mainWindow.data());
    QVERIFY(dialog);
    QTRY_VERIFY(!dialog->isBusy());
    auto* pages = child<QStackedWidget>(dialog, "orgPages");
    QCOMPARE(pages->currentWidget()->objectName(), QString("orgEmptyPage"));
    QVERIFY(dialog->navigation()->isHidden());

    // A new org opens on its invitations, the next thing to do
    dialog->createOrg("Acme");
    QTRY_VERIFY(!dialog->currentOrg().isEmpty());
    const auto orgId = dialog->currentOrg();
    QTRY_VERIFY(!dialog->navigation()->isHidden());
    QCOMPARE(dialog->currentSection(), ServiceAccountsDialog::Invitations);
    QCOMPARE(pages->currentWidget()->objectName(), QString("invitationsPage"));

    // A member who accepted shows first, with a badge on the section and a banner to review them
    QString bob;
    m_server->addUser("bob@example.com", &bob);
    m_server->addOrgMember(orgId, "bob@example.com", "member", "accepted");
    dialog->loadMembers();
    QTRY_COMPARE(dialog->waitingCount(), 1);
    auto* members = child<QTreeWidget>(dialog, "membersTree");
    QCOMPARE(members->topLevelItem(0)->text(0), QString("bob@example.com"));
    QCOMPARE(dialog->navigation()->item(ServiceAccountsDialog::Members)->data(OrgAdmin::CountRole).toInt(), 1);
    dialog->setCurrentSection(ServiceAccountsDialog::Members);
    auto* waitingBar = dialog->findChild<QWidget*>("membersWaitingBar");
    QVERIFY(waitingBar && waitingBar->isVisibleTo(dialog));
    auto* confirm = child<QPushButton>(dialog, "confirmMemberButton");
    QVERIFY(!confirm->isVisibleTo(dialog));
    members->topLevelItem(0)->setSelected(true);
    QVERIFY(confirm->isVisibleTo(dialog) && confirm->isEnabled());
    // The owner can't change their own role, and says why
    members->clearSelection();
    members->topLevelItem(1)->setSelected(true);
    QVERIFY(!child<QPushButton>(dialog, "changeRoleButton")->isEnabled());
    QVERIFY(!child<QPushButton>(dialog, "changeRoleButton")->toolTip().isEmpty());

    dialog->confirmMember(bob.mid(5));
    QTRY_COMPARE(dialog->waitingCount(), 0);
    QTRY_VERIFY(!waitingBar->isVisibleTo(dialog));
    QCOMPARE(dialog->navigation()->item(ServiceAccountsDialog::Members)->data(OrgAdmin::CountRole).toInt(), 0);
    QTRY_VERIFY(!dialog->isBusy());

    // Who can make share links is saved at once, and shows in the audit log
    QCOMPARE(dialog->shareLinkPolicy(), QString("on"));
    QVERIFY(child<QRadioButton>(dialog, "shareLinksOn")->isChecked());
    dialog->setShareLinkPolicy("managers");
    QTRY_COMPARE(m_server->orgs.value(orgId).shareLinks, QString("managers"));
    QTRY_COMPARE(dialog->shareLinkPolicy(), QString("managers"));
    QVERIFY(child<QRadioButton>(dialog, "shareLinksManagers")->isChecked());
    QTRY_VERIFY(m_mainWindow->accountController()->account()->org(orgId).shareLinks == "managers");
    auto* audit = child<QTreeWidget>(dialog, "auditTree");
    QTRY_VERIFY([&] {
        for (int i = 0; i < audit->topLevelItemCount(); ++i) {
            if (audit->topLevelItem(i)->data(2, Qt::UserRole).toString() == "org.share_links") {
                return audit->topLevelItem(i)->text(2) == "Share link setting changed";
            }
        }
        return false;
    }());

    // The section and org are there again next time
    QTRY_VERIFY(!dialog->isBusy());
    dialog->setCurrentSection(ServiceAccountsDialog::AuditLog);
    dialog->close();
    QTRY_VERIFY(!m_mainWindow->findChild<ServiceAccountsDialog*>());
    dialog = openOrgDialog(m_mainWindow.data());
    QVERIFY(dialog);
    QTRY_COMPARE(dialog->currentOrg(), orgId);
    QCOMPARE(dialog->currentSection(), ServiceAccountsDialog::AuditLog);
    QCOMPARE(child<QStackedWidget>(dialog, "orgPages")->currentWidget()->objectName(), QString("auditPage"));
    dialog->close();
}

void TestGuiAccounts::testOrgDialogAsAVaultCard()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    const auto orgId = m_server->addOrg("Acme", Email);
    m_mainWindow->accountController()->account()->reloadVaults();
    QTRY_VERIFY(m_mainWindow->accountController()->account()->org(orgId).canAdminister());

    // The organization window opens as a card over the main window, like Settings
    auto* dialog = openOrgDialog(m_mainWindow.data());
    QVERIFY(dialog);
    QPointer<OrgAdminModal> modal = m_mainWindow->findChild<OrgAdminModal*>();
    QVERIFY(modal);
    QVERIFY(modal->isOpen());
    QCOMPARE(modal->dialog(), dialog);
    QVERIFY(!dialog->isWindow());
    QTRY_COMPARE(dialog->currentOrg(), orgId);
    // The card brings the title and Done, so the window's own Close button stays hidden
    QVERIFY(!child<QDialogButtonBox>(dialog, "buttonBox")->isVisibleTo(dialog));
    QVERIFY(child<QPushButton>(modal.data(), "orgAdminDone")->isVisible());

    // The one-time token shows as a Fluent content dialog (a window of its own on Windows), and is forgotten when it
    // closes
    dialog->createServiceAccount("CI deploy");
    QTRY_VERIFY(dialog->tokenDialog());
    QCOMPARE(qobject_cast<fluent::dialogs_flyouts::ContentDialog*>(dialog->tokenDialog()) != nullptr,
             VaultDialog::canShowContentDialogOver(dialog));
    auto* token = child<QLineEdit>(dialog->tokenDialog(), "serviceAccountToken");
    QVERIFY(token->text().startsWith("ov_sa_"));
    closeTokenDialog(dialog);

    // Done closes the card and the window inside it
    QTRY_VERIFY(!dialog->isBusy());
    QTest::mouseClick(child<QPushButton>(modal.data(), "orgAdminDone"), Qt::LeftButton);
    QTRY_VERIFY(!modal);
    QTRY_VERIFY(!m_mainWindow->findChild<ServiceAccountsDialog*>());
}

namespace
{
    // Stands in for Touch ID, Windows Hello and Polkit: keeps the keys in memory, scrambled
    class MockQuickUnlock : public QuickUnlockInterface
    {
    public:
        bool available = true;
        // What the user does at the prompt
        enum class Answer
        {
            Authenticate,
            Cancel,
            Fail
        } answer = Answer::Authenticate;
        int prompts = 0;
        QHash<QUuid, QByteArray> keys;

        bool isAvailable() const override
        {
            return available;
        }
        QString errorString() const override
        {
            return QStringLiteral("the user could not be authenticated");
        }
        bool setKey(const QUuid& uuid, const QByteArray& key) override
        {
            keys.insert(uuid, scramble(key));
            return true;
        }
        bool getKey(const QUuid& uuid, QByteArray& key) override
        {
            ++prompts;
            key.clear();
            if (answer == Answer::Fail || !keys.contains(uuid)) {
                return false;
            }
            if (answer == Answer::Authenticate) {
                key = scramble(keys.value(uuid));
            }
            // A cancelled prompt succeeds with no key, as TouchID does
            return true;
        }
        bool hasKey(const QUuid& uuid) const override
        {
            return keys.contains(uuid);
        }
        void reset(const QUuid& uuid) override
        {
            keys.remove(uuid);
        }
        void reset() override
        {
            keys.clear();
        }

    private:
        static QByteArray scramble(QByteArray data)
        {
            for (auto& byte : data) {
                byte = static_cast<char>(byte ^ 0x5a);
            }
            return data;
        }
    };
    // The keychain, keeping every value ever saved so a test can check what reached it
    class RecordingBackend : public SyncTokenStore::Backend
    {
    public:
        explicit RecordingBackend(QStringList* saved)
            : m_saved(saved)
        {
        }
        QString load(const QString& key) override
        {
            return m_values.value(key);
        }
        bool save(const QString& key, const QString& token) override
        {
            m_values.insert(key, token);
            *m_saved << token;
            return true;
        }
        bool remove(const QString& key) override
        {
            m_values.remove(key);
            return true;
        }
        QString description() const override
        {
            return QStringLiteral("test");
        }

    private:
        QHash<QString, QString> m_values;
        QStringList* m_saved;
    };
} // namespace

void TestGuiAccounts::testQuickUnlocksTheAccount()
{
    MockQuickUnlock quickUnlock;
    const auto server = m_server;
    AccountController::setAccountManagerFactory([server, &quickUnlock] {
        auto* manager = createManager(server);
        manager->setQuickUnlock(&quickUnlock);
        return manager;
    });
    const auto secretKey = registerElsewhere(Email);
    QStringList saved;
    SyncTokenStore::setBackend(std::make_unique<RecordingBackend>(&saved));
    createWindow({});
    auto* controller = m_mainWindow->accountController();
    auto* account = controller->account();
    // The window's manager was made before this test; give it the mock too
    account->setQuickUnlock(&quickUnlock);
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    controller->createVault("Personal");
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 10000);

    // Signing in with the password handed the AUK (32 bytes) to the provider, never to the keychain
    QCOMPARE(quickUnlock.keys.size(), 1);
    QCOMPARE(quickUnlock.keys.constBegin()->size(), 32);
    const auto auk = [&] {
        auto key = quickUnlock.keys.constBegin().value();
        for (auto& byte : key) {
            byte = static_cast<char>(byte ^ 0x5a);
        }
        return key;
    }();
    QVERIFY(!saved.isEmpty());
    for (const auto& value : saved) {
        const auto bytes = value.toUtf8();
        QVERIFY(!bytes.contains(auk) && !bytes.contains(auk.toHex())
                && !value.contains(AccountCrypto::toBase64Url(auk)) && !bytes.contains(auk.toBase64()));
    }

    // Locked, the lock screen offers Quick Unlock first, beside the password
    auto* lockScreen = m_mainWindow->accountLockScreen();
    auto* quickButton = child<QPushButton>(lockScreen, "accountLockQuickUnlock");
    auto* message = child<VaultInfoBar>(lockScreen, "accountLockMessage");
    controller->lockAccount();
    QCOMPARE(account->state(), AccountManager::State::Locked);
    QTRY_COMPARE(tabs->count(), 0);
    QVERIFY(account->canQuickUnlock());
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());
    QVERIFY(!quickButton->isHidden());
    // It doesn't prompt until asked
    QCOMPARE(quickUnlock.prompts, 0);
    QVERIFY(!lockPassword(m_mainWindow.data())->isHidden());

    // Cancelling the prompt leaves the account locked and says nothing
    quickUnlock.answer = MockQuickUnlock::Answer::Cancel;
    QTest::mouseClick(quickButton, Qt::LeftButton);
    QCOMPARE(quickUnlock.prompts, 1);
    QCOMPARE(account->state(), AccountManager::State::Locked);
    QVERIFY(message->isHidden());

    // A failed prompt shows why
    quickUnlock.answer = MockQuickUnlock::Answer::Fail;
    QTest::mouseClick(quickButton, Qt::LeftButton);
    QCOMPARE(account->state(), AccountManager::State::Locked);
    QTRY_VERIFY(!message->isHidden());
    QVERIFY(message->text().contains("Quick Unlock"));

    // Authenticating opens every vault without the master password
    quickUnlock.answer = MockQuickUnlock::Answer::Authenticate;
    QTest::mouseClick(quickButton, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(account->state(), AccountManager::State::Unlocked, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 10000);
    QVERIFY(!tabs->databaseWidgetFromIndex(0)->isLocked());
    QTRY_VERIFY(!m_mainWindow->isAccountLockScreenShown());

    // Off in the settings, or without a provider, the button is gone
    controller->lockAccount();
    QTRY_COMPARE(tabs->count(), 0);
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());
    config()->set(Config::Security_QuickUnlock, false);
    QMetaObject::invokeMethod(lockScreen, "updateState");
    QVERIFY(!account->canQuickUnlock());
    QVERIFY(quickButton->isHidden());
    config()->set(Config::Security_QuickUnlock, true);
    quickUnlock.available = false;
    QMetaObject::invokeMethod(lockScreen, "updateState");
    QVERIFY(quickButton->isHidden());
    quickUnlock.available = true;
    QMetaObject::invokeMethod(lockScreen, "updateState");
    QVERIFY(!quickButton->isHidden());

    // A restart starts without it: the provider only keeps it in memory, as for databases
    {
        MockQuickUnlock afterRestart;
        DatabaseTabWidget otherTabs;
        AccountController nextLaunch(&otherTabs);
        nextLaunch.account()->setQuickUnlock(&afterRestart);
        nextLaunch.restore();
        QCOMPARE(nextLaunch.account()->state(), AccountManager::State::Locked);
        QVERIFY(!nextLaunch.account()->canQuickUnlock());
        // Don't end the session the window still uses
        SyncServerClient::setAccountTokenProvider(account->accountId(), account->tokenProvider());
    }

    // When the master password changed elsewhere the old AUK no longer opens the keyset: it is dropped
    auto wrapped = m_server->users[Email].keyset;
    auto changed = wrapped;
    // The keyset wrapped again under another AUK, as a password change on another device does
    changed["wrapped"] = AccountCrypto::wrappedKeysetJson(AccountCrypto::randomSecure(32), AccountCrypto::generateKeyset())
                             .value("wrapped");
    m_server->users[Email].keyset = changed;
    QTest::mouseClick(quickButton, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(account->state(), AccountManager::State::Locked, 10000);
    QTRY_VERIFY(message->text().contains("master password"));
    QVERIFY(quickUnlock.keys.isEmpty());
    QTRY_VERIFY(quickButton->isHidden());
    m_server->users[Email].keyset = wrapped;

    // Signing out forgets it as well
    controller->unlockAccount(Password);
    QTRY_COMPARE_WITH_TIMEOUT(account->state(), AccountManager::State::Unlocked, 10000);
    QCOMPARE(quickUnlock.keys.size(), 1);
    controller->signOut();
    QVERIFY(quickUnlock.keys.isEmpty());
    account->setQuickUnlock(nullptr);
    const auto restored = m_server;
    AccountController::setAccountManagerFactory([restored] { return createManager(restored); });
}

void TestGuiAccounts::openUrl(const QUrl& url)
{
    m_openedUrls.append(url);
}

void TestGuiAccounts::testLinksToAccountRecovery()
{
    createWindow({});
    auto* start = m_mainWindow->startScreen();
    auto* link = child<QLabel>(start, "recoverLink");
    QVERIFY(!link->isHidden());

    m_openedUrls.clear();
    QDesktopServices::setUrlHandler("http", this, "openUrl");
    QDesktopServices::setUrlHandler("https", this, "openUrl");
    // The form is on the website of the server the sign-in form points at
    child<QLineEdit>(start, "serverEdit")->setText("https://accounts.example.org/");
    emit link->linkActivated("#");
    QDesktopServices::unsetUrlHandler("http");
    QDesktopServices::unsetUrlHandler("https");
    QCOMPARE(m_openedUrls, QList<QUrl>{QUrl("https://accounts.example.org/recover")});

    QCOMPARE(AccountController::recoveryRequestUrl(" http://localhost:8000// "), QUrl("http://localhost:8000/recover"));
    QCOMPARE(AccountController::recoveryRequestUrl({}).toString(),
             AccountController::hostedServerUrl() + QStringLiteral("/recover"));
}

void TestGuiAccounts::testImportsAKdbxFile()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    controller->createVault("Mine");
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 10000);
    auto* vaultWidget = tabs->currentDatabaseWidget();
    QTRY_VERIFY(!vaultWidget->isLocked());
    QVERIFY(controller->isAccountVault(vaultWidget));

    QTemporaryDir dir;
    const auto path = dir.filePath("home.kdbx");
    {
        auto db = QSharedPointer<Database>::create();
        auto kdf = QSharedPointer<AesKdf>::create();
        kdf->setRounds(1);
        db->setKdf(kdf);
        auto key = QSharedPointer<CompositeKey>::create();
        key->addKey(QSharedPointer<PasswordKey>::create("file"));
        db->setKey(key);
        db->rootGroup()->setName("Home");
        addEntry(db.data(), "Mail");
        addEntry(db.data(), "Bank");
        QVERIFY(db->saveAs(path));
    }
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto originalBytes = file.readAll();
    file.close();

    // Opens the import modal on the KeePass 2 source, at its details step with the file and its password filled in
    auto openWizard = [&]() -> ImportWizard* {
        m_mainWindow->findChild<QAction*>("actionImport")->trigger();
        // Each import makes a new modal, which goes away once the wizard inside it finishes
        VaultImportModal* modal = nullptr;
        [&] { QTRY_VERIFY((modal = m_mainWindow->findChild<VaultImportModal*>("vaultImportModal"))); }();
        if (!modal) {
            return nullptr;
        }
        [&] { QTRY_VERIFY(modal->isOpen()); }();
        auto* wizard = modal->findChild<ImportWizard*>();
        if (!wizard) {
            return nullptr;
        }
        auto* sources = wizard->findChild<QListWidget*>("importTypeList");
        for (int i = 0; i < sources->count(); ++i) {
            if (sources->item(i)->data(Qt::UserRole) == ImportWizard::IMPORT_KEEPASS2) {
                sources->setCurrentRow(i);
            }
        }
        modal->next();
        if (modal->currentStep() != VaultImportModal::DetailsStep) {
            qWarning("The import modal didn't move on to the details");
            return nullptr;
        }
        wizard->setField("ImportFile", path);
        wizard->setField("ImportPassword", "file");
        return wizard;
    };
    // Continue to the review, then import
    auto finish = [this](ImportWizard* wizard) {
        QPointer<VaultImportModal> modal = m_mainWindow->findChild<VaultImportModal*>("vaultImportModal");
        QVERIFY(modal);
        QVERIFY(modal->isAncestorOf(wizard));
        modal->next();
        QTRY_COMPARE(wizard->currentId(), 1);
        QCOMPARE(modal->currentStep(), int(VaultImportModal::ReviewStep));
        modal->next();
        // The modal goes away with the wizard
        QTRY_VERIFY(!modal);
    };

    // Merge into the vault; signed in, the wizard also offers a new vault
    auto* wizard = openWizard();
    QVERIFY(wizard);
    auto* newVault = wizard->findChild<QRadioButton*>("newVaultRadio");
    QVERIFY(newVault && newVault->isVisible());
    auto* modes = wizard->findChild<QWidget*>("importKdbxModes");
    QVERIFY(!modes->isVisible());
    wizard->findChild<QRadioButton*>("existingDatabaseRadio")->setChecked(true);
    QVERIFY(modes->isVisible());
    QVERIFY(wizard->findChild<QRadioButton*>("importMergeRadio")->isChecked());
    finish(wizard);
    QTRY_COMPARE(titles(vaultWidget->database().data()), (QStringList{"Bank", "Mail"}));
    QCOMPARE(vaultWidget->database()->rootGroup()->name(), QString("Mine"));
    QVERIFY(vaultWidget->database()->isModified());

    // The same file again changes nothing
    wizard = openWizard();
    QVERIFY(wizard);
    wizard->findChild<QRadioButton*>("existingDatabaseRadio")->setChecked(true);
    finish(wizard);
    QCOMPARE(titles(vaultWidget->database().data()), (QStringList{"Bank", "Mail"}));

    // As a new vault of the account, named after the file's root group
    const auto vaultsBefore = m_server->vaults.size();
    wizard = openWizard();
    QVERIFY(wizard);
    wizard->findChild<QRadioButton*>("newVaultRadio")->setChecked(true);
    finish(wizard);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 10000);
    auto* imported = tabs->currentDatabaseWidget();
    QVERIFY(controller->isAccountVault(imported));
    QCOMPARE(imported->database()->rootGroup()->name(), QString("Home"));
    QCOMPARE(titles(imported->database().data()), (QStringList{"Bank", "Mail"}));
    QCOMPARE(m_server->vaults.size(), vaultsBefore + 1);
    const auto vaultId = controller->vaultIdOf(imported);
    QVERIFY(VaultKeyring::readVault(m_server->blobs.value(vaultId).data,
                                    controller->account()->keyring().compositeKey(vaultId)));

    // The file is unchanged
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), originalBytes);
}


void TestGuiAccounts::testLockScreenUnlocksTheAccount()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    auto* account = controller->account();
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    for (const auto& name : {QString("Personal"), QString("Work")}) {
        const auto before = tabs->count();
        controller->createVault(name);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), before + 1, 10000);
    }
    QVERIFY(!m_mainWindow->isAccountLockScreenShown());
    QDialog* noDialog = nullptr;

    // Locking the vault in front (e.g. the inactivity timer) shows the account's lock screen
    auto* work = tabs->currentDatabaseWidget();
    const auto workId = controller->vaultIdOf(work);
    QVERIFY(!workId.isEmpty());
    tabs->setCurrentIndex(0);
    tabs->setCurrentWidget(work);
    work->lock();
    QTRY_COMPARE(account->state(), AccountManager::State::Locked);
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());
    QCOMPARE(tabs->count(), 0);
    auto* lockScreen = m_mainWindow->accountLockScreen();
    QVERIFY(m_mainWindow->findChild<QWidget*>("welcomeWidget")->isHidden());
    QCOMPARE(child<QLabel>(lockScreen, "accountLockEmail")->text(), Email);
    QCOMPARE(child<QLabel>(lockScreen, "accountLockServer")->text(), QUrl(Issuer).host());

    // A wrong password shows on the card, not in the notification centre
    const auto notifications = m_mainWindow->notificationCenter()->notifications().size();
    lockPassword(m_mainWindow.data())->setText("wrong");
    clickUnlock(m_mainWindow.data());
    auto* message = child<QWidget>(lockScreen, "accountLockMessage");
    QTRY_VERIFY_WITH_TIMEOUT(message->isVisible(), 10000);
    // Set OPENVIREO_LOCK_SCREENSHOT to a .png path to save the lock screen with the error, for reviewing its layout
    const auto screenshot = qEnvironmentVariable("OPENVIREO_LOCK_SCREENSHOT");
    if (!screenshot.isEmpty()) {
        m_mainWindow->grab().save(screenshot);
    }
    QCOMPARE(account->state(), AccountManager::State::Locked);
    QVERIFY(lockPassword(m_mainWindow.data())->text().isEmpty());
    QCOMPARE(m_mainWindow->notificationCenter()->notifications().size(), notifications);

    // The right one unlocks, reopens both vaults and puts the one that was in front back in front
    lockPassword(m_mainWindow.data())->setText(Password);
    clickUnlock(m_mainWindow.data());
    QTRY_COMPARE_WITH_TIMEOUT(account->state(), AccountManager::State::Unlocked, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 10000);
    QVERIFY(!m_mainWindow->isAccountLockScreenShown());
    QTRY_COMPARE(controller->vaultIdOf(tabs->currentDatabaseWidget()), workId);
    QCOMPARE(m_mainWindow->findChild<QStackedWidget*>("stackedWidget")->currentIndex(),
             static_cast<int>(MainWindow::DatabaseTabScreen));

    // Account > Unlock Account… goes to the lock screen; there is no password dialog any more
    controller->lockAccount();
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());
    QMetaObject::invokeMethod(lockScreen, "dismissRequested");
    QTRY_VERIFY(!m_mainWindow->isAccountLockScreenShown());
    QVERIFY(!m_mainWindow->findChild<QWidget*>("welcomeWidget")->isHidden());
    accountAction(m_mainWindow.data(), tr("&Unlock Account…"))->trigger();
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());
    QVERIFY(!(noDialog = m_mainWindow->findChild<QDialog*>("vaultInputDialog")));
}

void TestGuiAccounts::testLockScreenStaysInFrontOfLocalDatabases()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    auto* account = controller->account();
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    auto* stack = m_mainWindow->findChild<QStackedWidget*>("stackedWidget");
    controller->createVault("Personal");
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 10000);

    QTemporaryDir dir;
    const auto path = dir.filePath("local.kdbx");
    {
        auto db = QSharedPointer<Database>::create();
        auto kdf = QSharedPointer<AesKdf>::create();
        kdf->setRounds(1);
        db->setKdf(kdf);
        auto key = QSharedPointer<CompositeKey>::create();
        key->addKey(QSharedPointer<PasswordKey>::create("a"));
        db->setKey(key);
        QVERIFY(db->saveAs(path));
    }
    m_mainWindow->openDatabase(path, "a");
    QTRY_COMPARE(tabs->count(), 2);
    QTRY_VERIFY(!tabs->currentDatabaseWidget()->isLocked());
    auto* local = tabs->currentDatabaseWidget();
    QVERIFY(!controller->isAccountVault(local));

    // The lock screen comes to the front; the local database stays open behind it
    controller->lockAccount();
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());
    QCOMPARE(tabs->count(), 1);
    QCOMPARE(tabs->currentDatabaseWidget(), local);
    QCOMPARE(stack->currentIndex(), static_cast<int>(MainWindow::WelcomeScreen));
    auto* dismiss = child<QLabel>(m_mainWindow->accountLockScreen(), "accountLockDismiss");
    QVERIFY(dismiss->text().contains(tr("Go to open databases")));

    // Going to the databases leaves the account locked
    QMetaObject::invokeMethod(m_mainWindow->accountLockScreen(), "dismissRequested");
    QTRY_COMPARE(stack->currentIndex(), static_cast<int>(MainWindow::DatabaseTabScreen));
    QVERIFY(!m_mainWindow->isAccountLockScreenShown());
    QCOMPARE(account->state(), AccountManager::State::Locked);

    // With the local database closed, the browser extension asking for an unlock brings the lock screen back
    local->database()->markAsClean();
    tabs->closeAllDatabaseTabs();
    QTRY_COMPARE(tabs->count(), 0);
    QVERIFY(!m_mainWindow->isAccountLockScreenShown());
    tabs->performBrowserUnlock();
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());
}

void TestGuiAccounts::testLockScreenAtStartup()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    auto* account = controller->account();

    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    controller->lockAccount();
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());

    // What the next launch does: the session comes back locked and the last local database opens again,
    // behind the lock screen
    QTemporaryDir dir;
    const auto path = dir.filePath("local.kdbx");
    {
        auto db = QSharedPointer<Database>::create();
        auto kdf = QSharedPointer<AesKdf>::create();
        kdf->setRounds(1);
        db->setKdf(kdf);
        auto key = QSharedPointer<CompositeKey>::create();
        key->addKey(QSharedPointer<PasswordKey>::create("a"));
        db->setKey(key);
        QVERIFY(db->saveAs(path));
    }
    config()->set(Config::OpenPreviousDatabasesOnStartup, true);
    config()->set(Config::LastOpenedDatabases, QStringList{path});
    m_mainWindow->restoreConfigState();
    QTRY_COMPARE(tabs->count(), 1);
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());
    QCOMPARE(account->state(), AccountManager::State::Locked);
    tabs->closeAllDatabaseTabs();

    // Without the Secret Key on this device the card offers to sign in again
    SyncTokenStore::setBackend(SyncTokenStore::createMemoryBackend());
    m_mainWindow->accountLockScreen()->reset();
    auto* unlock = child<QPushButton>(m_mainWindow->accountLockScreen(), "accountLockUnlock");
    QVERIFY(VaultButton::withoutMnemonic(unlock->text()).contains(tr("Sign in again")));
    QVERIFY(lockPassword(m_mainWindow.data())->isHidden());
    QTest::mouseClick(unlock, Qt::LeftButton);
    QTRY_VERIFY(m_mainWindow->isStartScreenShown());
    QCOMPARE(child<QLineEdit>(m_mainWindow->startScreen(), "emailEdit")->text(), Email);
}

void TestGuiAccounts::testUnlocksOfflineFromTheLockScreen()
{
    const auto secretKey = registerElsewhere(Email);
    createWindow({});
    signIn(Email, secretKey);
    QTRY_VERIFY_WITH_TIMEOUT(!m_mainWindow->isStartScreenShown(), 10000);
    auto* controller = m_mainWindow->accountController();
    auto* account = controller->account();
    auto* tabs = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    controller->createVault("Personal");
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 10000);
    QTRY_COMPARE(account->keyring().vaults().size(), 1);
    QTRY_VERIFY(account->hasOfflineCache());

    controller->lockAccount();
    QTRY_VERIFY(m_mainWindow->isAccountLockScreenShown());

    // No network: the password unlocks from this device's copy and the vault opens from its local file
    m_server->unreachable = true;
    lockPassword(m_mainWindow.data())->setText(Password);
    clickUnlock(m_mainWindow.data());
    QTRY_COMPARE_WITH_TIMEOUT(account->state(), AccountManager::State::Unlocked, 10000);
    QVERIFY(account->isOffline());
    QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 10000);
    QVERIFY(!tabs->currentDatabaseWidget()->isLocked());
    QVERIFY(hasNotification(m_mainWindow.data(), tr("Working offline")));
    QVERIFY(!accountAction(m_mainWindow.data(), tr("&New Vault…"))->isEnabled());
    QVERIFY(!accountAction(m_mainWindow.data(), tr("&Share Vault…"))->isEnabled());
    QVERIFY(accountAction(m_mainWindow.data(), tr("&Lock Account"))->isEnabled());

    // Back online: the badge and the notice go, and the server commands come back
    m_server->unreachable = false;
    account->reconnect();
    QTRY_VERIFY_WITH_TIMEOUT(!account->isOffline(), 10000);
    QVERIFY(!hasNotification(m_mainWindow.data(), tr("Working offline")));
    QTRY_VERIFY(accountAction(m_mainWindow.data(), tr("&New Vault…"))->isEnabled());

    // Signing out wipes the offline copy
    const auto accountId = account->accountId();
    controller->signOut();
    QVERIFY(!QFile::exists(AccountOfflineCache::path(accountId)));
}

void TestGuiAccounts::testShareLinkDialogInTheVaultLayout()
{
    Database db;
    auto* entry = new Entry();
    entry->setUuid(QUuid::createUuid());
    entry->setTitle("Mail");
    entry->setUsername("someone@example.com");
    entry->setPassword("hunter2");
    entry->setGroup(db.rootGroup());

    // Over the main window, the dialog is the content of a card that brings the title and the buttons
    QWidget host;
    host.resize(1100, 800);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QPointer<ShareLinkDialog> dialog = ShareLinkDialog::present(nullptr, "vault", entry, &host);
    QVERIFY(host.findChild<VaultModal*>());
    QVERIFY(!child<QWidget>(dialog, "shareLinkCommands")->isVisibleTo(dialog));
    auto* make = child<QPushButton>(&host, "vaultShareLinkMake");
    QVERIFY(make && make->isVisible());
    // No way to make links here, so nothing to make one with
    QVERIFY(!make->isEnabled());

    // The passcode shows only while it's asked for
    auto* passcode = child<QLineEdit>(dialog, "shareLinkPasscode");
    QVERIFY(!passcode->isVisibleTo(dialog));
    auto* require = dialog->findChild<VaultCheckBox*>();
    QVERIFY(require);
    for (auto* box : dialog->findChildren<VaultCheckBox*>()) {
        if (box->text() == ShareLinkDialog::tr("Require a passcode")) {
            require = box;
        }
    }
    require->setChecked(true);
    QVERIFY(passcode->isVisibleTo(dialog));
    QCOMPARE(passcode->text().size(), 14);

    // Cancel closes the card with the dialog
    QTest::mouseClick(child<QPushButton>(&host, "vaultShareLinkCancel"), Qt::LeftButton);
    QTRY_VERIFY(!dialog);
    QTRY_VERIFY(!host.findChild<VaultModal*>());

    // Over another dialog, it is a Fluent window of its own with its own commands
    QDialog other;
    other.show();
    QPointer<ShareLinkDialog> text = ShareLinkDialog::present(nullptr, {}, nullptr, &other);
    QVERIFY(text->isWindow());
    QVERIFY(child<QWidget>(text, "shareLinkCommands")->isVisibleTo(text));
    text->reject();
    QTRY_VERIFY(!text);
}

void TestGuiAccounts::testOrgPromptFallsBackToAVaultWindow()
{
    // With the window hidden there is no card to show over: the prompt is a vault-styled window of its own
    QWidget hidden;
    OrgAdmin::Prompt prompt(&hidden, "Invite a member", "Send invite", "orgPromptFallback");
    prompt.addText("They get an email to join as a member.");
    bool checked = false;
    QTimer::singleShot(0, this, [&] {
        VaultDialog* window = nullptr;
        for (auto* widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() == "orgPromptFallback") {
                window = qobject_cast<VaultDialog*>(widget);
            }
        }
        QVERIFY(window);
        QTRY_VERIFY(window->isVisible());
        QVERIFY(!window->isCard());
        QCOMPARE(window->presentation(), VaultDialog::OwnWindow);
        checked = true;
        window->reject();
    });
    QVERIFY(!prompt.exec());
    QVERIFY(checked);
}

void TestGuiAccounts::testDeletionDialogsInTheVaultLayout()
{
    QWidget host;
    host.resize(1100, 820);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    // Delete account: a card with its buttons in the footer, Delete off and red until it's confirmed
    QPointer<DeleteAccountDialog> remove = DeleteAccountDialog::present(nullptr, &host);
    QVERIFY(host.findChild<VaultModal*>("vaultDeleteAccountModal"));
    auto* deleteButton = child<VaultButton>(&host, "deleteAccountButton");
    QVERIFY(deleteButton->isVisible());
    QVERIFY(deleteButton->isDestructive());
    QVERIFY(!deleteButton->isEnabled());
    child<QPushButton>(&host, "deleteAccountCancel")->click();
    QTRY_VERIFY(!remove);

    // Scheduled for deletion: Restore waits for the master password
    QPointer<PendingDeletionDialog> pending = PendingDeletionDialog::present(nullptr, &host);
    QVERIFY(host.findChild<VaultModal*>("vaultPendingDeletionModal"));
    auto* restore = child<QPushButton>(&host, "pendingDeletionRestore");
    QVERIFY(restore->isVisible());
    QVERIFY(!restore->isEnabled());
    child<QLineEdit>(&host, "pendingDeletionPassword")->setText("secret");
    QVERIFY(restore->isEnabled());
    child<QPushButton>(&host, "pendingDeletionSignOut")->click();
    QTRY_VERIFY(!pending);
}

void TestGuiAccounts::testSharedLinksDialogInTheVaultLayout()
{
    QWidget host;
    host.resize(1100, 800);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QPointer<SharedLinksDialog> dialog = SharedLinksDialog::present(nullptr, &host);
    QVERIFY(host.findChild<VaultModal*>("vaultSharedLinksModal"));
    QVERIFY(!child<QPushButton>(&host, "sharedLinksClose")->isVisible());

    const auto now = QDateTime::currentDateTimeUtc();
    ItemShare::Listing entryLink;
    entryLink.id = "a";
    entryLink.title = "GitHub";
    entryLink.entryId = "entry";
    entryLink.status = "active";
    entryLink.maxOpens = 3;
    entryLink.opens = 1;
    entryLink.passcode = true;
    entryLink.expiresAt = now.addDays(6);
    ItemShare::Listing textLink;
    textLink.id = "b";
    textLink.title = "Deploy notes";
    textLink.status = "active";
    textLink.expiresAt = now.addSecs(600);
    ItemShare::Listing ended;
    ended.id = "c";
    ended.title = "Bank PIN";
    ended.status = "ended";
    ended.endReason = "revoked";
    ended.expiresAt = now.addDays(-1);
    dialog->setListing({entryLink, textLink, ended});

    // The active ones, each with its own Revoke
    auto rows = [&] {
        QList<QWidget*> visible;
        for (auto* row : dialog->findChildren<QWidget*>("sharedLinkRow")) {
            if (row->isVisibleTo(dialog)) {
                visible << row;
            }
        }
        return visible;
    };
    QCOMPARE(rows().size(), 2);
    QVERIFY(!child<QWidget>(dialog, "sharedLinksEmpty")->isVisibleTo(dialog));
    auto* first = rows().first();
    QCOMPARE(child<QLabel>(first, "sharedLinkStatus")->text(), SharedLinksDialog::tr("Active"));
    QVERIFY(child<QLabel>(first, "sharedLinkMeta")->text().contains("passcode"));

    // Revoke asks in the row; Keep puts it back
    QTest::mouseClick(child<QPushButton>(first, "sharedLinkRevoke"), Qt::LeftButton);
    QTRY_VERIFY(rows().first()->findChild<QPushButton*>("sharedLinkConfirmRevoke"));
    QTest::mouseClick(child<QPushButton>(rows().first(), "sharedLinkKeep"), Qt::LeftButton);
    QTRY_VERIFY(rows().first()->findChild<QPushButton*>("sharedLinkRevoke"));

    // The Ended tab lists why each ended
    auto* tabs = dialog->findChild<fluent::navigation::SelectorBar*>("sharedLinksTabs");
    QVERIFY(tabs);
    tabs->setSelectedIndex(1);
    QTRY_COMPARE(rows().size(), 1);
    QCOMPARE(child<QLabel>(rows().first(), "sharedLinkStatus")->text(), SharedLinksDialog::tr("Revoked"));
    QVERIFY(!rows().first()->findChild<QPushButton*>("sharedLinkRevoke"));

    // With none active, the list says so and offers the ended ones
    tabs->setSelectedIndex(0);
    dialog->setListing({ended});
    QTRY_VERIFY(child<QWidget>(dialog, "sharedLinksEmpty")->isVisibleTo(dialog));
    auto* seeEnded = child<QPushButton>(dialog, "sharedLinksSeeEnded");
    QVERIFY(seeEnded->isVisibleTo(dialog));
    QTest::mouseClick(seeEnded, Qt::LeftButton);
    QCOMPARE(tabs->selectedIndex(), 1);
    QTRY_COMPARE(rows().size(), 1);

    // Share Text… opens its card on top of this one
    QTest::mouseClick(child<QPushButton>(&host, "sharedLinksShareText"), Qt::LeftButton);
    QTRY_VERIFY(host.findChild<VaultModal*>("vaultShareLinkModal"));
    child<ShareLinkDialog>(&host, QString())->reject();
    QTRY_VERIFY(!host.findChild<VaultModal*>("vaultShareLinkModal"));

    // Closing the dialog closes its card
    dialog->reject();
    QTRY_VERIFY(!dialog);
    QTRY_VERIFY(!host.findChild<VaultModal*>("vaultSharedLinksModal"));
}
