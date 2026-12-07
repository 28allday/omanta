#include "NetworkModel.h"
#include "ServerStore.h"
#include "Tailnet.h"
#include "DirectoryModel.h"
#include "Location.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <functional>

// Known network servers — the store's file format and rules, and the
// network:/// listing. The model's assertions are containment-based, not
// exact counts: on a desktop session the model legitimately also sees real
// mounted shares and gvfs discovery, and the tests must not fail because the
// machine has a network.
class TestServers : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    void passwordsNeverPersist();
    void migratesStoredPasswords();
    void addsAndPersists();
    void normalizesTrailingSlash();
    void refusesNonServerAddresses();
    void removeDropsOnlyItsUri();
    void allKnownAnswersForTheWholeSelection();
    void modelListsKnownServers();
    void modelPrettyPrintsAddresses();
    void modelFollowsTheStore();
    void tailnetKeepsOnlyMachinesThatCanBeBrowsed();
    void tailnetIsEmptyUnlessRunning();
    void modelListsTailnetMachines();
    void knownServerStandsForItsTailnetMachine();
    void modelSurvivesAFailingTailscale();

private:
    QString storeFile() const
    {
        return QDir(m_dir.path()).filePath(QStringLiteral("servers"));
    }
    void resetStoreFile(const QByteArray &content = {})
    {
        QFile file(storeFile());
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(content);
    }
    static bool waitFor(const std::function<bool()> &done, int timeoutMs = 5000)
    {
        QElapsedTimer timer;
        timer.start();
        while (!done() && timer.elapsed() < timeoutMs)
            QTest::qWait(20);
        return done();
    }
    static QStringList modelUris(const NetworkModel &model)
    {
        QStringList uris;
        for (int row = 0; row < model.count(); ++row)
            uris.append(model.data(model.index(row, 0), DirectoryModel::NameRole).toString());
        return uris;
    }
    static QString displayNameFor(const NetworkModel &model, const QString &uri)
    {
        for (int row = 0; row < model.count(); ++row) {
            const QModelIndex idx = model.index(row, 0);
            if (model.data(idx, DirectoryModel::NameRole).toString() == uri)
                return model.data(idx, DirectoryModel::DisplayNameRole).toString();
        }
        return {};
    }

    // A stand-in for the tailscale program: prints `output`, exits `code`.
    void fakeTailscale(const QByteArray &output, int code = 0)
    {
        const QString json = QDir(m_dir.path()).filePath(QStringLiteral("status.json"));
        QFile data(json);
        QVERIFY(data.open(QIODevice::WriteOnly | QIODevice::Truncate));
        data.write(output);
        data.close();
        const QString script = QDir(m_dir.path()).filePath(QStringLiteral("tailscale"));
        QFile file(script);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("#!/bin/sh\n[ \"$1 $2\" = \"status --json\" ] || exit 9\ncat \"$(dirname \"$0\")/status.json\"\nexit "
                   + QByteArray::number(code) + "\n");
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        qputenv("OMANTA_TAILSCALE", script.toUtf8());
    }
    void noTailscale()
    {
        qputenv("OMANTA_TAILSCALE",
                QDir(m_dir.path()).filePath(QStringLiteral("no-such-program")).toUtf8());
    }
    static QByteArray tailnetStatus()
    {
        return R"({
          "BackendState": "Running",
          "Self": { "Online": true, "HostName": "here", "DNSName": "here.demo.ts.net.", "OS": "linux" },
          "Peer": {
            "k1": { "HostName": "Studio", "DNSName": "studio.demo.ts.net.", "OS": "linux", "Online": true },
            "k2": { "HostName": "attic", "DNSName": "Attic.demo.ts.net.", "OS": "macOS", "Online": true },
            "k3": { "HostName": "asleep", "DNSName": "asleep.demo.ts.net.", "OS": "linux", "Online": false },
            "k4": { "HostName": "phone", "DNSName": "phone.demo.ts.net.", "OS": "iOS", "Online": true },
            "k5": { "HostName": "lapsed", "DNSName": "lapsed.demo.ts.net.", "OS": "windows", "Online": true, "Expired": true },
            "k6": { "HostName": "theirs", "DNSName": "theirs.other.ts.net.", "OS": "linux", "Online": true, "ShareeNode": true },
            "k7": { "HostName": "odd", "DNSName": "odd/../x@evil.ts.net.", "OS": "linux", "Online": true },
            "k8": { "HostName": "nameless", "DNSName": "", "OS": "linux", "Online": true },
            "k9": { "HostName": "desk", "DNSName": "desk.demo.ts.net.", "OS": "windows", "Online": true }
          }
        })";
    }

    QTemporaryDir m_dir; // the store file lives here
};

void TestServers::initTestCase()
{
    qputenv("OMANTA_SERVERS_FILE", storeFile().toUtf8());
    // The machine's own tailnet must not reach the listings under test.
    noTailscale();
}

void TestServers::tailnetKeepsOnlyMachinesThatCanBeBrowsed()
{
    const QList<Tailnet::Machine> machines = Tailnet::parseStatus(tailnetStatus());
    QStringList seen;
    for (const Tailnet::Machine &machine : machines)
        seen.append(machine.name + QLatin1Char('|') + machine.host + QLatin1Char('|') + machine.system);
    // Online Linux, macOS and Windows machines of the user's own, by name;
    // the host is lower-cased and loses its trailing dot.
    QCOMPARE(seen, QStringList({ QStringLiteral("attic|attic.demo.ts.net|macOS"),
                                 QStringLiteral("desk|desk.demo.ts.net|Windows"),
                                 QStringLiteral("Studio|studio.demo.ts.net|Linux") }));
}

void TestServers::tailnetIsEmptyUnlessRunning()
{
    QByteArray stopped = tailnetStatus();
    stopped.replace("\"Running\"", "\"Stopped\"");
    QVERIFY(Tailnet::parseStatus(stopped).isEmpty());

    QByteArray offline = tailnetStatus();
    offline.replace("\"Self\": { \"Online\": true", "\"Self\": { \"Online\": false");
    QVERIFY(Tailnet::parseStatus(offline).isEmpty());

    QVERIFY(Tailnet::parseStatus("not json at all").isEmpty());
    QVERIFY(Tailnet::parseStatus("[1, 2, 3]").isEmpty());
    QVERIFY(Tailnet::parseStatus({}).isEmpty());
}

void TestServers::modelListsTailnetMachines()
{
    resetStoreFile("smb://demo.local/media\n");
    fakeTailscale(tailnetStatus());
    ServerStore store;
    NetworkModel model;
    model.setStore(&store);
    model.setActive(true);

    QVERIFY(waitFor([&] {
        const QStringList uris = modelUris(model);
        return uris.contains(QStringLiteral("sftp://studio.demo.ts.net/"))
            && uris.contains(QStringLiteral("sftp://attic.demo.ts.net/"))
            && uris.contains(QStringLiteral("sftp://desk.demo.ts.net/"));
    }));
    const QStringList uris = modelUris(model);
    QVERIFY(uris.contains(QStringLiteral("smb://demo.local/media")));
    for (const QString &uri : uris)
        QVERIFY2(!uri.contains(QLatin1String("asleep")) && !uri.contains(QLatin1String("phone"))
                 && !uri.contains(QLatin1String("lapsed")) && !uri.contains(QLatin1String("theirs"))
                 && !uri.contains(QLatin1String("evil")), qPrintable(uri));
    // The row carries the machine's own name and opens as a place.
    QCOMPARE(displayNameFor(model, QStringLiteral("sftp://studio.demo.ts.net/")),
             QStringLiteral("Studio"));

    // A bare address of a listed machine is known by name, with or without
    // its slash; one that already names a login, or any other host, is not.
    QCOMPARE(model.tailnetMachineName(QStringLiteral("sftp://studio.demo.ts.net/")), QStringLiteral("Studio"));
    QCOMPARE(model.tailnetMachineName(QStringLiteral("sftp://Studio.demo.ts.net")), QStringLiteral("Studio"));
    QVERIFY(model.tailnetMachineName(QStringLiteral("sftp://me@studio.demo.ts.net/")).isEmpty());
    QVERIFY(model.tailnetMachineName(QStringLiteral("smb://studio.demo.ts.net/")).isEmpty());
    QVERIFY(model.tailnetMachineName(QStringLiteral("sftp://elsewhere.example/")).isEmpty());

    // The top of a listed machine, under any login name, and only the top.
    QVERIFY(model.isTailnetMachineTop(QStringLiteral("sftp://studio.demo.ts.net/")));
    QVERIFY(model.isTailnetMachineTop(QStringLiteral("sftp://editor@Studio.demo.ts.net")));
    QVERIFY(!model.isTailnetMachineTop(QStringLiteral("sftp://studio.demo.ts.net/srv")));
    QVERIFY(!model.isTailnetMachineTop(QStringLiteral("smb://studio.demo.ts.net/")));
    QVERIFY(!model.isTailnetMachineTop(QStringLiteral("sftp://elsewhere.example/")));

    // The login address is that machine's and nothing else's.
    QCOMPARE(model.tailnetLoginAddress(QStringLiteral("sftp://studio.demo.ts.net/"), QStringLiteral(" editor ")),
             QStringLiteral("sftp://editor@studio.demo.ts.net/"));
    for (const char *bad : { "", "a b", "me@evil.example", "me:pw", "a/b", "-oProxyCommand=x", "é" })
        QVERIFY2(model.tailnetLoginAddress(QStringLiteral("sftp://studio.demo.ts.net/"),
                                           QString::fromUtf8(bad)).isEmpty(), bad);
    QVERIFY(model.tailnetLoginAddress(QStringLiteral("sftp://elsewhere.example/"),
                                      QStringLiteral("editor")).isEmpty());
    noTailscale();
}

void TestServers::knownServerStandsForItsTailnetMachine()
{
    // The remembered address has the login name; one row, not two.
    resetStoreFile("sftp://editor@Studio.demo.ts.net/home/editor\n");
    fakeTailscale(tailnetStatus());
    ServerStore store;
    NetworkModel model;
    model.setStore(&store);
    model.setActive(true);

    QVERIFY(waitFor([&] {
        return modelUris(model).contains(QStringLiteral("sftp://attic.demo.ts.net/"));
    }));
    const QStringList uris = modelUris(model);
    // However the store spells the host, it is the same machine.
    QString remembered;
    for (const QString &uri : uris) {
        if (uri.startsWith(QLatin1String("sftp://editor@")))
            remembered = uri;
    }
    QCOMPARE(remembered.toLower(), QStringLiteral("sftp://editor@studio.demo.ts.net/home/editor"));
    QVERIFY(!uris.contains(QStringLiteral("sftp://studio.demo.ts.net/")));

    // Forgetting the address brings the machine's own row back.
    store.remove({ remembered });
    QVERIFY(waitFor([&] {
        return modelUris(model).contains(QStringLiteral("sftp://studio.demo.ts.net/"));
    }));
    noTailscale();
}

void TestServers::modelSurvivesAFailingTailscale()
{
    resetStoreFile("smb://demo.local/media\n");
    fakeTailscale(tailnetStatus(), 1);
    ServerStore store;
    NetworkModel model;
    model.setStore(&store);
    model.setActive(true);

    QVERIFY(waitFor([&] {
        return modelUris(model).contains(QStringLiteral("smb://demo.local/media"));
    }));
    QTest::qWait(400);
    for (const QString &uri : modelUris(model))
        QVERIFY2(!uri.contains(QLatin1String("demo.ts.net")), qPrintable(uri));
    noTailscale();
}

void TestServers::addsAndPersists()
{
    resetStoreFile();
    {
        ServerStore store;
        store.add(QStringLiteral("smb://demo.local/media"));
        QVERIFY(store.isKnown(QStringLiteral("smb://demo.local/media")));
    }
    // A fresh store reads the same file — connections survive the process.
    ServerStore store;
    QVERIFY(store.isKnown(QStringLiteral("smb://demo.local/media")));
    QCOMPARE(store.uris(), QStringList{ QStringLiteral("smb://demo.local/media") });
}

void TestServers::normalizesTrailingSlash()
{
    resetStoreFile();
    ServerStore store;
    store.add(QStringLiteral("sftp://durden/data/"));
    // The typed form and the mount's reported form are the same server.
    QVERIFY(store.isKnown(QStringLiteral("sftp://durden/data")));
    QVERIFY(store.isKnown(QStringLiteral("sftp://durden/data/")));
    store.add(QStringLiteral("sftp://durden/data"));
    QCOMPARE(store.uris().size(), 1);
}

void TestServers::refusesNonServerAddresses()
{
    resetStoreFile();
    ServerStore store;
    store.add(QStringLiteral("/home/nobody/notaserver"));
    store.add(QStringLiteral("file:///home/nobody"));
    store.add(QStringLiteral("just-a-hostname"));
    store.add(QString());
    QCOMPARE(store.uris(), QStringList{});
}

void TestServers::removeDropsOnlyItsUri()
{
    resetStoreFile();
    ServerStore store;
    store.add(QStringLiteral("smb://one/share"));
    store.add(QStringLiteral("smb://two/share"));
    store.remove({ QStringLiteral("smb://one/share") });
    QVERIFY(!store.isKnown(QStringLiteral("smb://one/share")));
    QVERIFY(store.isKnown(QStringLiteral("smb://two/share")));
}

void TestServers::allKnownAnswersForTheWholeSelection()
{
    resetStoreFile();
    ServerStore store;
    store.add(QStringLiteral("smb://one/share"));
    QVERIFY(store.allKnown({ QStringLiteral("smb://one/share") }));
    QVERIFY(!store.allKnown({ QStringLiteral("smb://one/share"),
                              QStringLiteral("smb://absent/share") }));
    QVERIFY(!store.allKnown({}));
}

void TestServers::modelListsKnownServers()
{
    resetStoreFile("smb://demo.local/media\nsftp://durden/data\n");
    ServerStore store;
    NetworkModel model;
    model.setStore(&store);
    model.setActive(true);

    QVERIFY(waitFor([&] {
        const QStringList uris = modelUris(model);
        return uris.contains(QStringLiteral("smb://demo.local/media"))
            && uris.contains(QStringLiteral("sftp://durden/data"));
    }));

    // Every row speaks DirectoryModel's roles and opens as a place.
    const QModelIndex first = model.index(0, 0);
    QVERIFY(model.data(first, DirectoryModel::IsDirRole).toBool());
    QCOMPARE(model.data(first, DirectoryModel::ContentTypeRole).toString(),
             QStringLiteral("inode/directory"));
}

void TestServers::modelPrettyPrintsAddresses()
{
    resetStoreFile("smb://demo.local/media\nsftp://durden\n");
    ServerStore store;
    NetworkModel model;
    model.setStore(&store);
    model.setActive(true);

    QVERIFY(waitFor([&] { return model.count() >= 2; }));
    // "share on host" for an address with a path; a bare host stands alone.
    QCOMPARE(displayNameFor(model, QStringLiteral("smb://demo.local/media")),
             QStringLiteral("media on demo.local"));
    QCOMPARE(displayNameFor(model, QStringLiteral("sftp://durden")),
             QStringLiteral("durden"));
}

void TestServers::modelFollowsTheStore()
{
    resetStoreFile();
    ServerStore store;
    NetworkModel model;
    model.setStore(&store);
    model.setActive(true);

    store.add(QStringLiteral("smb://late/arrival"));
    QVERIFY(waitFor([&] {
        return modelUris(model).contains(QStringLiteral("smb://late/arrival"));
    }));

    store.remove({ QStringLiteral("smb://late/arrival") });
    QVERIFY(waitFor([&] {
        return !modelUris(model).contains(QStringLiteral("smb://late/arrival"));
    }));
}


void TestServers::passwordsNeverPersist()
{
    resetStoreFile();
    ServerStore store;
    const QString raw = "sftp://alice:TEST%40ONLY%3ASECRET@example.invalid:2222/a%20b/";
    const QString safe = "sftp://alice@example.invalid:2222/a%20b";
    store.add(raw);
    store.add(safe);
    QCOMPARE(store.uris(), QStringList{safe});
    QVERIFY(store.isKnown(raw));
    QFile file(storeFile());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), safe.toUtf8() + '\n');
    QVERIFY(!(file.permissions() & (QFileDevice::ReadGroup | QFileDevice::WriteGroup
        | QFileDevice::ReadOther | QFileDevice::WriteOther)));
    QCOMPARE(Location::withoutPassword(raw), safe + '/');
    QCOMPARE(Location::clean(raw), Location::clean(safe + '/'));
    GFile *remote = Location::make(raw);
    QCOMPARE(Location::fromGFile(remote), Location::clean(safe + '/'));
    g_object_unref(remote);
    QCOMPARE(Location::clean("/tmp/alice:secret@host"), QStringLiteral("/tmp/alice:secret@host"));
}

void TestServers::migratesStoredPasswords()
{
    resetStoreFile("ftp://alice:TEST_ONLY_SECRET@example.invalid/files/\n"
                   "ftp://alice@example.invalid/files\n"
                   "smb://bob:ENCODED%40SECRET@host/share\n");
    ServerStore store;
    QCOMPARE(store.uris(), (QStringList{"ftp://alice@example.invalid/files", "smb://bob@host/share"}));
    QFile file(storeFile());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("ftp://alice@example.invalid/files\nsmb://bob@host/share\n"));
    ServerStore reloaded;
    QCOMPARE(reloaded.uris(), store.uris());
}

QTEST_GUILESS_MAIN(TestServers)
#include "tst_servers.moc"
