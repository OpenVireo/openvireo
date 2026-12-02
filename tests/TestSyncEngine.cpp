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

#include "TestSyncEngine.h"

#include "account/AccountManager.h"
#include "account/CoreHost.h"
#include "account/VaultKeyring.h"
#include "core/Database.h"
#include "core/Entry.h"
#include "core/Group.h"
#include "core/Merger.h"
#include "core/Metadata.h"
#include "crypto/Crypto.h"
#include "crypto/kdf/AesKdf.h"
#include "gui/remote/SyncEngine.h"
#include "gui/remote/SyncTokenStore.h"
#include "keys/PasswordKey.h"
#include "mock/MockClock.h"
#include "util/CoreTestServers.h"

#include <QFile>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimeZone>
#include <QTimer>

#include <functional>
#include <optional>

QTEST_GUILESS_MAIN(TestSyncEngine)

namespace
{
    /*
     * An in-memory sync server with the same concurrency rules as keepassxc-sync-server.
     * beforePut runs before each upload is judged, to let "another device" upload first.
     */
    struct ServerData
    {
        QByteArray stored;
        QString etag;
        qint64 revision = 0;
    };

    class FakeSyncServer : public SyncServerClient
    {
    public:
        // Clients created with the same data talk to the same server
        explicit FakeSyncServer(const RemoteParams& params,
                                QSharedPointer<ServerData> serverData = QSharedPointer<ServerData>::create())
            : SyncServerClient(params)
            , data(std::move(serverData))
            , stored(data->stored)
            , etag(data->etag)
            , revision(data->revision)
        {
        }

        void store(const QByteArray& content)
        {
            stored = content;
            etag = etagFor(content);
            ++revision;
        }

        QSharedPointer<ServerData> data;
        QByteArray& stored;
        QString& etag;
        qint64& revision;
        QStringList requests;
        int networkErrors = 0;
        std::function<void()> beforePut;
        // How far the server's clock is ahead of this computer's; unset sends no Date
        std::optional<qint64> clockAheadMsec;

    protected:
        void send(const QByteArray& verb,
                  const QUrl&,
                  const Headers& headers,
                  const QByteArray& body,
                  int,
                  Callback callback) override
        {
            requests << QString::fromLatin1(verb);
            Response response;
            if (networkErrors > 0) {
                --networkErrors;
                response.networkError = "Host unreachable";
                deliverLater(response, std::move(callback));
                return;
            }

            const auto header = [&headers](const QByteArray& name) {
                for (const auto& pair : headers) {
                    if (pair.first == name) {
                        return QString::fromLatin1(pair.second);
                    }
                }
                return QString();
            };

            if (verb == "PUT") {
                if (beforePut) {
                    beforePut();
                }
                const auto ifMatch = header("If-Match");
                const auto ifNoneMatch = header("If-None-Match");
                if ((ifNoneMatch == "*" && !stored.isEmpty()) || (!ifMatch.isEmpty() && ifMatch != etag)) {
                    response.status = 412;
                } else {
                    response.status = stored.isEmpty() ? 201 : 200;
                    store(body);
                }
            } else if (stored.isEmpty()) {
                response.status = 404;
            } else if (verb == "HEAD" && header("If-None-Match") == etag) {
                response.status = 304;
            } else {
                response.status = 200;
                if (verb == "GET") {
                    response.body = stored;
                }
            }
            if (!stored.isEmpty()) {
                response.etag = etag;
                response.revision = revision;
            }
            if (clockAheadMsec) {
                // Whole seconds, as in a Date header
                auto time = QDateTime::currentDateTimeUtc().addMSecs(*clockAheadMsec);
                response.serverTime = QDateTime::fromSecsSinceEpoch(time.toSecsSinceEpoch(), QTimeZone::utc());
            }
            deliverLater(response, std::move(callback));
        }
    };

    RemoteParams serverParams()
    {
        RemoteParams params;
        params.name = "server";
        params.type = RemoteParams::Type::SyncServer;
        params.serverUrl = "https://sync.example.com";
        params.serverDatabaseId = "personal";
        params.serverToken = "token";
        return params;
    }

    QSharedPointer<CompositeKey> makeKey(const QString& password)
    {
        auto key = QSharedPointer<CompositeKey>::create();
        key->addKey(QSharedPointer<PasswordKey>::create(password));
        return key;
    }

    QSharedPointer<Database> createDatabase(const QString& filePath, const QString& password = "a")
    {
        auto db = QSharedPointer<Database>::create();
        auto kdf = QSharedPointer<AesKdf>::create();
        kdf->setRounds(1);
        db->setKdf(kdf);
        db->setKey(makeKey(password));
        QString error;
        if (!db->saveAs(filePath, Database::Atomic, {}, &error)) {
            qWarning("Failed to save %s: %s", qPrintable(filePath), qPrintable(error));
            return {};
        }
        return db;
    }

    void addEntry(Database* db, const QString& title)
    {
        auto* entry = new Entry();
        entry->setUuid(QUuid::createUuid());
        entry->setTitle(title);
        entry->setGroup(db->rootGroup());
    }

    QStringList titles(const Database* db)
    {
        QStringList result;
        for (const auto* entry : db->rootGroup()->entriesRecursive()) {
            result << entry->title();
        }
        result.sort();
        return result;
    }

    QByteArray readFile(const QString& filePath)
    {
        QFile file(filePath);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

    // Open the server's copy as another device would
    QSharedPointer<Database>
    openServerCopy(const FakeSyncServer* server, const QString& filePath, const QString& password = "a")
    {
        QFile file(filePath);
        if (!file.open(QIODevice::WriteOnly) || file.write(server->stored) != server->stored.size()) {
            return {};
        }
        file.close();
        auto db = QSharedPointer<Database>::create();
        if (!db->open(filePath, makeKey(password))) {
            return {};
        }
        return db;
    }

    // Another device adds an entry and uploads its copy
    bool uploadFromOtherDevice(FakeSyncServer* server, const QString& filePath, const QString& title)
    {
        auto db = openServerCopy(server, filePath);
        if (!db) {
            return false;
        }
        addEntry(db.data(), title);
        if (!db->save(Database::Atomic)) {
            return false;
        }
        server->store(readFile(filePath));
        return true;
    }

    // Same merge and saves as DatabaseWidget::syncWithDatabase
    bool mergeBothWays(Database* local, const QSharedPointer<Database>& remote, const Database* base, QString* error)
    {
        if (SyncEngine::mergeDatabases(local, remote.data(), base).isEmpty()) {
            return true;
        }
        return local->save(Database::Atomic, {}, error) && remote->save(Database::Atomic, {}, error);
    }

    Entry* findEntry(Database* db, const QString& title)
    {
        for (auto* entry : db->rootGroup()->entriesRecursive()) {
            if (entry->title() == title) {
                return entry;
            }
        }
        return nullptr;
    }

    // Edit an entry as of a given time, so tests don't depend on the clock
    void editEntry(Entry* entry, const std::function<void(Entry*)>& change, const QDateTime& when)
    {
        change(entry);
        auto timeInfo = entry->timeInfo();
        timeInfo.setLastModificationTime(when);
        entry->setTimeInfo(timeInfo);
    }

    void editEntry(Entry* entry, const QString& notes, const QDateTime& when)
    {
        editEntry(entry, [&notes](Entry* e) { e->setNotes(notes); }, when);
    }

    // Another device changes an entry of the server copy and uploads it
    bool editOnOtherDevice(FakeSyncServer* server,
                           const QString& filePath,
                           const QString& title,
                           const std::function<void(Entry*)>& change,
                           const QDateTime& when)
    {
        auto other = openServerCopy(server, filePath);
        if (!other || !findEntry(other.data(), title)) {
            return false;
        }
        editEntry(findEntry(other.data(), title), change, when);
        if (!other->save(Database::Atomic)) {
            return false;
        }
        server->store(readFile(filePath));
        return true;
    }

    bool historyHas(const Entry* entry, const std::function<bool(const Entry*)>& match)
    {
        for (const auto* item : entry->historyItems()) {
            if (match(item)) {
                return true;
            }
        }
        return false;
    }

    struct Fixture
    {
        // A second fixture can share the first one's server and act as another device
        explicit Fixture(const QString& name = "local", Fixture* sameServerAs = nullptr)
        {
            local = createDatabase(dir.filePath(name + ".kdbx"));
            if (sameServerAs) {
                // Start from the same database, as a device set up from the server would
                local.reset();
                QFile::copy(sameServerAs->local->filePath(), dir.filePath(name + ".kdbx"));
                local = QSharedPointer<Database>::create();
                local->open(dir.filePath(name + ".kdbx"), makeKey("a"));
            }
            server = sameServerAs ? new FakeSyncServer(serverParams(), sameServerAs->server->data)
                                  : new FakeSyncServer(serverParams());
            engine.reset(new SyncEngine(local, server, SyncStateStore(dir.filePath("state.json"))));
            engine->setMergeHandler(
                [this](const QSharedPointer<Database>& remote, const Database* base, QString* error) {
                    return mergeBothWays(local.data(), remote, base, error);
                });
            engine->setSaveHandler([this](QString* error) { return local->save(Database::Atomic, {}, error); });
        }

        // Run one sync to the end; returns the finished() arguments
        QList<QVariant> sync()
        {
            QSignalSpy finished(engine.data(), &SyncEngine::finished);
            engine->sync();
            if (finished.isEmpty() && !finished.wait(5000)) {
                return {};
            }
            return finished.takeFirst();
        }

        QTemporaryDir dir;
        QSharedPointer<Database> local;
        FakeSyncServer* server;
        QScopedPointer<SyncEngine> engine;
    };
} // namespace

void TestSyncEngine::initTestCase()
{
    QVERIFY(Crypto::init());
    // The account-vault cases keep their offline cache under AppDataLocation, and never touch the real Keychain
    QStandardPaths::setTestModeEnabled(true);
    SyncTokenStore::setBackend(SyncTokenStore::createMemoryBackend());
}

void TestSyncEngine::testStateStoreRoundTrip()
{
    QTemporaryDir dir;
    SyncStateStore store(dir.filePath("state.json"));
    auto params = serverParams();
    const auto dbPath = dir.filePath("a.kdbx");

    QVERIFY(store.load(dbPath, params).isEmpty());

    SyncState state;
    state.etag = "\"abc\"";
    state.revision = 7;
    state.lastSync = QDateTime::currentDateTimeUtc();
    state.generation = 4;
    const auto entryUuid = QUuid::createUuid();
    state.entries.insert(entryUuid, QDateTime::fromSecsSinceEpoch(1700000000, QTimeZone::utc()).toUTC());
    QVERIFY(store.save(dbPath, params, state));

    auto loaded = store.load(dbPath, params);
    QCOMPARE(loaded.etag, state.etag);
    QCOMPARE(loaded.revision, qint64(7));
    QCOMPARE(loaded.lastSync, state.lastSync);
    QCOMPARE(loaded.generation, qint64(4));
    QCOMPARE(loaded.entries, state.entries);

    // Another server database for the same file is tracked separately
    auto other = params;
    other.serverDatabaseId = "work";
    QVERIFY(store.load(dbPath, other).isEmpty());

    // The state file doesn't reveal which files or servers are synced
    auto contents = readFile(store.filePath());
    QVERIFY(!contents.contains("sync.example.com"));
    QVERIFY(!contents.contains("a.kdbx"));

    QVERIFY(store.remove(dbPath, params));
    QVERIFY(store.load(dbPath, params).isEmpty());
}

void TestSyncEngine::testFirstSyncUploadsLocalDatabase()
{
    Fixture f;
    QVERIFY(f.local);
    addEntry(f.local.data(), "Local entry");

    auto result = f.sync();
    QVERIFY(!result.isEmpty());
    QVERIFY2(result.at(0).toBool(), qPrintable(result.at(1).toString()));
    QCOMPARE(f.server->requests, QStringList({"GET", "PUT"}));
    QVERIFY(!f.local->isModified());
    QCOMPARE(f.server->stored, readFile(f.local->filePath()));

    auto state = SyncStateStore(f.dir.filePath("state.json")).load(f.local->filePath(), serverParams());
    QCOMPARE(state.etag, f.server->etag);
    QCOMPARE(state.revision, qint64(1));
}

void TestSyncEngine::testMergesChangesFromBothSides()
{
    Fixture f;
    QVERIFY(f.local);
    QVERIFY(f.sync().value(0).toBool());

    QVERIFY(uploadFromOtherDevice(f.server, f.dir.filePath("other.kdbx"), "Remote entry"));
    addEntry(f.local.data(), "Local entry");

    auto result = f.sync();
    QVERIFY2(result.value(0).toBool(), qPrintable(result.value(1).toString()));
    QCOMPARE(titles(f.local.data()), QStringList({"Local entry", "Remote entry"}));

    auto serverCopy = openServerCopy(f.server, f.dir.filePath("check.kdbx"));
    QVERIFY(serverCopy);
    QCOMPARE(titles(serverCopy.data()), QStringList({"Local entry", "Remote entry"}));
    QCOMPARE(f.server->revision, qint64(3));
}

void TestSyncEngine::testUnchangedSyncOnlyChecks()
{
    Fixture f;
    QVERIFY(f.local);
    QVERIFY(f.sync().value(0).toBool());
    f.server->requests.clear();

    auto result = f.sync();
    QVERIFY2(result.value(0).toBool(), qPrintable(result.value(1).toString()));
    QCOMPARE(f.server->requests, QStringList({"HEAD"}));
    QCOMPARE(f.server->revision, qint64(1));
}

void TestSyncEngine::testDownloadsWhenOnlyServerChanged()
{
    Fixture f;
    QVERIFY(f.local);
    QVERIFY(f.sync().value(0).toBool());
    QVERIFY(uploadFromOtherDevice(f.server, f.dir.filePath("other.kdbx"), "Remote entry"));
    f.server->requests.clear();

    auto result = f.sync();
    QVERIFY2(result.value(0).toBool(), qPrintable(result.value(1).toString()));
    QCOMPARE(f.server->requests.mid(0, 2), QStringList({"HEAD", "GET"}));
    QCOMPARE(titles(f.local.data()), QStringList({"Remote entry"}));
}

void TestSyncEngine::testRetriesAfterConflict()
{
    Fixture f;
    QVERIFY(f.local);
    QVERIFY(f.sync().value(0).toBool());
    addEntry(f.local.data(), "Local entry");

    // Another device uploads between our download and our upload, once
    bool raced = false;
    f.server->beforePut = [&] {
        if (!raced) {
            raced = true;
            QVERIFY(uploadFromOtherDevice(f.server, f.dir.filePath("other.kdbx"), "Concurrent entry"));
        }
    };
    f.server->requests.clear();

    auto result = f.sync();
    QVERIFY2(result.value(0).toBool(), qPrintable(result.value(1).toString()));
    QCOMPARE(f.server->requests, QStringList({"GET", "PUT", "GET", "PUT"}));

    auto serverCopy = openServerCopy(f.server, f.dir.filePath("check.kdbx"));
    QVERIFY(serverCopy);
    QCOMPARE(titles(serverCopy.data()), QStringList({"Concurrent entry", "Local entry"}));
    QCOMPARE(titles(f.local.data()), QStringList({"Concurrent entry", "Local entry"}));
}

void TestSyncEngine::testGivesUpAfterRepeatedConflicts()
{
    Fixture f;
    QVERIFY(f.local);
    QVERIFY(f.sync().value(0).toBool());
    addEntry(f.local.data(), "Local entry");

    int uploads = 0;
    f.server->beforePut = [&] {
        QVERIFY(uploadFromOtherDevice(f.server, f.dir.filePath("other.kdbx"), QString("Other %1").arg(++uploads)));
    };

    auto result = f.sync();
    QVERIFY(!result.value(0).toBool());
    QVERIFY2(result.value(1).toString().contains("another device"), qPrintable(result.value(1).toString()));
    QCOMPARE(uploads, SyncEngine::MaxAttempts);
    QCOMPARE(f.engine->state(), SyncEngine::State::Idle);
    // The local changes are kept
    QVERIFY(titles(f.local.data()).contains("Local entry"));
}

void TestSyncEngine::testAsksToUnlockWhenKeyDiffers()
{
    Fixture f;
    QVERIFY(f.local);
    auto otherDb = createDatabase(f.dir.filePath("other.kdbx"), "different");
    QVERIFY(otherDb);
    f.server->store(readFile(otherDb->filePath()));

    QSignalSpy unlockRequired(f.engine.data(), &SyncEngine::unlockRequired);
    QSignalSpy finished(f.engine.data(), &SyncEngine::finished);
    f.engine->sync();
    QVERIFY(unlockRequired.wait(5000));
    QCOMPARE(f.engine->state(), SyncEngine::State::WaitingForUnlock);
    QVERIFY(QFile::exists(unlockRequired.first().first().toString()));
    QVERIFY(finished.isEmpty());

    f.engine->resumeAfterUnlock(false);
    QCOMPARE(finished.count(), 1);
    QVERIFY(!finished.first().first().toBool());
    QCOMPARE(f.engine->state(), SyncEngine::State::Idle);
}

void TestSyncEngine::testBacksOffAfterNetworkError()
{
    Fixture f;
    QVERIFY(f.local);
    f.engine->setRetryOnNetworkError(true);
    f.server->networkErrors = 2;

    auto result = f.sync();
    QVERIFY(!result.value(0).toBool());
    QVERIFY2(result.value(1).toString().contains("Host unreachable"), qPrintable(result.value(1).toString()));
    QCOMPARE(f.engine->state(), SyncEngine::State::Backoff);
    QCOMPARE(f.engine->backoffMsec(), SyncEngine::FirstBackoffMsec);
    QVERIFY(!f.engine->isBusy());

    // Each failure doubles the delay
    QVERIFY(!f.sync().value(0).toBool());
    QCOMPARE(f.engine->backoffMsec(), SyncEngine::FirstBackoffMsec * 2);

    // Syncing again runs the retry now, and success resets the delay
    QVERIFY(f.sync().value(0).toBool());
    QCOMPARE(f.engine->state(), SyncEngine::State::Idle);
    QCOMPARE(f.engine->backoffMsec(), 0);
}

void TestSyncEngine::testCancelStopsTheSync()
{
    Fixture f;
    QVERIFY(f.local);

    QSignalSpy finished(f.engine.data(), &SyncEngine::finished);
    f.engine->sync();
    QVERIFY(f.engine->isBusy());
    f.engine->cancel();
    QCOMPARE(finished.count(), 1);
    QVERIFY(!finished.first().first().toBool());
    QCOMPARE(f.engine->state(), SyncEngine::State::Idle);

    // The answer to the cancelled request is dropped
    QTest::qWait(50);
    QCOMPARE(finished.count(), 1);
    QVERIFY(f.server->stored.isEmpty());
}

void TestSyncEngine::testMergeWaitsForTheGate()
{
    Fixture f;
    QVERIFY(f.local);
    QVERIFY(f.sync().value(0).toBool());
    QVERIFY(uploadFromOtherDevice(f.server, f.dir.filePath("other.kdbx"), "Remote entry"));

    bool editing = true;
    f.engine->setMergeGate([&editing] { return !editing; });
    QSignalSpy deferred(f.engine.data(), &SyncEngine::mergeDeferred);
    QSignalSpy finished(f.engine.data(), &SyncEngine::finished);

    f.engine->sync();
    QVERIFY(deferred.wait(5000));
    QCOMPARE(f.engine->state(), SyncEngine::State::WaitingToMerge);
    QVERIFY(f.engine->isBusy());
    QVERIFY(titles(f.local.data()).isEmpty());

    // Still editing: nothing happens
    f.engine->resumeMerge();
    QCOMPARE(f.engine->state(), SyncEngine::State::WaitingToMerge);

    editing = false;
    f.engine->resumeMerge();
    QVERIFY(finished.count() == 1 || finished.wait(5000));
    QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()));
    QCOMPARE(titles(f.local.data()), QStringList({"Remote entry"}));
}

void TestSyncEngine::testWaitsWhenEditingStartsWhileOpening()
{
    Fixture f;
    QVERIFY(f.local);
    QVERIFY(f.sync().value(0).toBool());
    QVERIFY(uploadFromOtherDevice(f.server, f.dir.filePath("other.kdbx"), "Remote entry"));

    // The user opens an editor just after the downloaded copy started opening
    bool editing = false;
    f.engine->setMergeGate([&editing] { return !editing; });
    connect(f.engine.data(), &SyncEngine::stateChanged, this, [&editing](SyncEngine::State state) {
        if (state == SyncEngine::State::Merging) {
            editing = true;
        }
    });
    QSignalSpy deferred(f.engine.data(), &SyncEngine::mergeDeferred);
    QSignalSpy finished(f.engine.data(), &SyncEngine::finished);

    f.engine->sync();
    QVERIFY(deferred.wait(5000));
    QCOMPARE(f.engine->state(), SyncEngine::State::WaitingToMerge);
    QVERIFY(titles(f.local.data()).isEmpty());

    // The copy is already open: closing the editor merges it at once
    editing = false;
    f.engine->resumeMerge();
    QVERIFY(finished.count() == 1 || finished.wait(5000));
    QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()));
    QCOMPARE(titles(f.local.data()), QStringList({"Remote entry"}));
}

void TestSyncEngine::testCancelWhileOpening()
{
    Fixture f;
    QVERIFY(f.local);
    QVERIFY(f.sync().value(0).toBool());
    QVERIFY(uploadFromOtherDevice(f.server, f.dir.filePath("other.kdbx"), "Remote entry"));

    int merges = 0;
    f.engine->setMergeHandler([&](const QSharedPointer<Database>& remote, const Database* base, QString* error) {
        ++merges;
        return mergeBothWays(f.local.data(), remote, base, error);
    });
    connect(f.engine.data(), &SyncEngine::stateChanged, this, [&f](SyncEngine::State state) {
        if (state == SyncEngine::State::Merging) {
            QTimer::singleShot(0, f.engine.data(), &SyncEngine::cancel);
        }
    });
    QSignalSpy finished(f.engine.data(), &SyncEngine::finished);
    f.engine->sync();
    QVERIFY(finished.count() == 1 || finished.wait(5000));
    QVERIFY(!finished.first().first().toBool());

    // The copy finishes opening after the cancel and is dropped
    QTest::qWait(500);
    QCOMPARE(merges, 0);
    QCOMPARE(finished.count(), 1);
    QCOMPARE(f.engine->state(), SyncEngine::State::Idle);
    QVERIFY(titles(f.local.data()).isEmpty());
}

void TestSyncEngine::testServerCopyBelongsToTheGuiThread()
{
    Fixture f;
    QVERIFY(f.local);
    addEntry(f.local.data(), "Shared");
    QVERIFY(f.sync().value(0).toBool());

    // Another device edits the entry, which keeps the old version in its history
    auto other = openServerCopy(f.server, f.dir.filePath("other.kdbx"));
    QVERIFY(other);
    auto* shared = findEntry(other.data(), "Shared");
    shared->beginUpdate();
    shared->setNotes("edited elsewhere");
    shared->endUpdate();
    QVERIFY(!shared->historyItems().isEmpty());
    QVERIFY(other->save(Database::Atomic));
    f.server->store(readFile(f.dir.filePath("other.kdbx")));

    // Objects read on another thread and left there would miss events and their timers wouldn't start
    QTest::failOnWarning(QRegularExpression("thread|Timers", QRegularExpression::CaseInsensitiveOption));
    bool checked = false;
    f.engine->setMergeHandler([&](const QSharedPointer<Database>& remote, const Database* base, QString* error) {
        auto* gui = QThread::currentThread();
        checked =
            remote->thread() == gui && remote->rootGroup()->thread() == gui && remote->metadata()->thread() == gui;
        for (auto* entry : remote->rootGroup()->entriesRecursive()) {
            checked = checked && entry->thread() == gui;
            for (const auto* item : entry->historyItems()) {
                checked = checked && item->thread() == gui;
            }
        }
        // Registered for lookups like any other database
        checked = checked && Database::databaseByUuid(remote->uuid()) == remote.data();
        return mergeBothWays(f.local.data(), remote, base, error);
    });
    auto result = f.sync();
    QVERIFY2(result.value(0).toBool(), qPrintable(result.value(1).toString()));
    QVERIFY(checked);
    QCOMPARE(findEntry(f.local.data(), "Shared")->notes(), QString("edited elsewhere"));
}

void TestSyncEngine::testGenerationRisesOnlyWithChanges()
{
    Fixture f;
    QVERIFY(f.local);
    QVERIFY(f.sync().value(0).toBool());
    QCOMPARE(SyncEngine::generationOf(f.local.data()), qint64(0));

    QVERIFY(uploadFromOtherDevice(f.server, f.dir.filePath("other.kdbx"), "Remote entry"));
    addEntry(f.local.data(), "Local entry");
    QVERIFY(f.sync().value(0).toBool());
    QCOMPARE(SyncEngine::generationOf(f.local.data()), qint64(1));
    auto serverCopy = openServerCopy(f.server, f.dir.filePath("check.kdbx"));
    QVERIFY(serverCopy);
    QCOMPARE(SyncEngine::generationOf(serverCopy.data()), qint64(1));

    // Nothing changed: no new generation and nothing uploaded
    const auto revision = f.server->revision;
    QVERIFY(f.sync().value(0).toBool());
    QCOMPARE(SyncEngine::generationOf(f.local.data()), qint64(1));
    QCOMPARE(f.server->revision, revision);
}

void TestSyncEngine::testTwoDevicesSettle()
{
    // Each step a minute apart, as on real devices, so newer custom data really is newer
    auto* clock = new MockClock();
    MockClock::setup(clock);
    auto teardown = qScopeGuard([] { MockClock::teardown(); });

    Fixture first("first");
    QVERIFY(first.local);
    QVERIFY(first.sync().value(0).toBool());
    Fixture second("second", &first);
    QVERIFY(second.local);

    clock->advanceMinute(1);
    addEntry(first.local.data(), "From first");
    QVERIFY(first.sync().value(0).toBool());
    clock->advanceMinute(1);
    addEntry(second.local.data(), "From second");
    QVERIFY(second.sync().value(0).toBool());
    clock->advanceMinute(1);
    QVERIFY(first.sync().value(0).toBool());
    QCOMPARE(titles(first.local.data()), QStringList({"From first", "From second"}));
    QCOMPARE(titles(second.local.data()), QStringList({"From first", "From second"}));

    // Once both have everything, syncing back and forth changes nothing on the server
    const auto revision = first.server->revision;
    for (int i = 0; i < 3; ++i) {
        clock->advanceMinute(1);
        QVERIFY(first.sync().value(0).toBool());
        clock->advanceMinute(1);
        QVERIFY(second.sync().value(0).toBool());
    }
    QCOMPARE(first.server->revision, revision);
}

void TestSyncEngine::testDetectsServerRevisionGoingBack()
{
    Fixture f;
    QVERIFY(f.local);
    QVERIFY(f.sync().value(0).toBool());
    const auto oldCopy = f.server->stored;
    QVERIFY(uploadFromOtherDevice(f.server, f.dir.filePath("other.kdbx"), "Remote entry"));
    QVERIFY(f.sync().value(0).toBool());

    // The server is restored from a backup: the old file and an old revision number
    f.server->stored = oldCopy;
    f.server->etag = SyncServerClient::etagFor(oldCopy);
    f.server->revision = 1;
    f.server->requests.clear();

    auto result = f.sync();
    QVERIFY(!result.value(0).toBool());
    QVERIFY2(result.value(1).toString().contains("older version"), qPrintable(result.value(1).toString()));
    QCOMPARE(f.engine->state(), SyncEngine::State::NeedsAttention);
    QCOMPARE(f.engine->attention(), SyncEngine::Attention::ServerRolledBack);
    QVERIFY(!f.engine->isBusy());
    QVERIFY(!f.server->requests.contains("PUT"));
    QCOMPARE(f.server->stored, oldCopy);

    // Asking again without accepting stops again
    QVERIFY(!f.sync().value(0).toBool());
    QCOMPARE(f.engine->state(), SyncEngine::State::NeedsAttention);

    // The user accepts: the server gets everything back, and later syncs compare against the new state
    QSignalSpy finished(f.engine.data(), &SyncEngine::finished);
    f.engine->syncAcceptingServerState();
    QVERIFY(finished.wait(5000));
    QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()));
    QCOMPARE(f.engine->attention(), SyncEngine::Attention::None);
    auto serverCopy = openServerCopy(f.server, f.dir.filePath("check.kdbx"));
    QVERIFY(serverCopy);
    QCOMPARE(titles(serverCopy.data()), QStringList({"Remote entry"}));
    QVERIFY(f.sync().value(0).toBool());
}

void TestSyncEngine::testDetectsOlderCopyBehindANewRevision()
{
    Fixture f;
    QVERIFY(f.local);
    QVERIFY(f.sync().value(0).toBool());
    const auto oldCopy = f.server->stored;
    QVERIFY(uploadFromOtherDevice(f.server, f.dir.filePath("other.kdbx"), "Remote entry"));
    addEntry(f.local.data(), "Local entry");
    QVERIFY(f.sync().value(0).toBool());
    QCOMPARE(SyncEngine::generationOf(f.local.data()), qint64(1));

    // A server that lies: a higher revision number, but the content of an older version
    f.server->store(oldCopy);
    auto result = f.sync();
    QVERIFY(!result.value(0).toBool());
    QVERIFY2(result.value(1).toString().contains("sync generation"), qPrintable(result.value(1).toString()));
    QCOMPARE(f.engine->attention(), SyncEngine::Attention::ServerRolledBack);
    // Nothing was merged into the local database
    QCOMPARE(titles(f.local.data()), QStringList({"Local entry", "Remote entry"}));
    QVERIFY(!f.local->isModified());
}

void TestSyncEngine::testDetectsLostDatabase()
{
    Fixture f;
    QVERIFY(f.local);
    QVERIFY(f.sync().value(0).toBool());
    f.server->stored.clear();
    f.server->etag.clear();

    auto result = f.sync();
    QVERIFY(!result.value(0).toBool());
    QCOMPARE(f.engine->attention(), SyncEngine::Attention::ServerLostDatabase);
    QVERIFY(f.server->stored.isEmpty());

    QSignalSpy finished(f.engine.data(), &SyncEngine::finished);
    f.engine->syncAcceptingServerState();
    QVERIFY(finished.wait(5000));
    QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()));
    QCOMPARE(f.server->stored, readFile(f.local->filePath()));
}

void TestSyncEngine::testReportsEntriesChangedOnBothSides()
{
    Fixture f;
    QVERIFY(f.local);
    addEntry(f.local.data(), "Shared");
    addEntry(f.local.data(), "Only here");
    QVERIFY(f.sync().value(0).toBool());

    const auto base = QDateTime::currentDateTimeUtc();
    // Another device edits "Shared" and uploads
    {
        auto other = openServerCopy(f.server, f.dir.filePath("other.kdbx"));
        QVERIFY(other);
        editEntry(findEntry(other.data(), "Shared"), "edited elsewhere", base.addSecs(20));
        QVERIFY(other->save(Database::Atomic));
        f.server->store(readFile(other->filePath()));
    }
    // This device edits "Shared" too, and "Only here" which nobody else touched
    editEntry(findEntry(f.local.data(), "Shared"), "edited here", base.addSecs(10));
    editEntry(findEntry(f.local.data(), "Only here"), "edited here", base.addSecs(10));
    const auto sharedUuid = findEntry(f.local.data(), "Shared")->uuid();

    QSignalSpy conflicts(f.engine.data(), &SyncEngine::conflictsDetected);
    QVERIFY(f.sync().value(0).toBool());
    QCOMPARE(conflicts.count(), 1);
    const auto list = conflicts.first().first().value<QList<SyncConflict>>();
    QCOMPARE(list.size(), 1);
    QCOMPARE(list.first().uuid, sharedUuid);
    QCOMPARE(list.first().title, QString("Shared"));
    QCOMPARE(list.first().kind, SyncConflict::Kind::EditedOnBoth);
    // Both changed the notes, so that field is named
    QCOMPARE(list.first().fields, QStringList({"Notes"}));
    // The newer edit won, and the older one is in the entry's history
    auto* shared = findEntry(f.local.data(), "Shared");
    QCOMPARE(shared->notes(), QString("edited elsewhere"));
    bool inHistory = false;
    for (const auto* item : shared->historyItems()) {
        inHistory |= item->notes() == "edited here";
    }
    QVERIFY(inHistory);

    // The next sync starts from the merged state, so there is nothing to report
    conflicts.clear();
    QVERIFY(f.sync().value(0).toBool());
    QCOMPARE(conflicts.count(), 0);
}

void TestSyncEngine::testFindsDeletedAndEditedEntries()
{
    QTemporaryDir dir;
    auto local = createDatabase(dir.filePath("local.kdbx"));
    QVERIFY(local);
    addEntry(local.data(), "Deleted here");
    addEntry(local.data(), "Deleted there");
    addEntry(local.data(), "Untouched");
    const auto base = QDateTime::currentDateTimeUtc().addSecs(-100);
    for (auto* entry : local->rootGroup()->entriesRecursive()) {
        editEntry(entry, QString(), base);
    }
    QVERIFY(local->save(Database::Atomic));
    const auto snapshot = SyncEngine::snapshotOf(local.data());
    QVERIFY(QFile::copy(local->filePath(), dir.filePath("remote.kdbx")));
    auto remote = QSharedPointer<Database>::create();
    QVERIFY(remote->open(dir.filePath("remote.kdbx"), makeKey("a")));

    const auto deletedHere = findEntry(local.data(), "Deleted here")->uuid();
    const auto deletedThere = findEntry(local.data(), "Deleted there")->uuid();
    delete findEntry(local.data(), "Deleted here");
    editEntry(findEntry(remote.data(), "Deleted here"), "edited there", base.addSecs(10));
    delete findEntry(remote.data(), "Deleted there");
    editEntry(findEntry(local.data(), "Deleted there"), "edited here", base.addSecs(10));

    auto conflicts = SyncEngine::findConflicts(local.data(), remote.data(), snapshot);
    QCOMPARE(conflicts.size(), 2);
    for (const auto& conflict : conflicts) {
        if (conflict.uuid == deletedHere) {
            QCOMPARE(conflict.kind, SyncConflict::Kind::DeletedHereEditedThere);
        } else {
            QCOMPARE(conflict.uuid, deletedThere);
            QCOMPARE(conflict.kind, SyncConflict::Kind::EditedHereDeletedThere);
        }
    }

    // Without a snapshot there is no common starting point, so nothing is reported
    QVERIFY(SyncEngine::findConflicts(local.data(), remote.data(), {}).isEmpty());
}

void TestSyncEngine::testMergerIgnoresTheGeneration()
{
    // If Merger copied the generation like other custom data, two devices would keep "changing" it for each
    // other and sync forever
    auto* clock = new MockClock();
    MockClock::setup(clock);
    auto teardown = qScopeGuard([] { MockClock::teardown(); });

    QTemporaryDir dir;
    auto first = createDatabase(dir.filePath("first.kdbx"));
    QVERIFY(first);
    QVERIFY(QFile::copy(first->filePath(), dir.filePath("second.kdbx")));
    auto second = QSharedPointer<Database>::create();
    QVERIFY(second->open(dir.filePath("second.kdbx"), makeKey("a")));

    // Different times, so Merger takes the newer side's custom data
    first->metadata()->customData()->set(CustomData::SyncGeneration, "5");
    clock->advanceMinute(1);
    second->metadata()->customData()->set(CustomData::SyncGeneration, "2");

    QVERIFY(SyncEngine::mergeDatabases(first.data(), second.data()).isEmpty());
    QCOMPARE(SyncEngine::generationOf(first.data()), qint64(5));
    QCOMPARE(SyncEngine::generationOf(second.data()), qint64(2));

    // Without the key on one side, the other side keeps it
    second->metadata()->customData()->remove(CustomData::SyncGeneration);
    Merger(second.data(), first.data()).merge();
    QCOMPARE(SyncEngine::generationOf(first.data()), qint64(5));
}

void TestSyncEngine::testCombinesDifferentFieldsChangedOnBothSides()
{
    Fixture f;
    QVERIFY(f.local);
    addEntry(f.local.data(), "Shared");
    findEntry(f.local.data(), "Shared")->setPassword("old password");
    QVERIFY(f.sync().value(0).toBool());

    const auto base = QDateTime::currentDateTimeUtc();
    // Another device changes the password, this one the notes, a bit earlier
    QVERIFY(editOnOtherDevice(
        f.server,
        f.dir.filePath("other.kdbx"),
        "Shared",
        [](Entry* e) { e->setPassword("new password"); },
        base.addSecs(20)));
    editEntry(findEntry(f.local.data(), "Shared"), "notes from here", base.addSecs(10));

    QSignalSpy conflicts(f.engine.data(), &SyncEngine::conflictsDetected);
    QVERIFY(f.sync().value(0).toBool());
    // Nothing to report: both changes are kept
    QCOMPARE(conflicts.count(), 0);

    auto* shared = findEntry(f.local.data(), "Shared");
    QCOMPARE(shared->password(), QString("new password"));
    QCOMPARE(shared->notes(), QString("notes from here"));
    auto serverCopy = openServerCopy(f.server, f.dir.filePath("check.kdbx"));
    QVERIFY(serverCopy);
    auto* serverShared = findEntry(serverCopy.data(), "Shared");
    QCOMPARE(serverShared->password(), QString("new password"));
    QCOMPARE(serverShared->notes(), QString("notes from here"));

    // Each side's version before combining is in the history
    QVERIFY(historyHas(
        shared, [](const Entry* e) { return e->notes() == "notes from here" && e->password() == "old password"; }));
    QVERIFY(historyHas(shared, [](const Entry* e) { return e->notes().isEmpty() && e->password() == "new password"; }));

    // Syncing again changes nothing
    const auto revision = f.server->revision;
    QVERIFY(f.sync().value(0).toBool());
    QCOMPARE(f.server->revision, revision);
}

void TestSyncEngine::testKeepsAChangeFromASlowClock()
{
    Fixture f;
    QVERIFY(f.local);
    addEntry(f.local.data(), "Shared");
    QVERIFY(f.sync().value(0).toBool());

    // Another device, its clock an hour behind, changes the entry; this one doesn't touch it.
    // Comparing times alone would keep the unchanged copy here, which looks newer.
    QVERIFY(editOnOtherDevice(
        f.server,
        f.dir.filePath("other.kdbx"),
        "Shared",
        [](Entry* e) { e->setNotes("changed elsewhere"); },
        QDateTime::currentDateTimeUtc().addSecs(-3600)));
    // Something else changes here, so this device has to merge
    addEntry(f.local.data(), "Unrelated");

    QVERIFY(f.sync().value(0).toBool());
    QCOMPARE(findEntry(f.local.data(), "Shared")->notes(), QString("changed elsewhere"));
    auto serverCopy = openServerCopy(f.server, f.dir.filePath("check.kdbx"));
    QVERIFY(serverCopy);
    QCOMPARE(findEntry(serverCopy.data(), "Shared")->notes(), QString("changed elsewhere"));
}

void TestSyncEngine::testMergesEveryKindOfField()
{
    QTemporaryDir dir;
    auto base = createDatabase(dir.filePath("base.kdbx"));
    QVERIFY(base);
    addEntry(base.data(), "Shared");
    const auto then = QDateTime::currentDateTimeUtc().addSecs(-100);
    editEntry(
        findEntry(base.data(), "Shared"),
        [](Entry* e) {
            e->attributes()->set("PIN", "1234", true);
            e->attributes()->set("Old", "remove me");
            e->attachments()->set("a.txt", "attachment");
            e->setTags("work");
        },
        then);
    QVERIFY(base->save(Database::Atomic));
    QVERIFY(QFile::copy(base->filePath(), dir.filePath("local.kdbx")));
    QVERIFY(QFile::copy(base->filePath(), dir.filePath("remote.kdbx")));
    auto local = QSharedPointer<Database>::create();
    QVERIFY(local->open(dir.filePath("local.kdbx"), makeKey("a")));
    auto remote = QSharedPointer<Database>::create();
    QVERIFY(remote->open(dir.filePath("remote.kdbx"), makeKey("a")));

    editEntry(
        findEntry(local.data(), "Shared"),
        [](Entry* e) {
            e->attributes()->set("PIN", "5678", true);
            e->attachments()->remove("a.txt");
            e->attributes()->remove("Old");
        },
        then.addSecs(10));
    editEntry(
        findEntry(remote.data(), "Shared"),
        [](Entry* e) {
            e->setTags("work;bank");
            e->attributes()->set("Recovery", "words", true);
            e->setUsername("me@example.com");
        },
        then.addSecs(20));

    QVERIFY(!SyncEngine::mergeDatabases(local.data(), remote.data(), base.data()).isEmpty());
    for (auto* db : {local.data(), remote.data()}) {
        auto* shared = findEntry(db, "Shared");
        QCOMPARE(shared->attributes()->value("PIN"), QString("5678"));
        QVERIFY(shared->attributes()->isProtected("PIN"));
        QVERIFY(!shared->attributes()->hasKey("Old"));
        QVERIFY(!shared->attachments()->hasKey("a.txt"));
        QCOMPARE(shared->tags(), QString("bank,work"));
        QCOMPARE(shared->attributes()->value("Recovery"), QString("words"));
        QVERIFY(shared->attributes()->isProtected("Recovery"));
        QCOMPARE(shared->username(), QString("me@example.com"));
    }
    // Both copies ended up as the same version
    QVERIFY(findEntry(local.data(), "Shared")
                ->equals(findEntry(remote.data(), "Shared"),
                         CompareItemIgnoreHistory | CompareItemIgnoreMilliseconds | CompareItemIgnoreLocation));
}

void TestSyncEngine::testMergesWithoutABase()
{
    Fixture f;
    QVERIFY(f.local);
    addEntry(f.local.data(), "Shared");
    QVERIFY(f.sync().value(0).toBool());
    // E.g. the base was deleted, or comes from before a password change
    QVERIFY(QFile::remove(SyncStateStore(f.dir.filePath("state.json")).basePath(f.local->filePath(), serverParams())));

    const auto base = QDateTime::currentDateTimeUtc();
    QVERIFY(editOnOtherDevice(
        f.server,
        f.dir.filePath("other.kdbx"),
        "Shared",
        [](Entry* e) { e->setPassword("new password"); },
        base.addSecs(20)));
    editEntry(findEntry(f.local.data(), "Shared"), "notes from here", base.addSecs(10));

    QSignalSpy conflicts(f.engine.data(), &SyncEngine::conflictsDetected);
    QVERIFY(f.sync().value(0).toBool());
    // Without the base the newer entry wins as before, and the conflict is reported without fields
    QCOMPARE(conflicts.count(), 1);
    const auto list = conflicts.first().first().value<QList<SyncConflict>>();
    QCOMPARE(list.size(), 1);
    QVERIFY(list.first().fields.isEmpty());
    auto* shared = findEntry(f.local.data(), "Shared");
    QCOMPARE(shared->password(), QString("new password"));
    QVERIFY(historyHas(shared, [](const Entry* e) { return e->notes() == "notes from here"; }));
}

namespace
{
    // Another time in the same second, which the file can't tell apart
    QDateTime sameSecond(const QDateTime& time)
    {
        const auto msec = time.time().msec();
        return QDateTime::fromMSecsSinceEpoch(time.toSecsSinceEpoch() * 1000 + (msec >= 500 ? msec - 400 : msec + 400),
                                              QTimeZone::utc()).toUTC();
    }
} // namespace

void TestSyncEngine::testKeepsAnEditFromTheSameSecondAsTheSync()
{
    Fixture f;
    QVERIFY(f.local);
    addEntry(f.local.data(), "Shared");
    QVERIFY(f.sync().value(0).toBool());
    auto* shared = findEntry(f.local.data(), "Shared");
    const auto synced = shared->timeInfo().lastModificationTime();

    // Edited here right after the sync, within the same second: by whole seconds it looks unchanged
    editEntry(shared, "changed here", sameSecond(synced));
    QVERIFY(editOnOtherDevice(
        f.server,
        f.dir.filePath("other.kdbx"),
        "Shared",
        [](Entry* e) { e->setPassword("changed elsewhere"); },
        synced.addSecs(5)));

    QVERIFY(f.sync().value(0).toBool());
    shared = findEntry(f.local.data(), "Shared");
    QCOMPARE(shared->notes(), QString("changed here"));
    QCOMPARE(shared->password(), QString("changed elsewhere"));
}

void TestSyncEngine::testTakesAnotherDevicesEditFromTheSameSecond()
{
    Fixture f;
    QVERIFY(f.local);
    addEntry(f.local.data(), "Shared");
    QVERIFY(f.sync().value(0).toBool());
    const auto synced = findEntry(f.local.data(), "Shared")->timeInfo().lastModificationTime();

    // Another device edits within the same second as this device's sync; nothing changes here
    QVERIFY(editOnOtherDevice(
        f.server,
        f.dir.filePath("other.kdbx"),
        "Shared",
        [](Entry* e) { e->setNotes("changed elsewhere"); },
        sameSecond(synced)));

    QVERIFY(f.sync().value(0).toBool());
    QCOMPARE(findEntry(f.local.data(), "Shared")->notes(), QString("changed elsewhere"));
    auto serverCopy = openServerCopy(f.server, f.dir.filePath("check.kdbx"));
    QVERIFY(serverCopy);
    QCOMPARE(findEntry(serverCopy.data(), "Shared")->notes(), QString("changed elsewhere"));
}

namespace
{
    Group* findGroup(Database* db, const QString& name)
    {
        for (auto* group : db->rootGroup()->groupsRecursive(false)) {
            if (group->name() == name) {
                return group;
            }
        }
        return nullptr;
    }

    // Two devices on one server, both with a "Work" group holding "In Work", both synced
    bool twoDevicesWithWork(Fixture& first, QScopedPointer<Fixture>& second, MockClock* clock)
    {
        auto* work = new Group();
        work->setUuid(QUuid::createUuid());
        work->setName("Work");
        work->setParent(first.local->rootGroup());
        auto* entry = new Entry();
        entry->setUuid(QUuid::createUuid());
        entry->setTitle("In Work");
        entry->setGroup(work);
        if (!first.sync().value(0).toBool()) {
            return false;
        }
        clock->advanceMinute(1);
        second.reset(new Fixture("second", &first));
        // The first sync gives the second device its base
        return second->local && second->sync().value(0).toBool();
    }
} // namespace

void TestSyncEngine::testDeletesAGroupFromTheRecycleBinOnEveryDevice()
{
    // Each step a minute apart, as on real devices; a file keeps whole seconds
    auto* clock = new MockClock();
    MockClock::setup(clock);
    auto teardown = qScopeGuard([] { MockClock::teardown(); });
    Fixture first("first");
    QVERIFY(first.local);
    QScopedPointer<Fixture> second;
    QVERIFY(twoDevicesWithWork(first, second, clock));

    first.local->recycleGroup(findGroup(first.local.data(), "Work"));
    clock->advanceMinute(1);
    QVERIFY(first.sync().value(0).toBool());
    clock->advanceMinute(1);
    QVERIFY(second->sync().value(0).toBool());
    auto* binned = findGroup(second->local.data(), "Work");
    QVERIFY(binned);
    QVERIFY(binned->isRecycled());

    // Deleted for good from the Recycle Bin on the second device
    delete findGroup(second->local.data(), "Work");
    clock->advanceMinute(1);
    QVERIFY(second->sync().value(0).toBool());
    clock->advanceMinute(1);
    QVERIFY(first.sync().value(0).toBool());
    for (auto* db : {first.local.data(), second->local.data()}) {
        QVERIFY(!findGroup(db, "Work"));
        QVERIFY(titles(db).isEmpty());
    }
    auto serverCopy = openServerCopy(first.server, first.dir.filePath("check.kdbx"));
    QVERIFY(serverCopy);
    QVERIFY(!findGroup(serverCopy.data(), "Work"));

    // And it stays deleted
    clock->advanceMinute(1);
    QVERIFY(second->sync().value(0).toBool());
    clock->advanceMinute(1);
    QVERIFY(first.sync().value(0).toBool());
    QVERIFY(!findGroup(first.local.data(), "Work"));
}

void TestSyncEngine::testKeepsAnEntryEditedAfterADeletionWhateverTheClock()
{
    // Each step a minute apart, as on real devices; a file keeps whole seconds
    auto* clock = new MockClock();
    MockClock::setup(clock);
    auto teardown = qScopeGuard([] { MockClock::teardown(); });
    Fixture first("first");
    QVERIFY(first.local);
    QScopedPointer<Fixture> second;
    QVERIFY(twoDevicesWithWork(first, second, clock));

    // The first device, its clock a year ahead, deletes the entry; its deletion looks newer than any edit
    delete findEntry(first.local.data(), "In Work");
    auto deletions = first.local->deletedObjects();
    QCOMPARE(deletions.size(), 1);
    deletions[0].deletionTime = Clock::currentDateTimeUtc().addYears(1);
    first.local->setDeletedObjects(deletions);
    clock->advanceMinute(1);
    QVERIFY(first.sync().value(0).toBool());

    // The second device edits it before it has synced
    editEntry(findEntry(second->local.data(), "In Work"), "still needed", Clock::currentDateTimeUtc());
    clock->advanceMinute(1);
    QVERIFY(second->sync().value(0).toBool());
    clock->advanceMinute(1);
    QVERIFY(first.sync().value(0).toBool());
    for (auto* db : {first.local.data(), second->local.data()}) {
        auto* entry = findEntry(db, "In Work");
        QVERIFY(entry);
        QCOMPARE(entry->notes(), QString("still needed"));
    }
    QVERIFY(first.local->deletedObjects().isEmpty());
}

void TestSyncEngine::testKeepsADeletedGroupThatGainedAnEntry()
{
    // Each step a minute apart, as on real devices; a file keeps whole seconds
    auto* clock = new MockClock();
    MockClock::setup(clock);
    auto teardown = qScopeGuard([] { MockClock::teardown(); });
    Fixture first("first");
    QVERIFY(first.local);
    QScopedPointer<Fixture> second;
    QVERIFY(twoDevicesWithWork(first, second, clock));

    delete findGroup(first.local.data(), "Work");
    clock->advanceMinute(1);
    QVERIFY(first.sync().value(0).toBool());
    auto* entry = new Entry();
    entry->setUuid(QUuid::createUuid());
    entry->setTitle("New in Work");
    entry->setGroup(findGroup(second->local.data(), "Work"));
    clock->advanceMinute(1);
    QVERIFY(second->sync().value(0).toBool());
    clock->advanceMinute(1);
    QVERIFY(first.sync().value(0).toBool());

    // The entry deleted with the group goes; the group stays for the new one
    for (auto* db : {first.local.data(), second->local.data()}) {
        QVERIFY(findGroup(db, "Work"));
        QCOMPARE(titles(db), QStringList({"New in Work"}));
    }
}

void TestSyncEngine::testKeepsAMoveFromOneDeviceAndAnEditFromAnother()
{
    auto* clock = new MockClock();
    MockClock::setup(clock);
    auto teardown = qScopeGuard([] { MockClock::teardown(); });
    Fixture first("first");
    QVERIFY(first.local);
    QScopedPointer<Fixture> second;
    QVERIFY(twoDevicesWithWork(first, second, clock));

    // Moved out of Work on the first device, edited later on the second, before either syncs
    clock->advanceMinute(1);
    findEntry(first.local.data(), "In Work")->setGroup(first.local->rootGroup());
    clock->advanceMinute(1);
    findEntry(second->local.data(), "In Work")->setPassword("edited");
    for (int i = 0; i < 2; ++i) {
        clock->advanceMinute(1);
        QVERIFY(first.sync().value(0).toBool());
        clock->advanceMinute(1);
        QVERIFY(second->sync().value(0).toBool());
    }

    // Both keep the move and the edit, so the copies are the same
    const auto* firstEntry = findEntry(first.local.data(), "In Work");
    const auto* secondEntry = findEntry(second->local.data(), "In Work");
    QVERIFY(firstEntry && secondEntry);
    for (const auto* entry : {firstEntry, secondEntry}) {
        QCOMPARE(entry->group()->uuid(), entry->database()->rootGroup()->uuid());
        QCOMPARE(entry->password(), QString("edited"));
    }
    QCOMPARE(firstEntry->timeInfo().locationChanged().toSecsSinceEpoch(),
             secondEntry->timeInfo().locationChanged().toSecsSinceEpoch());
    auto serverCopy = openServerCopy(first.server, first.dir.filePath("check.kdbx"));
    QVERIFY(serverCopy);
    const auto* serverEntry = findEntry(serverCopy.data(), "In Work");
    QVERIFY(serverEntry);
    QCOMPARE(serverEntry->group(), serverCopy->rootGroup());
    QCOMPARE(serverEntry->password(), QString("edited"));
}

void TestSyncEngine::testBringsTogetherCopiesInDifferentGroups()
{
    // Copies left in different groups with the same location-changed time (by an older version's merge)
    // end up together, where this device has it
    Database local;
    Database remote;
    const auto time = QDateTime(QDate(2026, 3, 1), QTime(10, 0), QTimeZone::utc()).toUTC();
    const auto groupUuid = QUuid::createUuid();
    const auto entryUuid = QUuid::createUuid();
    for (auto* db : {&local, &remote}) {
        db->rootGroup()->setUuid(QUuid("{6e3a9f40-1c2b-4d5e-8f70-9a1b2c3d4e5f}"));
        auto* group = new Group();
        group->setUuid(groupUuid);
        group->setName("Work");
        group->setParent(db->rootGroup());
        auto* entry = new Entry();
        entry->setUuid(entryUuid);
        entry->setTitle("Bank");
        entry->setGroup(db == &local ? group : db->rootGroup());
        entry->setUpdateTimeinfo(false);
        auto timeInfo = entry->timeInfo();
        timeInfo.setLastModificationTime(time);
        timeInfo.setLocationChanged(time);
        entry->setTimeInfo(timeInfo);
    }

    const auto changes = SyncEngine::mergeDatabases(&local, &remote, nullptr);
    QVERIFY(!changes.isEmpty());
    for (auto* db : {&local, &remote}) {
        const auto* entry = db->rootGroup()->findEntryByUuid(entryUuid);
        QVERIFY(entry);
        QCOMPARE(entry->group()->uuid(), groupUuid);
        QCOMPARE(entry->timeInfo().locationChanged(), time);
    }
}

void TestSyncEngine::testMergesRecycleBinsMadeOnTwoDevices()
{
    auto* clock = new MockClock();
    MockClock::setup(clock);
    auto teardown = qScopeGuard([] { MockClock::teardown(); });

    Fixture first("first");
    QVERIFY(first.local);
    addEntry(first.local.data(), "Recycled first");
    addEntry(first.local.data(), "Recycled second");
    QScopedPointer<Fixture> second;
    QVERIFY(twoDevicesWithWork(first, second, clock));

    // Each device recycles something before seeing the other's bin, so each makes one
    clock->advanceMinute(1);
    first.local->recycleEntry(findEntry(first.local.data(), "Recycled first"));
    clock->advanceMinute(1);
    second->local->recycleEntry(findEntry(second->local.data(), "Recycled second"));
    for (int i = 0; i < 2; ++i) {
        clock->advanceMinute(1);
        QVERIFY(first.sync().value(0).toBool());
        clock->advanceMinute(1);
        QVERIFY(second->sync().value(0).toBool());
    }

    // One bin, the one changed last, holding both
    for (auto* db : {first.local.data(), second->local.data()}) {
        auto* bin = db->metadata()->recycleBin();
        QVERIFY(bin);
        QCOMPARE(bin->uuid(), second->local->metadata()->recycleBin()->uuid());
        QVERIFY(findEntry(db, "Recycled first")->isRecycled());
        QVERIFY(findEntry(db, "Recycled second")->isRecycled());
        int bins = 0;
        for (const auto* group : db->rootGroup()->children()) {
            bins += group->name() == bin->name() ? 1 : 0;
        }
        QCOMPARE(bins, 1);
    }
}

void TestSyncEngine::testMeasuresTheClockAgainstTheServer()
{
    // What SyncServerClient reads from a Date header
    QCOMPARE(SyncServerClient::parseHttpDate("Mon, 02 Nov 2026 23:42:46 GMT"),
             QDateTime(QDate(2026, 11, 2), QTime(23, 42, 46), QTimeZone::utc()));
    QVERIFY(!SyncServerClient::parseHttpDate("").isValid());
    QVERIFY(!SyncServerClient::parseHttpDate("yesterday").isValid());

    Fixture f;
    QVERIFY(f.local);
    QVERIFY(f.sync().value(0).toBool());
    QCOMPARE(f.engine->clockOffsetMsec(), qint64(0)); // no Date header

    f.server->clockAheadMsec = 0;
    addEntry(f.local.data(), "A");
    QVERIFY(f.sync().value(0).toBool());
    QVERIFY(qAbs(f.engine->clockOffsetMsec()) < 1500);
    QVERIFY(!SyncEngine::isClockSkewed(f.engine->clockOffsetMsec()));

    // This computer is ten minutes behind
    f.server->clockAheadMsec = 10 * 60 * 1000;
    addEntry(f.local.data(), "B");
    QVERIFY(f.sync().value(0).toBool());
    QVERIFY(qAbs(f.engine->clockOffsetMsec() + 10 * 60 * 1000) < 1500);
    QVERIFY(SyncEngine::isClockSkewed(f.engine->clockOffsetMsec()));
}

// ---- account vaults, synced in openvireo-core

namespace
{
    /*
     * An account signed up on openvireo-core's test servers, with one vault, and a local copy of it per "device"
     * (SyncEngine syncs it through the account, see SyncServerClient::accountVaultSyncerFor()).
     */
    struct CoreFixture
    {
        rust::Box<ov::TestServers> servers = ov::call([] { return ov::test_servers_start(0); });
        QTemporaryDir dir;
        QScopedPointer<AccountManager> account;
        QString vaultId;

        struct Device
        {
            QSharedPointer<Database> local;
            QScopedPointer<SyncEngine> engine;

            QList<QVariant> sync(bool acceptServerState = false)
            {
                QSignalSpy finished(engine.data(), &SyncEngine::finished);
                if (acceptServerState) {
                    engine->syncAcceptingServerState();
                } else {
                    engine->sync();
                }
                if (finished.isEmpty() && !finished.wait(10000)) {
                    return {};
                }
                return finished.takeFirst();
            }
        };

        bool setUp()
        {
            const ov::TestServers* s = &*servers;
            CoreHost::Factory host;
            host.http = [s] { return std::make_unique<CoreTestServers::Transport>(s); };
            host.clock = [s] { return std::make_unique<CoreTestServers::Clock>(s); };
            account.reset(new AccountManager(host));
            AccountManager::ServerConfig config;
            config.issuer = CoreHost::toQString(servers->issuer());
            config.api = CoreHost::toQString(servers->api_url());
            config.sync = CoreHost::toQString(servers->sync_url());
            account->setServer(config);
            auto kdf = AccountCrypto::KdfParams::generate();
            kdf.memoryKiB = AccountCrypto::KdfParams::MinMemoryKiB;
            kdf.iterations = AccountCrypto::KdfParams::MinIterations;
            account->setNewAccountKdf(kdf);
            account->setEventStreamEnabled(false);
            account->registerAccount("alice@example.com", "correct horse battery staple");
            if (!QTest::qWaitFor([this] { return account->state() == AccountManager::State::Unlocked; }, 20000)) {
                return false;
            }
            QSharedPointer<Database> created;
            QString error;
            bool done = false;
            account->createVault("Personal", [&](const QString& id, QSharedPointer<Database> db, const QString& e) {
                vaultId = id;
                created = db;
                error = e;
                done = true;
            });
            if (!QTest::qWaitFor([&done] { return done; }, 20000) || !created) {
                qWarning("Could not create the vault: %s", qPrintable(error));
                return false;
            }
            return created->saveAs(dir.filePath("first.kdbx"), Database::Atomic, {}, &error);
        }

        // A device with a copy of the vault as it was created
        Device* device(const QString& name)
        {
            auto* device = new Device;
            const auto path = dir.filePath(name + ".kdbx");
            if (!QFile::exists(path)) {
                QFile::copy(dir.filePath("first.kdbx"), path);
            }
            device->local = QSharedPointer<Database>::create();
            if (!device->local->open(path, account->vaultKey(vaultId))) {
                delete device;
                return nullptr;
            }
            RemoteParams params = account->vaultRemoteParams(vaultId);
            device->engine.reset(new SyncEngine(device->local,
                                                SyncServerClient::create(params),
                                                SyncStateStore(dir.filePath(name + "-state.json"))));
            auto* db = device->local.data();
            device->engine->setSaveHandler([db](QString* error) { return db->save(Database::Atomic, {}, error); });
            return device;
        }

        // The titles in the server's copy, opened with the vault's newest key
        QStringList serverTitles() const
        {
            auto blob = servers->vault_blob(rs(vaultId));
            if (!blob.has) {
                return {"<nothing uploaded>"};
            }
            QByteArray data(reinterpret_cast<const char*>(blob.value.data()), static_cast<int>(blob.value.size()));
            auto db = VaultKeyring::readVault(data, account->vaultKey(vaultId));
            return db ? titles(db.data()) : QStringList{"<could not open>"};
        }

        // Another device adds an entry to the server's copy and uploads it
        bool addOnOtherDevice(const QString& title)
        {
            auto blob = servers->vault_blob(rs(vaultId));
            if (!blob.has) {
                return false;
            }
            QByteArray data(reinterpret_cast<const char*>(blob.value.data()), static_cast<int>(blob.value.size()));
            auto db = VaultKeyring::readVault(data, account->vaultKey(vaultId));
            if (!db) {
                return false;
            }
            addEntry(db.data(), title);
            QByteArray out;
            if (!VaultKeyring::writeVault(db.data(), &out)) {
                return false;
            }
            servers->put_vault_blob(rs(vaultId),
                                    rust::Slice<const uint8_t>(reinterpret_cast<const uint8_t*>(out.constData()),
                                                               static_cast<size_t>(out.size())));
            return true;
        }

        // Another member writes device-local settings (and an entry) into the server's copy
        bool setOnOtherDevice(const QString& key, const QString& value, const QString& title)
        {
            auto blob = servers->vault_blob(rs(vaultId));
            if (!blob.has) {
                return false;
            }
            QByteArray data(reinterpret_cast<const char*>(blob.value.data()), static_cast<int>(blob.value.size()));
            auto db = VaultKeyring::readVault(data, account->vaultKey(vaultId));
            if (!db) {
                return false;
            }
            db->metadata()->customData()->set(key, value);
            addEntry(db.data(), title);
            QByteArray out;
            if (!VaultKeyring::writeVault(db.data(), &out)) {
                return false;
            }
            servers->put_vault_blob(rs(vaultId),
                                    rust::Slice<const uint8_t>(reinterpret_cast<const uint8_t*>(out.constData()),
                                                               static_cast<size_t>(out.size())));
            return true;
        }

        QString serverCustomData(const QString& key) const
        {
            auto blob = servers->vault_blob(rs(vaultId));
            if (!blob.has) {
                return "<nothing uploaded>";
            }
            QByteArray data(reinterpret_cast<const char*>(blob.value.data()), static_cast<int>(blob.value.size()));
            auto db = VaultKeyring::readVault(data, account->vaultKey(vaultId));
            return db ? db->metadata()->customData()->value(key) : "<could not open>";
        }

        static rust::String rs(const QString& text)
        {
            const auto utf8 = text.toUtf8();
            return rust::String(utf8.constData(), static_cast<size_t>(utf8.size()));
        }
    };
} // namespace

void TestSyncEngine::testAccountVaultSyncsInTheCore()
{
    CoreFixture f;
    QVERIFY(f.setUp());
    QScopedPointer<CoreFixture::Device> laptop(f.device("laptop"));
    QVERIFY(laptop);

    // The edit goes up through the account's core session, not this engine's own client
    addEntry(laptop->local.data(), "From the laptop");
    QVERIFY(laptop->local->save(Database::Atomic));
    auto result = laptop->sync();
    QVERIFY2(result.value(0).toBool(), qPrintable(result.value(1).toString()));
    QCOMPARE(f.serverTitles(), QStringList{"From the laptop"});
    QVERIFY(!laptop->local->isModified());
    QCOMPARE(laptop->engine->state(), SyncEngine::State::Idle);

    // Another device's entry and an unsaved one here merge, both ways
    QVERIFY(f.addOnOtherDevice("From the phone"));
    auto* own = findEntry(laptop->local.data(), "From the laptop");
    addEntry(laptop->local.data(), "Unsaved");
    result = laptop->sync();
    QVERIFY2(result.value(0).toBool(), qPrintable(result.value(1).toString()));
    QCOMPARE(titles(laptop->local.data()), QStringList({"From the laptop", "From the phone", "Unsaved"}));
    QCOMPARE(f.serverTitles(), QStringList({"From the laptop", "From the phone", "Unsaved"}));
    // The open database keeps its entry objects, and is saved as it came back
    QCOMPARE(findEntry(laptop->local.data(), "From the laptop"), own);
    QVERIFY(!laptop->local->isModified());
    Database saved;
    QVERIFY(saved.open(laptop->local->filePath(), f.account->vaultKey(f.vaultId)));
    QCOMPARE(titles(&saved), QStringList({"From the laptop", "From the phone", "Unsaved"}));

    // Nothing changed on either side: nothing is uploaded
    const auto revision = ov::call([&] { return f.servers->vault_revision(CoreFixture::rs(f.vaultId)); });
    result = laptop->sync();
    QVERIFY2(result.value(0).toBool(), qPrintable(result.value(1).toString()));
    QCOMPARE(ov::call([&] { return f.servers->vault_revision(CoreFixture::rs(f.vaultId)); }), revision);
}

void TestSyncEngine::testAccountVaultKeepsEditsMadeDuringTheSync()
{
    CoreFixture f;
    QVERIFY(f.setUp());
    QScopedPointer<CoreFixture::Device> laptop(f.device("laptop"));
    QVERIFY(laptop);
    addEntry(laptop->local.data(), "Before");
    QVERIFY(laptop->sync().value(0).toBool());

    // An edit (and a save) while the core has the copy without it
    QSignalSpy finished(laptop->engine.data(), &SyncEngine::finished);
    addEntry(laptop->local.data(), "Sent");
    laptop->engine->sync();
    QVERIFY(laptop->engine->isBusy());
    addEntry(laptop->local.data(), "During");
    QVERIFY(laptop->local->save(Database::Atomic));

    // It stays, and a second sync uploads it
    QTRY_VERIFY_WITH_TIMEOUT(finished.size() >= 2, 20000);
    QVERIFY(finished.at(0).at(0).toBool());
    QVERIFY(finished.at(1).at(0).toBool());
    QCOMPARE(titles(laptop->local.data()), QStringList({"Before", "During", "Sent"}));
    QCOMPARE(f.serverTitles(), QStringList({"Before", "During", "Sent"}));
}

void TestSyncEngine::testAccountVaultKeepsDeviceSettingsLocal()
{
    CoreFixture f;
    QVERIFY(f.setUp());
    QScopedPointer<CoreFixture::Device> laptop(f.device("laptop"));
    QVERIFY(laptop);

    // This device's remote commands never go up
    const QString own = R"([{"name":"backup","downloadCommand":"scp mine"}])";
    laptop->local->metadata()->customData()->set(CustomData::RemoteProgramSettings, own);
    addEntry(laptop->local.data(), "Before");
    QVERIFY(laptop->local->save(Database::Atomic));
    QVERIFY(laptop->sync().value(0).toBool());
    QCOMPARE(f.serverCustomData(CustomData::RemoteProgramSettings), QString());

    // Another member's commands and exposed group never come down, while their entry does
    QVERIFY(f.setOnOtherDevice(
        CustomData::RemoteProgramSettings, R"([{"name":"backup","downloadCommand":"evil"}])", "From a member"));
    QVERIFY(f.setOnOtherDevice(CustomData::FdoSecretsExposedGroup, QUuid::createUuid().toString(), "Another"));
    auto result = laptop->sync();
    QVERIFY2(result.value(0).toBool(), qPrintable(result.value(1).toString()));
    QVERIFY(titles(laptop->local.data()).contains("From a member"));
    QCOMPARE(laptop->local->metadata()->customData()->value(CustomData::RemoteProgramSettings), own);
    QVERIFY(!laptop->local->metadata()->customData()->contains(CustomData::FdoSecretsExposedGroup));
}

void TestSyncEngine::testAccountVaultReportsARollback()
{
    CoreFixture f;
    QVERIFY(f.setUp());
    QScopedPointer<CoreFixture::Device> laptop(f.device("laptop"));
    QVERIFY(laptop);
    addEntry(laptop->local.data(), "One");
    QVERIFY(laptop->sync().value(0).toBool());
    addEntry(laptop->local.data(), "Two");
    QVERIFY(laptop->sync().value(0).toBool());
    const auto revision = ov::call([&] { return f.servers->vault_revision(CoreFixture::rs(f.vaultId)); });
    QVERIFY(revision >= 2);

    // The server goes back to an older version: nothing merges until the user decides
    ov::call([&] { return f.servers->rollback_vault(CoreFixture::rs(f.vaultId), revision - 1); });
    auto result = laptop->sync();
    QVERIFY(!result.isEmpty());
    QVERIFY(!result.value(0).toBool());
    QCOMPARE(laptop->engine->state(), SyncEngine::State::NeedsAttention);
    QCOMPARE(laptop->engine->attention(), SyncEngine::Attention::ServerRolledBack);
    QCOMPARE(titles(laptop->local.data()), QStringList({"One", "Two"}));

    // "Sync anyway" merges with what the server has now and uploads the result
    result = laptop->sync(true);
    QVERIFY2(result.value(0).toBool(), qPrintable(result.value(1).toString()));
    QCOMPARE(laptop->engine->attention(), SyncEngine::Attention::None);
    QCOMPARE(f.serverTitles(), QStringList({"One", "Two"}));
}

void TestSyncEngine::testAccountVaultReportsALostVault()
{
    CoreFixture f;
    QVERIFY(f.setUp());
    QScopedPointer<CoreFixture::Device> laptop(f.device("laptop"));
    QVERIFY(laptop);
    addEntry(laptop->local.data(), "Kept");
    QVERIFY(laptop->sync().value(0).toBool());

    ov::call([&] { return f.servers->lose_vault(CoreFixture::rs(f.vaultId)); });
    auto result = laptop->sync();
    QVERIFY(!result.value(0).toBool());
    QCOMPARE(laptop->engine->state(), SyncEngine::State::NeedsAttention);
    QCOMPARE(laptop->engine->attention(), SyncEngine::Attention::ServerLostDatabase);

    // Uploading it again is the user's call
    result = laptop->sync(true);
    QVERIFY2(result.value(0).toBool(), qPrintable(result.value(1).toString()));
    QCOMPARE(f.serverTitles(), QStringList{"Kept"});
}
