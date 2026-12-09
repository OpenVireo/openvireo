/*
 *  Copyright (C) 2020 KeePassXC Team <team@keepassxc.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "BrowserSettingsWidget.h"
#include "ui_BrowserSettingsWidget.h"

#include "BrowserSettings.h"
#include "config-keepassx.h"
#include "core/CustomData.h"
#include "core/Database.h"
#include "core/Metadata.h"
#include "gui/DatabaseWidget.h"
#include "gui/MainWindow.h"
#include "gui/styles/StateColorPalette.h"
#include "gui/vault/VaultControls.h"
#include "gui/vault/VaultSettingsPage.h"

#include <components/basicinput/HyperlinkButton.h>
#include <components/status_info/InfoBar.h>

#include <QDesktopServices>
#include <QHBoxLayout>

#include <QFileDialog>
#include <QTextDocumentFragment>

namespace
{
    // The OpenVireo Browser store listings. Edge, Brave, Vivaldi and the other Chromium browsers
    // install from the Chrome Web Store, and Tor Browser from Firefox Add-ons.
    const QString FirefoxExtensionUrl = QStringLiteral("https://addons.mozilla.org/firefox/addon/openvireo/");
    const QString ChromeExtensionUrl =
        QStringLiteral("https://chromewebstore.google.com/detail/ogecgkbokcjipobddojjhapbfcppghcf");

    fluent::basicinput::HyperlinkButton*
    storeLink(const QString& text, const QString& name, const QString& url, QWidget* parent)
    {
        auto link = new fluent::basicinput::HyperlinkButton(text, QUrl(url), parent);
        link->setObjectName(name);
        link->setToolTip(url);
        return link;
    }
} // namespace

BrowserSettingsWidget::BrowserSettingsWidget(QWidget* parent)
    : QWidget(parent)
    , m_ui(new Ui::BrowserSettingsWidget())
{
    m_ui->setupUi(this);

    // The links to the stores are buttons in the card below; the label says why the extension matters
    m_ui->extensionLabel->setText(tr("Browser integration needs the OpenVireo Browser extension. "
                                     "The KeePassXC-Browser extension does not connect to OpenVireo."));

    m_ui->tabWidget->setEnabled(m_ui->enableBrowserSupport->isChecked());
    connect(m_ui->enableBrowserSupport, SIGNAL(toggled(bool)), m_ui->tabWidget, SLOT(setEnabled(bool)));
    connect(m_ui->enableBrowserSupport, SIGNAL(toggled(bool)), SLOT(validateProxyLocation()));
    connect(m_ui->enableBrowserSupport, SIGNAL(toggled(bool)), SLOT(updateExtensionPrompt()));

    // Custom Browser option
#ifdef Q_OS_WIN
    // TODO: Custom browser is disabled on Windows
    m_ui->customBrowserSupport->setVisible(false);
    m_ui->customBrowserGroupBox->setVisible(false);
#else
    connect(m_ui->customBrowserLocationBrowseButton, SIGNAL(clicked()), SLOT(showCustomBrowserLocationFileDialog()));
    connect(m_ui->customBrowserSupport, SIGNAL(toggled(bool)), m_ui->customBrowserGroupBox, SLOT(setEnabled(bool)));
#endif

    // Custom Proxy option
    m_ui->customProxyLocation->setEnabled(m_ui->useCustomProxy->isChecked());
    m_ui->customProxyLocationBrowseButton->setEnabled(m_ui->useCustomProxy->isChecked());

    connect(m_ui->useCustomProxy, SIGNAL(toggled(bool)), m_ui->customProxyLocation, SLOT(setEnabled(bool)));
    connect(m_ui->useCustomProxy, SIGNAL(toggled(bool)), m_ui->customProxyLocationBrowseButton, SLOT(setEnabled(bool)));
    connect(m_ui->useCustomProxy, SIGNAL(toggled(bool)), SLOT(validateProxyLocation()));
    connect(m_ui->customProxyLocation, SIGNAL(editingFinished()), SLOT(validateProxyLocation()));
    connect(m_ui->customProxyLocationBrowseButton, SIGNAL(clicked()), this, SLOT(showProxyLocationFileDialog()));

    m_ui->messageWidget->setVisible(false);
    m_ui->messageWidget->setCloseButtonVisible(false);
    m_ui->messageWidget->setWordWrap(true);
    m_ui->messageWidget->setAutoHideTimeout(VaultInfoBar::DisableAutoHide);

#ifndef Q_OS_LINUX
    m_ui->snapWarningLabel->setVisible(false);
#endif

#ifdef Q_OS_WIN
    // Brave uses Chrome's registry settings
    m_ui->braveSupport->setHidden(true);
    // Vivaldi uses Chrome's registry settings
    m_ui->vivaldiSupport->setHidden(true);
    m_ui->chromeSupport->setText("Chrome, Vivaldi, and Brave");
    // Tor Browser uses Firefox's registry settings
    m_ui->torBrowserSupport->setHidden(true);
    m_ui->firefoxSupport->setText("Firefox and Tor Browser");
#endif

#ifndef QT_DEBUG
    m_ui->customExtensionId->setVisible(false);
    m_ui->customExtensionLabel->setVisible(false);
#endif

    buildVaultPage();
}

void BrowserSettingsWidget::buildVaultPage()
{
    VaultSettingsPage page(this, tr("Browser Integration"));
    page.addWidget(m_ui->messageWidget);

    // Until a browser has connected to one of the open vaults, the page leads with where to get the extension
    m_extensionPrompt = new fluent::status_info::InfoBar(this);
    m_extensionPrompt->setObjectName("browserExtensionPrompt");
    m_extensionPrompt->setSeverity(fluent::status_info::InfoBar::Informational);
    m_extensionPrompt->setTitle(tr("Get the browser extension"));
    m_extensionPrompt->setMessage(
        tr("No browser has connected yet. Install OpenVireo Browser, then click Connect in the extension."));
    m_extensionPrompt->setSingleLine(false);
    // Fits its two lines and the buttons, rather than the taller default of a multi-line bar
    m_extensionPrompt->setMultiLineActionMinHeight(1);
    m_extensionPrompt->setIsClosable(false);
    m_extensionPrompt->setIsOpen(true);
    m_extensionPrompt->setSizePolicy(QSizePolicy::Expanding, m_extensionPrompt->sizePolicy().verticalPolicy());
    auto promptActions = new QWidget(m_extensionPrompt);
    auto promptLayout = new QHBoxLayout(promptActions);
    promptLayout->setContentsMargins(0, 0, 0, 0);
    promptLayout->setSpacing(8);
    auto storeButton = [this, promptActions](const QString& text, const QString& name, const QString& url) {
        auto button = new VaultButton(text, promptActions);
        button->setObjectName(name);
        button->setToolTip(url);
        connect(button, &QAbstractButton::clicked, this, [url] { QDesktopServices::openUrl(QUrl(url)); });
        return button;
    };
    auto firefoxButton =
        storeButton(tr("Get for Firefox"), QStringLiteral("browserExtensionPromptFirefox"), FirefoxExtensionUrl);
    firefoxButton->setFluentStyle(fluent::basicinput::Button::Accent);
    promptLayout->addWidget(firefoxButton);
    promptLayout->addWidget(
        storeButton(tr("Get for Chrome or Edge"), QStringLiteral("browserExtensionPromptChrome"), ChromeExtensionUrl));
    m_extensionPrompt->setActionWidget(promptActions);
    m_extensionPrompt->hide();
    page.addWidget(m_extensionPrompt);

    // The options explain themselves in their tool tips; the cards show them below the option
    auto addToggle = [](VaultSettingsSection* section, QAbstractButton* checkBox) {
        return section->addToggle(checkBox, checkBox->toolTip());
    };

    // The extension it needs, and the browsers it can't reach, belong with the switch itself
    auto integration = page.addSection();
    auto enable = integration->addToggle(m_ui->enableBrowserSupport);
    enable->setCollapsible(false);
    m_ui->extensionLabel->setWordWrap(true);
    enable->addWidget(m_ui->extensionLabel);
    // Once a browser has connected, the stores stay one click away under the switch
    m_storeLinks = {
        storeLink(tr("Firefox Add-ons"), QStringLiteral("browserExtensionFirefoxLink"), FirefoxExtensionUrl, this),
        storeLink(tr("Chrome Web Store"), QStringLiteral("browserExtensionChromeLink"), ChromeExtensionUrl, this)};
    enable->addSetting(tr("Get OpenVireo Browser"),
                       QWidgetList{m_storeLinks.first(), m_storeLinks.last()},
                       tr("The Chrome Web Store also serves Edge, Brave, Vivaldi and other Chromium browsers"));
    m_ui->snapWarningLabel->setWordWrap(true);
    enable->addWidget(m_ui->snapWarningLabel);

    // The sections are disabled with the tabs of the form while browser integration is off.
    // The browsers fold into one card, as in WinUI's SettingsExpander, rather than a card each.
    // Some browsers share another's settings on Windows and are hidden there.
    auto browsers = page.addSection(tr("Browsers"));
    browsers->follow(m_ui->tabWidget);
    auto browsersTitle = m_ui->browsersGroupBox->title().trimmed();
    while (browsersTitle.endsWith(QLatin1Char(':')) || browsersTitle.endsWith(QChar(0xff1a))) {
        browsersTitle.chop(1);
    }
    auto browserList = browsers->addSetting(browsersTitle, QWidgetList{});
    for (auto browser : {m_ui->chromeSupport,
                         m_ui->chromiumSupport,
                         m_ui->firefoxSupport,
                         m_ui->edgeSupport,
                         m_ui->braveSupport,
                         m_ui->vivaldiSupport,
                         m_ui->torBrowserSupport}) {
        browserList->addToggle(browser);
    }

    auto behavior = page.addSection(tr("Behavior"));
    behavior->follow(m_ui->tabWidget);
    addToggle(behavior, m_ui->showNotification);
    addToggle(behavior, m_ui->unlockDatabase);
    addToggle(behavior, m_ui->matchUrlScheme);
    addToggle(behavior, m_ui->bestMatchOnly);
    addToggle(behavior, m_ui->allowExpiredCredentials);
    addToggle(behavior, m_ui->searchInAllDatabases);

    auto advanced = page.addSection(m_ui->tabWidget->tabText(m_ui->tabWidget->indexOf(m_ui->tab_2)));
    advanced->follow(m_ui->tabWidget);
    // The warning reads as a Fluent warning over the section, rather than a banner inside a card
    auto advancedWarning = new fluent::status_info::InfoBar(this);
    advancedWarning->setObjectName("advancedSettingsWarning");
    advancedWarning->setSeverity(fluent::status_info::InfoBar::Warning);
    advancedWarning->setMessage(QTextDocumentFragment::fromHtml(m_ui->advancedMessageWidget->text()).toPlainText());
    advancedWarning->setIsClosable(false);
    advancedWarning->setIsOpen(true);
    advancedWarning->setSizePolicy(QSizePolicy::Expanding, advancedWarning->sizePolicy().verticalPolicy());
    m_ui->advancedMessageWidget->hide();
    advanced->addHeaderWidget(advancedWarning, {});
    addToggle(advanced, m_ui->alwaysAllowAccess);
    addToggle(advanced, m_ui->alwaysAllowUpdate);
    addToggle(advanced, m_ui->httpAuthPermission);
    addToggle(advanced, m_ui->supportKphFields);
    addToggle(advanced, m_ui->allowLocalhostWithPasskeys);
    addToggle(advanced, m_ui->noMigrationPrompt);
    addToggle(advanced, m_ui->updateBinaryPath);
    addToggle(advanced, m_ui->allowGetDatabaseEntriesRequest);

    // These lead into fields in the form, or end like a sentence; a card's caption has no trailing punctuation
    for (auto checkBox : {m_ui->useCustomProxy, m_ui->customBrowserSupport, m_ui->noMigrationPrompt}) {
        auto text = checkBox->text().trimmed();
        while (text.endsWith(QLatin1Char(':')) || text.endsWith(QChar(0xff1a)) || text.endsWith(QLatin1Char('.'))) {
            text.chop(1);
        }
        checkBox->setText(text);
    }

    auto customProxy = addToggle(advanced, m_ui->useCustomProxy);
    customProxy->addSetting(tr("Proxy location"),
                            {m_ui->customProxyLocation, m_ui->customProxyLocationBrowseButton});

    // The form enables these with the group box they leave behind
    auto customBrowser = advanced->addToggle(m_ui->customBrowserSupport);
    customBrowser->addSetting(m_ui->customBrowserLabel, m_ui->browserTypeComboBox);
    customBrowser->addSetting(m_ui->customBrowserLabel_2,
                              {m_ui->customBrowserLocation, m_ui->customBrowserLocationBrowseButton});
    const QWidgetList customBrowserControls = {m_ui->browserTypeComboBox,
                                               m_ui->customBrowserLocation,
                                               m_ui->customBrowserLocationBrowseButton};
    auto enableCustomBrowser = [customBrowserControls](bool enabled) {
        for (auto control : customBrowserControls) {
            control->setEnabled(enabled);
        }
    };
    enableCustomBrowser(m_ui->customBrowserSupport->isChecked());
    connect(m_ui->customBrowserSupport, &QAbstractButton::toggled, this, enableCustomBrowser);

    advanced->addSetting(m_ui->customExtensionLabel, m_ui->customExtensionId);

    page.finish();
}

BrowserSettingsWidget::~BrowserSettingsWidget()
{
}

void BrowserSettingsWidget::loadSettings()
{
    auto settings = browserSettings();
    m_ui->enableBrowserSupport->setChecked(settings->isEnabled());

    m_ui->showNotification->setChecked(settings->showNotification());
    m_ui->bestMatchOnly->setChecked(settings->bestMatchOnly());
    m_ui->unlockDatabase->setChecked(settings->unlockDatabase());
    m_ui->matchUrlScheme->setChecked(settings->matchUrlScheme());

    // hide unimplemented options
    // TODO: fix this
    m_ui->showNotification->hide();

    m_ui->alwaysAllowAccess->setChecked(settings->alwaysAllowAccess());
    m_ui->alwaysAllowUpdate->setChecked(settings->alwaysAllowUpdate());
    m_ui->httpAuthPermission->setChecked(settings->httpAuthPermission());
    m_ui->searchInAllDatabases->setChecked(settings->searchInAllDatabases());
    m_ui->supportKphFields->setChecked(settings->supportKphFields());
    m_ui->allowLocalhostWithPasskeys->setChecked(settings->allowLocalhostWithPasskeys());
    m_ui->noMigrationPrompt->setChecked(settings->noMigrationPrompt());
    m_ui->useCustomProxy->setChecked(settings->useCustomProxy());
    m_ui->customProxyLocation->setText(settings->replaceHomePath(settings->customProxyLocation()));
    m_ui->updateBinaryPath->setChecked(settings->updateBinaryPath());
    m_ui->allowGetDatabaseEntriesRequest->setChecked(settings->allowGetDatabaseEntriesRequest());
    m_ui->allowExpiredCredentials->setChecked(settings->allowExpiredCredentials());
    m_ui->chromeSupport->setChecked(settings->browserSupport(BrowserShared::CHROME));
    m_ui->chromiumSupport->setChecked(settings->browserSupport(BrowserShared::CHROMIUM));
    m_ui->firefoxSupport->setChecked(settings->browserSupport(BrowserShared::FIREFOX));
    m_ui->edgeSupport->setChecked(settings->browserSupport(BrowserShared::EDGE));
#ifndef Q_OS_WIN
    m_ui->braveSupport->setChecked(settings->browserSupport(BrowserShared::BRAVE));
    m_ui->vivaldiSupport->setChecked(settings->browserSupport(BrowserShared::VIVALDI));
    m_ui->torBrowserSupport->setChecked(settings->browserSupport(BrowserShared::TOR_BROWSER));
#endif
#ifndef Q_OS_LINUX
    m_ui->snapWarningLabel->setVisible(false);
#endif

#ifdef KEEPASSXC_DIST_SNAP
    // Disable settings that will not work
    m_ui->useCustomProxy->setChecked(false);
    m_ui->useCustomProxy->setVisible(false);
    m_ui->customProxyLocation->setVisible(false);
    m_ui->customProxyLocationBrowseButton->setVisible(false);
    m_ui->updateBinaryPath->setChecked(false);
    m_ui->updateBinaryPath->setVisible(false);
    // No custom browser for snaps
    m_ui->customBrowserSupport->setVisible(false);
    m_ui->customBrowserGroupBox->setVisible(false);
#endif
#ifdef KEEPASSXC_DIST_FLATPAK
    // The sandbox makes custom proxy locations very unintuitive
    m_ui->useCustomProxy->setChecked(false);
    m_ui->useCustomProxy->setEnabled(false);
    m_ui->useCustomProxy->setVisible(false);
    m_ui->customProxyLocation->setVisible(false);
    // Won't work with xdg portals and executables that must be browser accessible
    m_ui->customProxyLocationBrowseButton->setVisible(false);
#endif

    const auto customBrowserSet = settings->customBrowserSupport();
    m_ui->customBrowserSupport->setChecked(customBrowserSet);
    m_ui->customBrowserGroupBox->setEnabled(customBrowserSet);
    m_ui->browserTypeComboBox->clear();
    m_ui->browserTypeComboBox->addItem(tr("Firefox"), BrowserShared::SupportedBrowsers::FIREFOX);
    m_ui->browserTypeComboBox->addItem(tr("Chromium"), BrowserShared::SupportedBrowsers::CHROMIUM);
    auto typeIndex = m_ui->browserTypeComboBox->findData(settings->customBrowserType());
    if (typeIndex >= 0) {
        m_ui->browserTypeComboBox->setCurrentIndex(typeIndex);
    }
    m_ui->customBrowserLocation->setText(settings->replaceHomePath(settings->customBrowserLocation()));

#ifdef QT_DEBUG
    m_ui->customExtensionId->setText(settings->customExtensionId());
#endif
    updateExtensionPrompt();

    // Validate the complete proxy location dependency - not only in case it is custom,
    // to make trouble-shooting for both developer and user easier
    validateProxyLocation();
}

// Whether a browser has connected to any of the unlocked vaults; nullopt while no vault is unlocked
// and there is nothing to tell from. The extension's keys are stored in the vault it connected to.
std::optional<bool> BrowserSettingsWidget::extensionConnected()
{
    auto mainWindow = getMainWindow();
    if (!mainWindow) {
        return {};
    }
    std::optional<bool> connected;
    for (auto dbWidget : mainWindow->getOpenDatabases()) {
        auto db = dbWidget ? dbWidget->database() : QSharedPointer<Database>();
        if (!db || dbWidget->isLocked()) {
            continue;
        }
        connected = false;
        for (const auto& key : db->metadata()->customData()->keys()) {
            if (key.startsWith(CustomData::BrowserKeyPrefix)) {
                return true;
            }
        }
    }
    return connected;
}

void BrowserSettingsWidget::updateExtensionPrompt()
{
    if (!m_extensionPrompt) {
        return;
    }
    // The prompt and the links under the switch lead to the same stores; only one of them shows
    const auto connected = extensionConnected();
    const bool prompt = m_ui->enableBrowserSupport->isChecked() && connected.has_value() && !*connected;
    m_extensionPrompt->setVisible(prompt);
    for (const auto& link : m_storeLinks) {
        if (link) {
            link->setVisible(!prompt);
        }
    }
}

QString BrowserSettingsWidget::resolveCustomProxyLocation()
{
    auto settings = browserSettings();
    auto proxyLocation = m_ui->customProxyLocation->text().trimmed();
    proxyLocation = settings->replaceTildeHomePath(proxyLocation);
    return proxyLocation;
}

void BrowserSettingsWidget::validateProxyLocation()
{
#if !defined(KEEPASSXC_DIST_SNAP) && !defined(KEEPASSXC_DIST_FLATPAK)
    // Reset the UI
    m_ui->messageWidget->setVisible(false);
    m_ui->customProxyLocation->setStyleSheet("");
    m_ui->customProxyLocation->setToolTip("");

    if (m_ui->enableBrowserSupport->isChecked()) {
        // If we are using a custom proxy location, check if it exists and display warning if not
        if (m_ui->useCustomProxy->isChecked()) {
            if (!QFile::exists(resolveCustomProxyLocation())) {
                StateColorPalette statePalette;
                auto color = statePalette.color(StateColorPalette::ColorRole::Error);
                m_ui->customProxyLocation->setStyleSheet(QString("QLineEdit { background: %1; }").arg(color.name()));
                m_ui->customProxyLocation->setToolTip(tr("The custom proxy location does not exist."));

                m_ui->messageWidget->showMessage(tr("<b>Error:</b> The custom proxy location does not exist. Correct "
                                                    "this in the advanced settings tab."),
                                                 VaultInfoBar::Error);
            }
        } else {
            // Otherwise check if the installed proxy exists
            auto expectedProxyLocation = browserSettings()->proxyLocationAsInstalled();
            if (!QFile::exists(expectedProxyLocation)) {
                m_ui->messageWidget->showMessage(
                    tr("<b>Error:</b> The installed proxy executable is missing from the expected location: %1<br/>"
                       "Please set a custom proxy location in the advanced settings or reinstall the application.")
                        .arg(expectedProxyLocation),
                    VaultInfoBar::Error);
            }
        }
    }
#endif
}

void BrowserSettingsWidget::saveSettings()
{
    auto settings = browserSettings();
    settings->setEnabled(m_ui->enableBrowserSupport->isChecked());
    settings->setShowNotification(m_ui->showNotification->isChecked());
    settings->setBestMatchOnly(m_ui->bestMatchOnly->isChecked());
    settings->setUnlockDatabase(m_ui->unlockDatabase->isChecked());
    settings->setMatchUrlScheme(m_ui->matchUrlScheme->isChecked());

    settings->setUseCustomProxy(m_ui->useCustomProxy->isChecked());
    settings->setCustomProxyLocation(resolveCustomProxyLocation());

    settings->setUpdateBinaryPath(m_ui->updateBinaryPath->isChecked());
    settings->setAllowGetDatabaseEntriesRequest(m_ui->allowGetDatabaseEntriesRequest->isChecked());
    settings->setAllowExpiredCredentials(m_ui->allowExpiredCredentials->isChecked());
    settings->setAlwaysAllowAccess(m_ui->alwaysAllowAccess->isChecked());
    settings->setAlwaysAllowUpdate(m_ui->alwaysAllowUpdate->isChecked());
    settings->setHttpAuthPermission(m_ui->httpAuthPermission->isChecked());
    settings->setSearchInAllDatabases(m_ui->searchInAllDatabases->isChecked());
    settings->setSupportKphFields(m_ui->supportKphFields->isChecked());
    settings->setAllowLocalhostWithPasskeys(m_ui->allowLocalhostWithPasskeys->isChecked());
    settings->setNoMigrationPrompt(m_ui->noMigrationPrompt->isChecked());

#ifdef QT_DEBUG
    settings->setCustomExtensionId(m_ui->customExtensionId->text());
#endif

    settings->setBrowserSupport(BrowserShared::CHROME, m_ui->chromeSupport->isChecked());
    settings->setBrowserSupport(BrowserShared::CHROMIUM, m_ui->chromiumSupport->isChecked());
    settings->setBrowserSupport(BrowserShared::FIREFOX, m_ui->firefoxSupport->isChecked());
    settings->setBrowserSupport(BrowserShared::EDGE, m_ui->edgeSupport->isChecked());
#ifndef Q_OS_WIN
    settings->setBrowserSupport(BrowserShared::BRAVE, m_ui->braveSupport->isChecked());
    settings->setBrowserSupport(BrowserShared::VIVALDI, m_ui->vivaldiSupport->isChecked());
    settings->setBrowserSupport(BrowserShared::TOR_BROWSER, m_ui->torBrowserSupport->isChecked());

    // Custom browser settings
    auto customBrowserEnabled = m_ui->customBrowserSupport->isChecked();
    settings->setCustomBrowserType(m_ui->browserTypeComboBox->currentData().toInt());
    settings->setCustomBrowserLocation(
        customBrowserEnabled ? browserSettings()->replaceTildeHomePath(m_ui->customBrowserLocation->text()) : "");
    settings->setCustomBrowserSupport(customBrowserEnabled);
    settings->setBrowserSupport(BrowserShared::CUSTOM, customBrowserEnabled);
#endif
}

void BrowserSettingsWidget::showProxyLocationFileDialog()
{
#ifdef Q_OS_WIN
    QString fileTypeFilter(QString("%1 (*.exe);;%2 (*.*)").arg(tr("Executable Files"), tr("All Files")));
#else
    QString fileTypeFilter(QString("%1 (*)").arg(tr("Executable Files")));
#endif

    auto initialFilePath = resolveCustomProxyLocation();
    if (QFileInfo::exists(initialFilePath)) {
        initialFilePath = QFileInfo(initialFilePath).filePath();
    } else {
        // ignore current status and set as it would be installed
        initialFilePath = QFileInfo(browserSettings()->proxyLocationAsInstalled()).filePath();
    }

    QString proxyLocation =
        QFileDialog::getOpenFileName(this, tr("Select custom proxy location"), initialFilePath, fileTypeFilter);

    if (!proxyLocation.isEmpty()) {
        proxyLocation = browserSettings()->replaceHomePath(proxyLocation);
        m_ui->customProxyLocation->setText(proxyLocation);
        validateProxyLocation();
    } else {
        // do not overwrite old proxy setting
    }
}

void BrowserSettingsWidget::showCustomBrowserLocationFileDialog()
{
    auto location = QFileDialog::getExistingDirectory(this,
                                                      tr("Select native messaging host folder location"),
                                                      QFileInfo(QCoreApplication::applicationDirPath()).filePath());

    location = browserSettings()->replaceHomePath(location);
    if (!location.isEmpty()) {
        m_ui->customBrowserLocation->setText(location);
    }
}
