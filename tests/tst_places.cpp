#include "PlacesModel.h"
#include "ServerStore.h"
#include "TestFixture.h"

#include <gio/gio.h>

#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

// The sidebar's model. The deterministic parts: the fixed Places section,
// GTK bookmark parsing, the live re-derive when the bookmarks file changes,
// and section ordering. Devices depend on the machine's GVolumeMonitor and
// are only sanity-checked, never counted.
class TestPlaces : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    void placesSectionHasTheFixedEntries();
    void sectionsAreContiguousAndOrdered();
    void parsesGtkBookmarks();
    void bookmarkEditsAreFollowedLive();
    void findsRowForLocation();
    void trashIconTracksContents();

    void addBookmarkWritesTheGtkFile();
    void addBookmarkRefusesDuplicates();
    void removeBookmarkKeepsTheOthersAndTheirLabels();
    void bookmarkWritesRefreshTheModel();
    void bookmarkDropTargetAddsAPlaceholderRow();
    void bookmarkableKeepsOnlyNewFolders();
    void moveBookmarkReordersAndSaves();
    void moveBookmarkStaysInsideBookmarks();
    void reorderLeavesThePlaceholderAlone();

    void tailnetMachinesGetTheirOwnSection();
    void tailnetMachineOpensAtItsRememberedAddress();

private:
    // A stand-in tailscale that reports these machines as online.
    void fakeTailscale(const QStringList &names);
    QString writeBookmarks(const QString &content);
    QTemporaryDir m_dir;
};

QString TestPlaces::writeBookmarks(const QString &content)
{
    const QString path = m_dir.filePath(QStringLiteral("bookmarks"));
    QFile file(path);
    const bool opened = file.open(QIODevice::WriteOnly | QIODevice::Truncate);
    Q_ASSERT(opened);
    Q_UNUSED(opened);
    file.write(content.toUtf8());
    file.close();
    return path;
}

void TestPlaces::fakeTailscale(const QStringList &names)
{
    QByteArray peers;
    for (const QString &name : names) {
        if (!peers.isEmpty())
            peers += ',';
        peers += "\"k-" + name.toUtf8() + "\": {\"HostName\": \"" + name.toUtf8()
            + "\", \"DNSName\": \"" + name.toLower().toUtf8()
            + ".demo.ts.net.\", \"OS\": \"linux\", \"Online\": true}";
    }
    QFile data(m_dir.filePath(QStringLiteral("status.json")));
    QVERIFY(data.open(QIODevice::WriteOnly | QIODevice::Truncate));
    data.write("{\"BackendState\": \"Running\", \"Self\": {\"Online\": true}, \"Peer\": {"
               + peers + "}}");
    data.close();
    const QString script = m_dir.filePath(QStringLiteral("tailscale"));
    QFile file(script);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write("#!/bin/sh\ncat \"$(dirname \"$0\")/status.json\"\n");
    file.close();
    QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    qputenv("OMANTA_TAILSCALE", script.toUtf8());
}

void TestPlaces::initTestCase()
{
    // The constructor once called devicesSection() before the volume monitor
    // existed — a GLib CRITICAL and a permanently empty Devices section, and
    // nothing else visible. Fatal criticals turn that mistake into a failure.
    g_log_set_always_fatal(G_LOG_LEVEL_CRITICAL);

    // The machine's own tailnet stays out of every listing here.
    qputenv("OMANTA_TAILSCALE", m_dir.filePath(QStringLiteral("no-such-program")).toUtf8());
    qputenv("OMANTA_SERVERS_FILE", m_dir.filePath(QStringLiteral("servers")).toUtf8());

    qputenv("OMANTA_BOOKMARKS_FILE",
            writeBookmarks(QStringLiteral("file:///tmp Scratch\n"
                                          "file:///var/log\n"
                                          "smb://server/share Media\n")).toUtf8());
}

static QStringList namesInSection(PlacesModel &model, const QString &section)
{
    QStringList names;
    for (int row = 0; row < model.rowCount(); ++row) {
        const QModelIndex index = model.index(row, 0);
        if (model.data(index, PlacesModel::SectionRole).toString() == section)
            names.append(model.data(index, PlacesModel::NameRole).toString());
    }
    return names;
}

void TestPlaces::placesSectionHasTheFixedEntries()
{
    PlacesModel model;
    const QStringList names = namesInSection(model, QStringLiteral("Places"));

    // Nautilus's exact rows in Nautilus's exact order — verified against
    // Files 50.2.2 on the target machine. Nothing added (no XDG dirs — those
    // arrive as bookmarks), nothing dropped, nothing reordered.
    QCOMPARE(names, QStringList({ QStringLiteral("Home"), QStringLiteral("Recent"),
                                  QStringLiteral("Starred"), QStringLiteral("Network"),
                                  QStringLiteral("Trash") }));

    QVERIFY(model.rowForLocation(QDir::homePath()) >= 0);
    QVERIFY(model.rowForLocation(QStringLiteral("trash:///")) >= 0);
    QVERIFY(model.rowForLocation(QStringLiteral("recent:///")) >= 0);
    QVERIFY(model.rowForLocation(QStringLiteral("starred:///")) >= 0);
    QVERIFY(model.rowForLocation(QStringLiteral("network:///")) >= 0);
}

void TestPlaces::sectionsAreContiguousAndOrdered()
{
    PlacesModel model;
    const QStringList order{ QStringLiteral("Places"), QStringLiteral("Bookmarks"),
                             QStringLiteral("Devices") };

    int highest = 0;
    for (int row = 0; row < model.rowCount(); ++row) {
        const QString section =
            model.data(model.index(row, 0), PlacesModel::SectionRole).toString();
        const int rank = int(order.indexOf(section));
        QVERIFY(rank >= 0);
        QVERIFY2(rank >= highest, "sections must not interleave");
        highest = rank;
    }
}

void TestPlaces::parsesGtkBookmarks()
{
    PlacesModel model;
    const QStringList names = namesInSection(model, QStringLiteral("Bookmarks"));

    // A label when given, the location's own name when not, URIs welcome.
    QCOMPARE(names, QStringList({ QStringLiteral("Scratch"), QStringLiteral("log"),
                                  QStringLiteral("Media") }));

    // The file:// form must have normalized to a plain path.
    QVERIFY(model.rowForLocation(QStringLiteral("/tmp")) >= 0);
}

void TestPlaces::bookmarkEditsAreFollowedLive()
{
    PlacesModel model;
    QVERIFY(!namesInSection(model, QStringLiteral("Bookmarks")).isEmpty());

    QSignalSpy spy(&model, &PlacesModel::countChanged);
    writeBookmarks(QStringLiteral("file:///tmp Only One\n"));

    QVERIFY(spy.wait(5000));
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")),
             QStringList({ QStringLiteral("Only One") }));

    // The sections around it survived the splice untouched.
    QCOMPARE(namesInSection(model, QStringLiteral("Places")).first(), QStringLiteral("Home"));
    QCOMPARE(namesInSection(model, QStringLiteral("Places")).last(), QStringLiteral("Trash"));
}

void TestPlaces::findsRowForLocation()
{
    PlacesModel model;
    QVERIFY(model.rowForLocation(QDir::homePath()) >= 0);
    QCOMPARE(model.rowForLocation(QStringLiteral("/no/such/place")), -1);
    QCOMPARE(model.rowForLocation(QString()), -1);
}

static QString readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    return QString::fromUtf8(file.readAll());
}

// The sidebar can flips to the full variant while the trash holds anything.
// Trashing is real (a file under $HOME through g_file_trash), so this drives
// the monitor + item-count path end to end; the trashed file is removed from
// the trash afterwards. The empty→full edge is only observable on a machine
// whose trash starts empty, so the reverse edge is asserted conditionally.
void TestPlaces::trashIconTracksContents()
{
    auto iconOf = [](PlacesModel &model) {
        const int row = model.rowForLocation(QStringLiteral("trash:///"));
        return model.data(model.index(row, 0), PlacesModel::IconSourceRole).toString();
    };
    auto trashCount = [] {
        GFile *trash = g_file_new_for_uri("trash:///");
        GFileInfo *info = g_file_query_info(trash, G_FILE_ATTRIBUTE_TRASH_ITEM_COUNT,
                                            G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
        g_object_unref(trash);
        if (!info)
            return 0u;
        const guint32 count =
            g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_TRASH_ITEM_COUNT);
        g_object_unref(info);
        return count;
    };

    PlacesModel model;

    // The initial async query settles to the machine's real state.
    const bool startedFull = trashCount() > 0;
    QTRY_COMPARE(iconOf(model).contains(QLatin1String("full")), startedFull);

    // Trash a real file; the can must show full.
    TempTree tree(TempTree::UnderHome);
    const QString victim = tree.writeFile(QStringLiteral("trash-icon-probe.txt"));
    GFile *file = g_file_new_for_path(victim.toUtf8().constData());
    QVERIFY(g_file_trash(file, nullptr, nullptr));
    g_object_unref(file);
    QTRY_VERIFY(iconOf(model).contains(QLatin1String("full")));

    // Clean up: delete our item out of the trash (match on orig-path).
    GFile *trash = g_file_new_for_uri("trash:///");
    GFileEnumerator *it = g_file_enumerate_children(
        trash, "standard::name,trash::orig-path", G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
    QVERIFY(it);
    while (GFileInfo *info = g_file_enumerator_next_file(it, nullptr, nullptr)) {
        const char *orig =
            g_file_info_get_attribute_byte_string(info, G_FILE_ATTRIBUTE_TRASH_ORIG_PATH);
        if (orig && QString::fromUtf8(orig) == victim) {
            GFile *item = g_file_get_child(trash, g_file_info_get_name(info));
            g_file_delete(item, nullptr, nullptr);
            g_object_unref(item);
        }
        g_object_unref(info);
    }
    g_object_unref(it);
    g_object_unref(trash);

    // Only a trash that is empty again can prove the reverse edge.
    if (!startedFull)
        QTRY_VERIFY(!iconOf(model).contains(QLatin1String("full")));
}

void TestPlaces::addBookmarkWritesTheGtkFile()
{
    const QString path = writeBookmarks(QStringLiteral("file:///tmp Scratch\n"));
    PlacesModel model;

    QVERIFY(!model.isBookmarked(QStringLiteral("/var/log")));
    model.addBookmark(QStringLiteral("/var/log"));

    // Stored in URI form — the format GTK itself writes and Nautilus reads.
    QCOMPARE(readFile(path),
             QStringLiteral("file:///tmp Scratch\nfile:///var/log\n"));
    QVERIFY(model.isBookmarked(QStringLiteral("/var/log")));
}

void TestPlaces::addBookmarkRefusesDuplicates()
{
    const QString path = writeBookmarks(QStringLiteral("file:///tmp Scratch\n"));
    PlacesModel model;

    // Already there, however it is spelled — path or URI.
    model.addBookmark(QStringLiteral("/tmp"));
    model.addBookmark(QStringLiteral("file:///tmp"));

    QCOMPARE(readFile(path), QStringLiteral("file:///tmp Scratch\n"));
}

void TestPlaces::removeBookmarkKeepsTheOthersAndTheirLabels()
{
    const QString path = writeBookmarks(QStringLiteral("file:///tmp Scratch\n"
                                                       "file:///var/log\n"
                                                       "smb://server/share Media\n"));
    PlacesModel model;

    model.removeBookmark(QStringLiteral("/var/log"));

    // The neighbours survive byte-for-byte, labels included.
    QCOMPARE(readFile(path),
             QStringLiteral("file:///tmp Scratch\nsmb://server/share Media\n"));
    QVERIFY(model.isBookmarked(QStringLiteral("/tmp")));
    QVERIFY(!model.isBookmarked(QStringLiteral("/var/log")));
}

void TestPlaces::bookmarkWritesRefreshTheModel()
{
    writeBookmarks(QStringLiteral("file:///tmp Scratch\n"));
    PlacesModel model;
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")).size(), 1);

    QSignalSpy spy(&model, &PlacesModel::countChanged);
    model.addBookmark(QStringLiteral("/var/log"));
    QVERIFY(spy.wait(5000));
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")),
             QStringList({ QStringLiteral("Scratch"), QStringLiteral("log") }));

    model.removeBookmark(QStringLiteral("/var/log"));
    QVERIFY(spy.wait(5000));
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")),
             QStringList({ QStringLiteral("Scratch") }));
}

void TestPlaces::bookmarkDropTargetAddsAPlaceholderRow()
{
    writeBookmarks(QStringLiteral("file:///tmp Scratch\n"));
    PlacesModel model;
    const auto placeholderRows = [&model] {
        int rows = 0;
        for (int row = 0; row < model.rowCount(); ++row) {
            if (model.data(model.index(row, 0), PlacesModel::PlaceholderRole).toBool())
                ++rows;
        }
        return rows;
    };
    QCOMPARE(placeholderRows(), 0);

    // The row lands at the end of the Bookmarks section, in that section, with
    // nowhere to go — it is a drop target, not a place.
    model.setBookmarkDropTarget(true);
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")),
             QStringList({ QStringLiteral("Scratch"), QStringLiteral("New Bookmark") }));
    QCOMPARE(placeholderRows(), 1);
    const int row = int(namesInSection(model, QStringLiteral("Places")).size()) + 1;
    QCOMPARE(model.data(model.index(row, 0), PlacesModel::NameRole).toString(),
             QStringLiteral("New Bookmark"));
    QVERIFY(model.data(model.index(row, 0), PlacesModel::LocationRole).toString().isEmpty());
    QCOMPARE(model.rowForLocation(QString()), -1);

    // A bookmark added while the drag hovers keeps the placeholder last.
    QSignalSpy spy(&model, &PlacesModel::countChanged);
    model.addBookmark(QStringLiteral("/var/log"));
    QVERIFY(spy.wait(5000));
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")),
             QStringList({ QStringLiteral("Scratch"), QStringLiteral("log"),
                           QStringLiteral("New Bookmark") }));

    model.setBookmarkDropTarget(false);
    QCOMPARE(placeholderRows(), 0);
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")),
             QStringList({ QStringLiteral("Scratch"), QStringLiteral("log") }));

    // With no bookmarks at all the placeholder still gets a section of its own.
    writeBookmarks(QString());
    QVERIFY(spy.wait(5000));
    QVERIFY(namesInSection(model, QStringLiteral("Bookmarks")).isEmpty());
    model.setBookmarkDropTarget(true);
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")),
             QStringList({ QStringLiteral("New Bookmark") }));
}

void TestPlaces::bookmarkableKeepsOnlyNewFolders()
{
    writeBookmarks(QStringLiteral("file:///tmp Scratch\n"));
    QTemporaryDir tree;
    QVERIFY(tree.isValid());
    const QString folder = tree.filePath(QStringLiteral("album"));
    QVERIFY(QDir().mkpath(folder));
    const QString file = tree.filePath(QStringLiteral("photo.jpg"));
    {
        QFile out(file);
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write("x");
    }
    PlacesModel model;

    // Files, folders already bookmarked (however spelled), missing paths and
    // repeats all drop out; folders that would be new bookmarks stay, in order.
    QCOMPARE(model.bookmarkable({ file, QStringLiteral("/tmp"), QStringLiteral("file:///tmp"),
                                  tree.filePath(QStringLiteral("missing")), folder, folder,
                                  QString(), tree.path() }),
             QStringList({ folder, tree.path() }));
    QVERIFY(model.bookmarkable({ file }).isEmpty());
    QVERIFY(model.bookmarkable({}).isEmpty());

    // Remote URIs are left alone — and never looked up: an unreachable host
    // must cost nothing while a drag hovers.
    QElapsedTimer clock;
    clock.start();
    QVERIFY(model.bookmarkable({ QStringLiteral("http://example.invalid/photos/"),
                                 QStringLiteral("smb://nowhere.invalid/share/") }).isEmpty());
    QVERIFY(clock.elapsed() < 1000);
}

// The first row of `section`, for addressing rows by model index.
static int firstRowOf(PlacesModel &model, const QString &section)
{
    for (int row = 0; row < model.rowCount(); ++row) {
        if (model.data(model.index(row, 0), PlacesModel::SectionRole).toString() == section)
            return row;
    }
    return -1;
}

void TestPlaces::moveBookmarkReordersAndSaves()
{
    const QString path = writeBookmarks(QStringLiteral("file:///tmp Scratch\n"
                                                       "file:///var/log\n"
                                                       "smb://server/share Media\n"));
    PlacesModel model;
    const int first = firstRowOf(model, QStringLiteral("Bookmarks"));

    // Down past one neighbour, then back up to the top: the model follows
    // each step, the file only once asked.
    model.moveBookmark(first, first + 2);
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")),
             QStringList({ QStringLiteral("log"), QStringLiteral("Media"), QStringLiteral("Scratch") }));
    model.moveBookmark(first + 1, first);
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")),
             QStringList({ QStringLiteral("Media"), QStringLiteral("log"), QStringLiteral("Scratch") }));
    QCOMPARE(readFile(path), QStringLiteral("file:///tmp Scratch\nfile:///var/log\nsmb://server/share Media\n"));

    // Saved, each line keeps its label.
    model.saveBookmarkOrder();
    QCOMPARE(readFile(path),
             QStringLiteral("smb://server/share Media\nfile:///var/log\nfile:///tmp Scratch\n"));

    // The re-read after the write keeps the new order.
    QSignalSpy spy(&model, &PlacesModel::countChanged);
    QVERIFY(spy.wait(5000));
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")),
             QStringList({ QStringLiteral("Media"), QStringLiteral("log"), QStringLiteral("Scratch") }));
}

void TestPlaces::moveBookmarkStaysInsideBookmarks()
{
    const QString path = writeBookmarks(QStringLiteral("file:///tmp Scratch\n"
                                                       "file:///var/log\n"));
    PlacesModel model;
    const int first = firstRowOf(model, QStringLiteral("Bookmarks"));
    const QStringList places = namesInSection(model, QStringLiteral("Places"));

    // Onto a Places row, or off the end: refused, nothing moves.
    model.moveBookmark(first, 0);
    model.moveBookmark(first, model.rowCount());
    model.moveBookmark(-1, first);
    QCOMPARE(namesInSection(model, QStringLiteral("Places")), places);
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")),
             QStringList({ QStringLiteral("Scratch"), QStringLiteral("log") }));

    // An unchanged order writes nothing.
    model.saveBookmarkOrder();
    QCOMPARE(readFile(path), QStringLiteral("file:///tmp Scratch\nfile:///var/log\n"));
}

void TestPlaces::reorderLeavesThePlaceholderAlone()
{
    const QString path = writeBookmarks(QStringLiteral("file:///tmp Scratch\n"
                                                       "file:///var/log\n"));
    PlacesModel model;
    model.setBookmarkDropTarget(true);
    const int first = firstRowOf(model, QStringLiteral("Bookmarks"));
    const QStringList withPlaceholder({ QStringLiteral("Scratch"), QStringLiteral("log"),
                                        QStringLiteral("New Bookmark") });
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")), withPlaceholder);

    // The "New Bookmark" row sits in the section but is not a bookmark: it
    // has no line in the file, so it neither moves nor is moved past.
    model.moveBookmark(first + 2, first);
    model.moveBookmark(first, first + 2);
    QCOMPARE(namesInSection(model, QStringLiteral("Bookmarks")), withPlaceholder);

    // A real move still saves, and the placeholder takes no line of its own.
    model.moveBookmark(first + 1, first);
    model.saveBookmarkOrder();
    QCOMPARE(readFile(path), QStringLiteral("file:///var/log\nfile:///tmp Scratch\n"));
}

static QString locationOf(PlacesModel &model, const QString &section, const QString &name)
{
    for (int row = 0; row < model.rowCount(); ++row) {
        const QModelIndex index = model.index(row, 0);
        if (model.data(index, PlacesModel::SectionRole).toString() == section
            && model.data(index, PlacesModel::NameRole).toString() == name)
            return model.data(index, PlacesModel::LocationRole).toString();
    }
    return {};
}

void TestPlaces::tailnetMachinesGetTheirOwnSection()
{
    {
        // No Tailscale, no section.
        PlacesModel model;
        QTest::qWait(150);
        QVERIFY(namesInSection(model, QStringLiteral("Tailnet")).isEmpty());
    }

    fakeTailscale({ QStringLiteral("Studio"), QStringLiteral("attic") });
    PlacesModel model;
    QTRY_COMPARE(namesInSection(model, QStringLiteral("Tailnet")),
                 QStringList({ QStringLiteral("attic"), QStringLiteral("Studio") }));

    // Each opens over SFTP at its tailnet name, and nothing here is a
    // volume to mount or a mount to eject.
    QCOMPARE(locationOf(model, QStringLiteral("Tailnet"), QStringLiteral("Studio")),
             QStringLiteral("sftp://studio.demo.ts.net/"));
    QCOMPARE(model.rowForLocation(QStringLiteral("sftp://studio.demo.ts.net/")),
             model.rowCount() - 1);
    const QModelIndex last = model.index(model.rowCount() - 1, 0);
    QCOMPARE(model.data(last, PlacesModel::SectionRole).toString(), QStringLiteral("Tailnet"));
    QVERIFY(!model.data(last, PlacesModel::MountableRole).toBool());
    QVERIFY(!model.data(last, PlacesModel::EjectableRole).toBool());

    // The section is the last one, and still contiguous.
    QStringList sections;
    for (int row = 0; row < model.rowCount(); ++row) {
        const QString section = model.data(model.index(row, 0), PlacesModel::SectionRole).toString();
        if (sections.isEmpty() || sections.last() != section)
            sections.append(section);
    }
    QCOMPARE(sections.last(), QStringLiteral("Tailnet"));
    QCOMPARE(sections.count(QStringLiteral("Tailnet")), 1);

    // A machine that goes offline leaves; one that arrives joins. The other
    // sections' rows are not touched.
    const QStringList before = namesInSection(model, QStringLiteral("Places"));
    fakeTailscale({ QStringLiteral("Studio"), QStringLiteral("cellar") });
    PlacesModel second; // attaching asks tailscale again
    QTRY_COMPARE(namesInSection(model, QStringLiteral("Tailnet")),
                 QStringList({ QStringLiteral("cellar"), QStringLiteral("Studio") }));
    QCOMPARE(namesInSection(model, QStringLiteral("Places")), before);

    qputenv("OMANTA_TAILSCALE", m_dir.filePath(QStringLiteral("no-such-program")).toUtf8());
    PlacesModel third;
    QTRY_VERIFY(namesInSection(model, QStringLiteral("Tailnet")).isEmpty());
}

void TestPlaces::tailnetMachineOpensAtItsRememberedAddress()
{
    QFile::remove(m_dir.filePath(QStringLiteral("servers")));
    fakeTailscale({ QStringLiteral("Studio"), QStringLiteral("attic") });
    ServerStore store;
    PlacesModel model;
    model.setStore(&store);
    QTRY_COMPARE(namesInSection(model, QStringLiteral("Tailnet")).size(), 2);

    // Connected to once under a login name: that address is the row's.
    store.add(QStringLiteral("sftp://editor@studio.demo.ts.net/"));
    QTRY_COMPARE(locationOf(model, QStringLiteral("Tailnet"), QStringLiteral("Studio")),
                 QStringLiteral("sftp://editor@studio.demo.ts.net"));
    QCOMPARE(locationOf(model, QStringLiteral("Tailnet"), QStringLiteral("attic")),
             QStringLiteral("sftp://attic.demo.ts.net/"));

    // Forgotten again, the row falls back to the bare address.
    store.remove({ QStringLiteral("sftp://editor@studio.demo.ts.net/") });
    QTRY_COMPARE(locationOf(model, QStringLiteral("Tailnet"), QStringLiteral("Studio")),
                 QStringLiteral("sftp://studio.demo.ts.net/"));

    qputenv("OMANTA_TAILSCALE", m_dir.filePath(QStringLiteral("no-such-program")).toUtf8());
}

QTEST_GUILESS_MAIN(TestPlaces)
#include "tst_places.moc"
