#include "Application.h"
#include "Clipboard.h"
#include "DirectoryModel.h"
#include "DragCardProvider.h"
#include "FileOperations.h"
#include "FileSortFilterModel.h"
#include "IconImageProvider.h"
#include "Mounter.h"
#include "Platform.h"
#include "ServerStore.h"
#include "Settings.h"
#include "StarredStore.h"
#include "SystemTheme.h"
#include "ThumbnailProvider.h"
#include "TestFixture.h"

#include <QClipboard>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QGuiApplication>
#include <QPointer>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickImageProvider>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QStyleHints>
#include <QTest>

#include <algorithm>
#include <functional>
#include <memory>

// Stands in for Sushi 50 on the session bus under a private name, so Space
// can be driven end to end without a preview window ever opening. Like the
// real one it takes (ssbs) and announces only Visible=false.
class FakePreviewer : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.gnome.NautilusPreviewer2")
    Q_PROPERTY(bool Visible READ visible)

public:
    struct Call { QString uri; bool toggle; };
    QList<Call> calls;
    bool shown = false;

    bool visible() const { return shown; }

public Q_SLOTS:
    void ShowFile(const QString &uri, const QString &, bool closeIfShown, const QString &)
    {
        calls.append({uri, closeIfShown});
        setShown(!(closeIfShown && shown));
    }
    void Close() { setShown(false); }

public:
    // An arrow key pressed inside the preview window. Sushi 50 sends it as
    // (u) although it introspects as (q); both must work.
    template <typename Direction>
    void pressInPreview(Direction direction)
    {
        QDBusMessage event = QDBusMessage::createSignal(
            QStringLiteral("/org/gnome/NautilusPreviewer"),
            QStringLiteral("org.gnome.NautilusPreviewer2"), QStringLiteral("SelectionEvent"));
        event << QVariant::fromValue(direction);
        QDBusConnection::sessionBus().send(event);
    }

private:
    void setShown(bool value)
    {
        if (shown == value)
            return;
        shown = value;
        if (value)
            return; // Sushi 50 never announces an open
        QDBusMessage changed = QDBusMessage::createSignal(
            QStringLiteral("/org/gnome/NautilusPreviewer"),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("PropertiesChanged"));
        changed << QStringLiteral("org.gnome.NautilusPreviewer2")
                << QVariantMap{{QStringLiteral("Visible"), value}} << QStringList();
        QDBusConnection::sessionBus().send(changed);
    }
};

class TestQmlViews : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void initTestCase();
    void selectionAndVirtualDelegates();
    void emptyTrashRefreshesOpenViews();
    void pasteKeepsCopiedFilesOnClipboard();
    void moveAndCopyToPickedFolder();
    void copyPathPutsSelectionOnClipboard();
    void thumbnailsFollowInPlaceEdits();
    void dragPreviewSurvivesItsOwner();
    void dragCardKeepsEveryCharacter();
    void spacePreviewsInSushi();
    void typeAheadStartsFreshInAnOpenedFolder();
    void tabCloseButtonClosesTab();
    void tabTitlesFollowNavigation();
    void dropHintAndSidebarBookmarkDrop();
    void bookmarksReorderByHolding();
    void pickerBookmarksDoNotReorder();
    void filePickerAnswers();

private:
    QTemporaryDir m_cache;
};

void TestQmlViews::initTestCase()
{
    // Thumbnails are generated here, and must never land in the real
    // ~/.cache/thumbnails shared with every other application.
    QVERIFY(m_cache.isValid());
    qputenv("XDG_CACHE_HOME", m_cache.path().toUtf8());
    // Every window offers the Omarchy Toggle-menu row on first launch; these
    // suites must never edit the real desktop's menu or bindings.
    qputenv("OMANTA_SWITCH", "/nonexistent/omanta-switch");
    // Space must never reach the real Sushi from a test run.
    qputenv("OMANTA_PREVIEWER_SERVICE",
            QByteArray("org.omarchy.omanta.TestPreviewer") + QByteArray::number(QCoreApplication::applicationPid()));
}

static QVariant invoke(QObject *object, const char *method)
{
    QVariant result;
    QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, result));
    return result.value<QJSValue>().toVariant();
}

// The visual tree includes instantiated view delegates, unlike QObject's
// ownership tree where a Loader or the view can keep them elsewhere.
static QQuickItem *findItem(QQuickItem *item, const char *property, const QVariant &value)
{
    if (item->property(property) == value)
        return item;
    for (QQuickItem *child : item->childItems()) {
        if (auto *found = findItem(child, property, value))
            return found;
    }
    return nullptr;
}

static QQuickItem *findFileRow(QQuickItem *item, const QString &path)
{
    return findItem(item, "filePath", path);
}

static void checkListIconSizing(QQuickWindow *window, QQuickItem *tab,
                                const TempTree &tree, const QStringList &names)
{
    QVERIFY(window);
    window->requestActivate();
    QTRY_VERIFY(window->isActive());
    tab->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_1, Qt::ControlModifier);
    QTRY_COMPARE(tab->property("viewMode").toString(), QStringLiteral("list"));
    const QString path = tree.filePath(names.first());
    QTRY_VERIFY(findItem(tab, "previewPath", path));
    auto *preview = findItem(tab, "previewPath", path);
    QCOMPARE(preview->width(), 18);
    QCOMPARE(findFileRow(tab, path)->height(), 30);

    QTest::keyClick(window, Qt::Key_Equal, Qt::ControlModifier);
    QTRY_COMPARE(preview->width(), 24);
    QTest::keyClick(window, Qt::Key_Plus, Qt::ControlModifier);
    QTRY_COMPARE(preview->width(), 32);
    QCOMPARE(preview->property("sourceSize").toSize(), QSize(32, 32));
    QTRY_COMPARE(findFileRow(tab, path)->height(), 44);
    for (int i = 0; i < 8; ++i)
        QTest::keyClick(window, Qt::Key_Equal, Qt::ControlModifier);
    QTRY_COMPARE(preview->width(), 64);

    QList<QQuickItem *> rows;
    for (const QString &name : names) {
        auto *row = findFileRow(tab, tree.filePath(name));
        QVERIFY(row);
        rows << row;
    }
    std::sort(rows.begin(), rows.end(), [](auto *a, auto *b) {
        return a->property("index").toInt() < b->property("index").toInt();
    });
    for (int i = 1; i < rows.size(); ++i)
        QTRY_COMPARE(rows[i]->y() - rows[i - 1]->y(), rows[i - 1]->height());

    // Clicking an enlarged row and drawing a band from below the list must
    // still operate on precisely the files under the pointer.
    const QPoint target = rows[2]->mapToScene(QPointF(100, rows[2]->height() / 2)).toPoint();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, target);
    QTRY_COMPARE(invoke(tab, "selectedPaths").toStringList(),
                 QStringList{rows[2]->property("filePath").toString()});
    const QPoint below = rows.last()->mapToScene(QPointF(200, rows.last()->height() + 20)).toPoint();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, below);
    QTest::mouseMove(window, target, 30);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, target);
    const QStringList lastTwo{rows[2]->property("filePath").toString(),
                              rows[3]->property("filePath").toString()};
    QTRY_COMPARE(invoke(tab, "selectedPaths").toStringList(), lastTwo);

    const QString screenshot = qEnvironmentVariable("OMANTA_TEST_SCREENSHOT");
    if (!screenshot.isEmpty())
        QVERIFY(window->grabWindow().save(screenshot));

    auto *options = findItem(window->contentItem(), "tip", QStringLiteral("View options"));
    QVERIFY(options);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
        options->mapToScene(QPointF(options->width() / 2, options->height() / 2)).toPoint());
    QTRY_VERIFY(findItem(window->contentItem(), "tip", QStringLiteral("Zoom out (Ctrl+-)")));
    auto *smaller = findItem(window->contentItem(), "tip", QStringLiteral("Zoom out (Ctrl+-)"));
    QTRY_VERIFY(smaller->isVisible());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
        smaller->mapToScene(QPointF(smaller->width() / 2, smaller->height() / 2)).toPoint());
    QTRY_COMPARE(preview->width(), 48);
    QTest::keyClick(window, Qt::Key_Escape);

    // List and grid sizes survive switching independently.
    QTest::keyClick(window, Qt::Key_2, Qt::ControlModifier);
    QTRY_COMPARE(tab->property("zoom").toInt(), 64);
    QTest::keyClick(window, Qt::Key_Equal, Qt::ControlModifier);
    QTRY_COMPARE(tab->property("zoom").toInt(), 80);
    QTest::keyClick(window, Qt::Key_1, Qt::ControlModifier);
    QTRY_COMPARE(tab->property("zoom").toInt(), 48);
    for (int i = 0; i < 8; ++i)
        QTest::keyClick(window, Qt::Key_Minus, Qt::ControlModifier);
    QTRY_COMPARE(findItem(tab, "previewPath", path)->width(), 16);
    QTest::keyClick(window, Qt::Key_0, Qt::ControlModifier);
    QTRY_COMPARE(findItem(tab, "previewPath", path)->width(), 18);
    QTest::keyClick(window, Qt::Key_2, Qt::ControlModifier);
    QTRY_COMPARE(tab->property("zoom").toInt(), 80);

    // Sizes are remembered: saved to the settings file, and a new tab (as a
    // new window or a restart would) opens at them rather than the default.
    const auto saved = [] {
        QFile settings(qEnvironmentVariable("OMANTA_SETTINGS_FILE"));
        return settings.open(QIODevice::ReadOnly) ? settings.readAll() : QByteArray();
    };
    QTRY_VERIFY(saved().contains("iconZoom=80"));
    QTest::keyClick(window, Qt::Key_T, Qt::ControlModifier);
    QTRY_VERIFY(window->property("currentTab").value<QObject *>() != tab);
    auto *second = window->property("currentTab").value<QObject *>();
    QTRY_COMPARE(second->property("zoom").toInt(), 80);
    QTest::keyClick(window, Qt::Key_W, Qt::ControlModifier);
    QTRY_VERIFY(window->property("currentTab").value<QObject *>() == tab);

    QTest::keyClick(window, Qt::Key_0, Qt::ControlModifier);
    QTRY_COMPARE(tab->property("zoom").toInt(), 64);
}

// The drag card as Drag.imageSource loads it: the id QQuickPixmap derives
// from the URL, handed to the engine's dragcard provider.
static QImage dragCard(QQuickWindow *window, QQuickItem *drag)
{
    const QUrl url = drag->property("previewUrl").toUrl();
    if (url.scheme() != QLatin1String("image") || url.host() != QLatin1String("dragcard"))
        return {};
    auto *provider = static_cast<QQuickImageProvider *>(
        qmlEngine(drag)->imageProvider(QStringLiteral("dragcard")));
    const QString id = url.toString(QUrl::RemoveScheme | QUrl::RemoveAuthority).mid(1);
    QSize size;
    QImage image = provider->requestPixmap(id, &size, QSize()).toImage();
    if (image.size() != size)
        return {};
    // Drawn for the window's scale, as the grab it replaced was.
    if (!qFuzzyCompare(image.devicePixelRatio(), window->devicePixelRatio()))
        return {};
    return image;
}

static void checkDragPreviews(QQuickWindow *window, QQuickItem *tab,
                              const TempTree &tree, const QStringList &names,
                              const QColor &thumbnailColor = {})
{
    const QString path = tree.filePath(names.first());
    const int pressDelay = QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1;
    for (const QString &mode : {QStringLiteral("list"), QStringLiteral("icon")}) {
        tab->setProperty("viewMode", mode);
        if (thumbnailColor.isValid()) {
            // Match the drag's thumbnail request so it can reuse a ready
            // image, avoiding dependence on the decoder's scheduling speed.
            QVERIFY(QMetaObject::invokeMethod(tab, "setZoom", Q_ARG(QVariant, 36)));
        }
        QTRY_VERIFY(findFileRow(tab, path));
        auto *row = findFileRow(tab, path);
        if (thumbnailColor.isValid()) {
            QTRY_VERIFY(findItem(row, "previewPath", path));
            QTRY_COMPARE(findItem(row, "previewPath", path)->property("status").toInt(), 1);
        }
        QTRY_VERIFY(findItem(row, "ready", false));
        auto *drag = findItem(row, "ready", false);
        for (bool multiple : {false, true}) {
            QVERIFY(QMetaObject::invokeMethod(tab, multiple ? "selectAll" : "clearSelection"));
            // In grid view the centre is within the icon/label hit area;
            // in list view it lands in the row, away from its expander.
            const QPoint point = row->mapToScene(QPointF(row->width() / 2, row->height() / 2)).toPoint();
            QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, point, pressDelay);
            QTRY_VERIFY(drag->property("ready").toBool());
            QCOMPARE(drag->property("itemCount").toInt(), multiple ? names.size() : 1);
            const auto data = drag->property("mimeData").value<QJSValue>().toVariant().toMap();
            Platform platform;
            const QStringList paths = invoke(tab, "selectedPaths").toStringList();
            QCOMPARE(data.value("text/uri-list").toString(), platform.uriList(paths));
            QCOMPARE(paths.size(), multiple ? names.size() : 1);

            const QImage image = dragCard(window, drag);
            QVERIFY(!image.isNull());
            const qreal scale = window->devicePixelRatio();
            QVERIFY(image.width() <= 300 * scale);
            QCOMPARE(image.height(), qRound(56 * scale));
            // The card itself is painted, not left transparent.
            QVERIFY(image.pixelColor(image.width() / 2, image.height() / 2).alpha() > 0);
            if (thumbnailColor.isValid())
                QCOMPARE(image.pixelColor(qRound(28 * scale), qRound(28 * scale)), thumbnailColor);
            const QString screenshot = qEnvironmentVariable("OMANTA_TEST_DRAG_SCREENSHOT");
            if (!screenshot.isEmpty())
                QVERIFY(image.save(screenshot + "-" + mode + (multiple ? "-multi.png" : "-single.png")));

            QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, point);
            QTRY_VERIFY(!drag->property("ready").toBool());
            QVERIFY(drag->property("previewUrl").toUrl().isEmpty());
        }

        // A press released without a drag must not leave a stale preview
        // ready for the next press (or start a late drag).
        const QPoint point = row->mapToScene(QPointF(row->width() / 2, row->height() / 2)).toPoint();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, point, pressDelay);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, point);
        QTest::qWait(100);
        QVERIFY(!drag->property("ready").toBool());
    }
}


static void checkLiveSelection(QQuickWindow *window, QQuickItem *tab, Settings *settings)
{
    for (const QString &mode : {QStringLiteral("list"), QStringLiteral("icon"), QStringLiteral("tree")}) {
        TempTree tree;
        tree.writeFile("a");
        tree.writeFile("__proto__");
        tree.writeFile("z");
        settings->setUseTreeView(mode == "tree");
        tab->setProperty("viewMode", mode == "icon" ? "icon" : "list");
        tab->setProperty("path", tree.path());
        QTRY_COMPARE(window->property("visibleCount").toInt(), 3);
        QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, "a")));
        tab->setProperty("currentIndex", tab->property("anchorIndex"));
        const auto currentName = [&] {
            auto *files = tab->property("files").value<QObject *>();
            QVariant value;
            QMetaObject::invokeMethod(files, "valueAt", Q_RETURN_ARG(QVariant, value),
                Q_ARG(int, tab->property("currentIndex").toInt()), Q_ARG(QString, QString("name")));
            return value.toString();
        };
        QCOMPARE(currentName(), QStringLiteral("a"));
        tab->setProperty("sortDescending", true);
        QTRY_COMPARE(currentName(), QStringLiteral("a"));
        tree.writeFile("b");
        QTRY_COMPARE(window->property("visibleCount").toInt(), 4);
        QCOMPARE(currentName(), QStringLiteral("a"));
        QVERIFY(QFile::remove(tree.filePath("z")));
        QTRY_COMPARE(window->property("visibleCount").toInt(), 3);
        QCOMPARE(currentName(), QStringLiteral("a"));
        QCOMPARE(invoke(tab, "selectedPaths").toStringList(), QStringList{tree.filePath("a")});
        QVERIFY(QMetaObject::invokeMethod(tab, "toggleSelection", Q_ARG(QVariant, "__proto__")));
        QCOMPARE(tab->property("selectionCount").toInt(), 2);
        QVERIFY(QFile::remove(tree.filePath("a")));
        QTRY_COMPARE(window->property("visibleCount").toInt(), 2);
        QTRY_COMPARE(tab->property("selectionCount").toInt(), 1);
        QCOMPARE(tab->property("currentIndex").toInt(), -1);
        QCOMPARE(invoke(tab, "selectedPaths").toStringList(), QStringList{tree.filePath("__proto__")});
        QVERIFY(QFile::remove(tree.filePath("__proto__")));
        QTRY_COMPARE(window->property("visibleCount").toInt(), 1);
        QTRY_COMPARE(tab->property("selectionCount").toInt(), 0);
        QCOMPARE(tab->property("anchorIndex").toInt(), -1);
        QCOMPARE(tab->property("statusText").toString(), QStringLiteral("1 item"));
        tab->setProperty("sortDescending", false);
    }
    settings->setUseTreeView(false);
}

static void checkTrashFallback(QQmlApplicationEngine &engine, QObject *window, QQuickItem *tab)
{
    TempTree tree;
    const QString selected = tree.writeFile("selected");
    const QString copying = tree.writeFile("copying");
    tab->setProperty("path", tree.path());
    QTRY_COMPARE(window->property("visibleCount").toInt(), 2);
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, "selected")));
    QObject *dialog = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (child->property("message").toString() == "These files can't be moved to the trash.")
            dialog = child;
    }
    QVERIFY(dialog);
    auto *ops = engine.singletonInstance<FileOperations *>("Omanta", "FileOperations");
    QVERIFY(ops);
    ops->copy({copying}, "omanta-test-unsupported://host/destination");
    QTRY_VERIFY(!ops->busy());
    QVERIFY(!ops->lastError().isEmpty());
    QVERIFY(!dialog->property("visible").toBool());
    const QString unsupported = "omanta-test-unsupported://host/original";
    QObject otherWindow;
    ops->trash({unsupported}, &otherWindow);
    QTRY_VERIFY(!ops->busy());
    QVERIFY(!dialog->property("visible").toBool());
    ops->trash({unsupported}, window);
    QTRY_VERIFY(!ops->busy());
    QTRY_VERIFY(dialog->property("visible").toBool());
    const QVariant pending = dialog->property("pending");
    QCOMPARE(pending.metaType() == QMetaType::fromType<QJSValue>()
        ? pending.value<QJSValue>().toVariant().toStringList() : pending.toStringList(),
        QStringList{unsupported});
    QVERIFY(QMetaObject::invokeMethod(dialog, "close"));
    QVERIFY(QFileInfo::exists(selected));
    QVERIFY(QFileInfo::exists(copying));
}

// GitHub #6: the information and settings dialogs close from the mouse too —
// their ✕, or a press on the dimmed window around them. A dialog that takes
// input keeps Escape and its own buttons, so a stray click can't discard it.
static QObject *findDialog(QObject *window, const char *type)
{
    for (QObject *child : window->findChildren<QObject *>()) {
        if (QByteArray(child->metaObject()->className()).startsWith(type))
            return child;
    }
    return nullptr;
}

static void checkDialogsCloseByMouse(QQuickWindow *window)
{
    const QPoint outside(4, window->height() - 4);
    for (const char *type : {"AboutDialog", "PreferencesDialog", "ShortcutsDialog",
                             "VisibleColumnsDialog"}) {
        QObject *dialog = findDialog(window, type);
        QVERIFY2(dialog, type);
        auto *close = qobject_cast<QQuickItem *>(dialog->property("closeButton").value<QObject *>());
        QVERIFY2(close, type);

        QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
        QTRY_VERIFY2(dialog->property("opened").toBool(), type);
        QVERIFY2(close->isVisible(), type);
        const QPointF corner = close->mapToScene(QPointF(close->width() / 2, close->height() / 2));
        auto *background = qobject_cast<QQuickItem *>(dialog->property("background").value<QObject *>());
        const QRectF frame(background->mapToScene(QPointF(0, 0)), background->size());
        QVERIFY2(frame.contains(corner), type); // inside the dialog, not off in the dim
        QVERIFY2(corner.x() > frame.center().x() && corner.y() < frame.center().y(), type);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, corner.toPoint());
        QTRY_VERIFY2(!dialog->property("visible").toBool(), type);

        QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
        QTRY_VERIFY2(dialog->property("opened").toBool(), type);
        QVERIFY2(!frame.contains(outside), type);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, outside);
        QTRY_VERIFY2(!dialog->property("visible").toBool(), type);
    }

    QObject *confirm = findDialog(window, "ConfirmDialog");
    QVERIFY(confirm);
    QVERIFY(QMetaObject::invokeMethod(confirm, "open"));
    QTRY_VERIFY(confirm->property("opened").toBool());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, outside);
    QTest::qWait(50);
    QVERIFY(confirm->property("visible").toBool());
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!confirm->property("visible").toBool());
}

// GitHub #5: wide, F9 (toggleSidebar) flips the saved setting; narrow, the
// sidebar hides itself and toggling slides it over the files without touching
// the setting, and picking a place, a press on the dimmed files or Escape
// slides it away again.
static void checkSidebarNarrowing(QQuickWindow *window, Settings *settings)
{
    const auto visible = [window] { return window->property("sidebarVisible").toBool(); };
    const auto overlay = [window] { return window->property("sidebarOverlayOpen").toBool(); };
    QObject *sidebar = findDialog(window, "Sidebar");
    QVERIFY(sidebar);
    const QSize wide = window->size();
    QVERIFY(wide.width() >= 720);
    QVERIFY(visible());
    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    QVERIFY(!visible());
    QCOMPARE(settings->showSidebar(), false);
    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    QVERIFY(visible());
    QCOMPARE(settings->showSidebar(), true);

    window->resize(600, wide.height());
    QTRY_VERIFY(window->property("sidebarNarrow").toBool());
    QVERIFY(!visible());
    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    QVERIFY(visible() && overlay());
    QCOMPARE(settings->showSidebar(), true);
    const QString path = window->property("currentPath").toString();
    QVERIFY(QMetaObject::invokeMethod(sidebar, "navigateRequested", Q_ARG(QString, path)));
    QVERIFY(!overlay());

    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    QVERIFY(overlay());
    QTest::qWait(250); // let the slide finish
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      QPoint(window->width() - 40, window->height() / 2));
    QTRY_VERIFY(!overlay());

    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    QVERIFY(overlay());
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!overlay());

    // Opened while narrow, then widened: back to the saved setting.
    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    window->resize(wide);
    QTRY_VERIFY(!window->property("sidebarNarrow").toBool());
    QVERIFY(!overlay());
    QVERIFY(visible());
}

static void checkSortRemembered(QObject *window, QQuickItem *tab, Settings *settings)
{
    // The sort chosen in a tab (view-options menu, column headers) is saved,
    // so a new tab and the next run start with it instead of A-Z.
    QCOMPARE(tab->property("sortKey").toInt(), int(FileSortFilterModel::ByName));
    QCOMPARE(tab->property("sortDescending").toBool(), false);
    QVERIFY(QMetaObject::invokeMethod(tab, "setSort", Q_ARG(QVariant, int(FileSortFilterModel::ByModified))));
    QVERIFY(QMetaObject::invokeMethod(tab, "setSort", Q_ARG(QVariant, int(FileSortFilterModel::ByModified))));
    QCOMPARE(tab->property("sortDescending").toBool(), true);
    QCOMPARE(settings->sortOrder(), QStringLiteral("modified"));
    QCOMPARE(settings->sortReversed(), true);

    const QString path = window->property("currentPath").toString();
    QVERIFY(QMetaObject::invokeMethod(window, "addTab", Q_ARG(QVariant, path), Q_ARG(QVariant, QString())));
    QTRY_COMPARE(window->property("tabCount").toInt(), 2);
    QTRY_VERIFY(window->property("currentTab").value<QObject *>() != tab);
    QCOMPARE(window->property("sortKey").toInt(), int(FileSortFilterModel::ByModified));
    QCOMPARE(window->property("sortDescending").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(window, "closeTab", Q_ARG(QVariant, 1)));
    QTRY_COMPARE(window->property("tabCount").toInt(), 1);

    // Back to the default so later checks see A-Z.
    QVERIFY(QMetaObject::invokeMethod(tab, "setSort", Q_ARG(QVariant, int(FileSortFilterModel::ByName))));
    QCOMPARE(settings->sortOrder(), QStringLiteral("name"));
    QCOMPARE(settings->sortReversed(), false);
}

static void collectItems(QQuickItem *item, const char *property, const QVariant &value,
                         QList<QQuickItem *> &found)
{
    if (item->property(property) == value)
        found.append(item);
    for (QQuickItem *child : item->childItems())
        collectItems(child, property, value, found);
}

// Disabled menu entries must look disabled: with nothing selected, Cut is
// off and New Folder is on, and the two must not share a text colour.
static void checkDisabledMenuItemsDim(QQuickWindow *window, QQuickItem *tab, const QString &folder)
{
    QObject *menu = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (child->objectName() == QLatin1String("contextMenu"))
            menu = child;
    }
    QVERIFY(menu);
    const QString before = tab->property("path").toString();
    QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, folder)));
    QTRY_COMPARE(tab->property("path").toString(), folder);
    QVERIFY(QMetaObject::invokeMethod(tab, "clearSelection"));
    QVERIFY(QMetaObject::invokeMethod(menu, "popup"));
    QTRY_VERIFY(menu->property("opened").toBool());

    auto entry = [menu](const QString &text) -> QQuickItem * {
        const int count = menu->property("count").toInt();
        for (int i = 0; i < count; ++i) {
            QQuickItem *item = nullptr;
            QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
            if (item && item->property("text").toString() == text)
                return item;
        }
        return nullptr;
    };
    QQuickItem *cut = entry(QStringLiteral("Cut"));
    QQuickItem *newFolder = entry(QStringLiteral("New Folder"));
    QVERIFY(cut && newFolder);
    QVERIFY(!cut->isEnabled());
    QVERIFY(newFolder->isEnabled());
    auto colour = [](QQuickItem *item) {
        auto *label = item->property("contentItem").value<QQuickItem *>();
        return label ? label->property("color").value<QColor>() : QColor();
    };
    const QColor on = colour(newFolder);
    const QColor off = colour(cut);
    QVERIFY(on.isValid() && off.isValid());
    QVERIFY2(on != off, qPrintable(off.name()));

    QVERIFY(QMetaObject::invokeMethod(menu, "close"));
    QTRY_VERIFY(!menu->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, before)));
    QTRY_COMPARE(tab->property("path").toString(), before);
}

// GitHub #28: the header's + button asks for a new folder's name, and
// greys out where New Folder would do nothing (the virtual views).
static void checkNewFolderButton(QQuickWindow *window, QQuickItem *tab, const QString &folder)
{
    auto *button = findItem(window->contentItem(), "objectName", QStringLiteral("newFolderButton"));
    QVERIFY(button);
    QObject *prompt = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (QByteArray(child->metaObject()->className()).startsWith("PromptDialog")
            && child->property("prompt").toString() == QStringLiteral("Name for the new folder"))
            prompt = child;
    }
    QVERIFY(prompt);

    const QString before = tab->property("path").toString();
    QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, folder)));
    QTRY_VERIFY(button->isEnabled());
    const QPointF centre = button->mapToScene(QPointF(button->width() / 2, button->height() / 2));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre.toPoint());
    QTRY_VERIFY(prompt->property("opened").toBool());
    QCOMPARE(prompt->property("initialText").toString(), QStringLiteral("New Folder"));
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!prompt->property("visible").toBool());

    QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, QStringLiteral("starred:///"))));
    QTRY_VERIFY(!button->isEnabled());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre.toPoint());
    QTest::qWait(100);
    QVERIFY(!prompt->property("visible").toBool());

    QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, before)));
    QTRY_COMPARE(tab->property("path").toString(), before);
}

// GitHub #10: clicking the path bar's empty space types a path — in a folder
// and in Starred, where the one crumb leaves the bar nearly all empty.
static void checkPathBarClickEdits(QQuickWindow *window, QQuickItem *tab, const QString &folder)
{
    auto *bar = findItem(window->contentItem(), "objectName", QStringLiteral("pathBar"));
    QVERIFY(bar);
    auto *blank = findItem(bar, "objectName", QStringLiteral("pathBarBlank"));
    QVERIFY(blank);
    const QString before = tab->property("path").toString();
    for (const QString &place : {folder, QStringLiteral("starred:///")}) {
        QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, place)));
        QTRY_COMPARE(bar->property("path").toString(), place);
        QVERIFY(!bar->property("editing").toBool());
        // Just inside the bar's right end, left of the kebab: past the crumbs.
        const QPointF end = bar->mapToScene(QPointF(bar->width() - 40, bar->height() / 2));
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, end.toPoint());
        QTRY_VERIFY2(bar->property("editing").toBool(), qPrintable(place));
        QCOMPARE(tab->property("path").toString(), place); // edited, not navigated
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!bar->property("editing").toBool());
    }
    QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, before)));
    QTRY_COMPARE(bar->property("path").toString(), before);
}

// Reported by email 2026-09-27: a long name and its copy were
// indistinguishable. One selected item is named in the status line, and in
// the icon view its whole name is shown over the cells below; a
// multi-selection keeps the count and shows no overlay.
static void checkSelectedNameShown(QQuickItem *tab, const QString &longName, const QString &other)
{
    const auto fullNames = [tab] {
        QList<QQuickItem *> all;
        collectItems(tab, "objectName", QStringLiteral("fullName"), all);
        QList<QQuickItem *> shown;
        for (QQuickItem *item : all) {
            if (item->isVisible())
                shown.append(item);
        }
        return shown;
    };
    tab->setProperty("viewMode", "icon");
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, longName)));
    const QString status = tab->property("statusText").toString();
    QVERIFY2(status.startsWith(QStringLiteral("“") + longName + QStringLiteral("” selected (")),
             qPrintable(status));
    QTRY_COMPARE(fullNames().size(), 1);

    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, other)));
    QTRY_COMPARE(fullNames().size(), 0); // short name: nothing to expand
    QVERIFY(tab->property("statusText").toString().startsWith(QStringLiteral("“") + other));

    QVERIFY(QMetaObject::invokeMethod(tab, "selectAll"));
    QVERIFY(tab->property("statusText").toString().endsWith(QStringLiteral(" selected")));
    QTRY_COMPARE(fullNames().size(), 0);
    QVERIFY(QMetaObject::invokeMethod(tab, "clearSelection"));
    tab->setProperty("viewMode", "list");
}

static void checkMountQuestion(QQuickWindow *window)
{
    auto *mounter = window->findChild<Mounter *>();
    QVERIFY(mounter);
    GMountOperation *operation = mounter->createOperation();
    int reply = -1;
    const auto cleanup = qScopeGuard([&] {
        g_signal_handlers_disconnect_by_data(operation, &reply);
        g_object_unref(operation);
    });
    g_signal_connect(operation, "reply", G_CALLBACK(+[](GMountOperation *, GMountOperationResult result,
                                                        gpointer data) {
        *static_cast<int *>(data) = int(result);
    }), &reply);
    const char *choices[] = {"Reject test host", "Trust test host", nullptr};
    g_signal_emit_by_name(operation, "ask-question", "Verify <untrusted> host fingerprint", choices);
    QTRY_VERIFY(findItem(window->contentItem(), "text", QString("Trust test host")));
    auto *button = findItem(window->contentItem(), "text", QString("Trust test host"));
    QTRY_VERIFY(button->isVisible());
    QTest::qWait(20);
    QCOMPARE(reply, -1); // no trust decision until the user acts
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_COMPARE(reply, int(G_MOUNT_OPERATION_ABORTED));
    QTRY_VERIFY(!button->isVisible());
    reply = -1;
    g_signal_emit_by_name(operation, "ask-question", "Verify <untrusted> host fingerprint", choices);
    QTRY_VERIFY(findItem(window->contentItem(), "text", QString("Trust test host")));
    button = findItem(window->contentItem(), "text", QString("Trust test host"));
    QTRY_VERIFY(button->isVisible());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
        button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint());
    QTRY_COMPARE(reply, int(G_MOUNT_OPERATION_HANDLED));
    QCOMPARE(g_mount_operation_get_choice(operation), 1);
    QTRY_VERIFY(!button->isVisible());

    reply = -1;
    g_signal_emit_by_name(operation, "ask-question", "Device disappeared", choices);
    QTRY_VERIFY(findItem(window->contentItem(), "text", QString("Trust test host")));
    button = findItem(window->contentItem(), "text", QString("Trust test host"));
    QTRY_VERIFY(button->isVisible());
    g_signal_emit_by_name(operation, "aborted");
    QTRY_VERIFY(!button->isVisible());
    QCOMPARE(reply, -1);

    g_signal_emit_by_name(operation, "ask-password", "Password", "user", "", G_ASK_PASSWORD_NEED_PASSWORD);
    auto *password = findItem(window->contentItem(), "placeholderText", QString("Password"));
    QVERIFY(password);
    QTRY_VERIFY(password->isVisible());
    password->setProperty("text", "temporary-secret");
    g_signal_emit_by_name(operation, "aborted");
    QTRY_VERIFY(!password->isVisible());
    QCOMPARE(password->property("text").toString(), QString());
    QCOMPARE(reply, -1);
    // Both aborts release the state, allowing the next real prompt to work.
    g_signal_emit_by_name(operation, "ask-password", "Password", "user", "", G_ASK_PASSWORD_NEED_PASSWORD);
    QTRY_VERIFY(password->isVisible());
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_COMPARE(reply, int(G_MOUNT_OPERATION_ABORTED));
}

void TestQmlViews::selectionAndVirtualDelegates()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QStringList names{QStringLiteral("selected-") + QString(160, QLatin1Char('a')) + ".txt",
                            "constructor", "toString", "__proto__"};
    for (const QString &name : names)
        tree.writeFile(name);
    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_COMPARE(window->property("visibleCount").toInt(), 4);
    for (const QString &name : names) {
        QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, name)));
        QCOMPARE(tab->property("selectionCount").toInt(), 1);
        QCOMPARE(invoke(tab, "selectedPaths").toStringList(), QStringList{tree.filePath(name)});
        QCOMPARE(invoke(tab, "selectedItems").toList().size(), 1);
        QVERIFY(QMetaObject::invokeMethod(tab, "toggleSelection", Q_ARG(QVariant, name)));
        QCOMPARE(tab->property("selectionCount").toInt(), 0);
        QVERIFY(invoke(tab, "selectedPaths").toStringList().isEmpty());
    }
    QVERIFY(QMetaObject::invokeMethod(tab, "selectAll"));
    QCOMPARE(tab->property("selectionCount").toInt(), 4);
    QCOMPARE(invoke(tab, "selectedPaths").toStringList().size(), 4);
    QVERIFY(QMetaObject::invokeMethod(tab, "clearSelection"));
    QVERIFY(invoke(tab, "selectedPaths").toStringList().isEmpty());

    checkSelectedNameShown(tab, names.first(), names.at(1));
    if (QTest::currentTestFailed())
        return;
    checkListIconSizing(qobject_cast<QQuickWindow *>(window), tab, tree, names);
    if (QTest::currentTestFailed())
        return;
    checkDragPreviews(qobject_cast<QQuickWindow *>(window), tab, tree, names);
    if (QTest::currentTestFailed())
        return;

    TempTree photos;
    const QColor thumbnailColor("#31c983");
    QImage photo(80, 40, QImage::Format_RGB32);
    photo.fill(thumbnailColor);
    QVERIFY(photo.save(photos.filePath("photo.png")));
    photos.writeFile("other.txt");
    tab->setProperty("path", photos.path());
    QTRY_COMPARE(window->property("visibleCount").toInt(), 2);
    checkDragPreviews(qobject_cast<QQuickWindow *>(window), tab, photos,
                      {"photo.png", "other.txt"}, thumbnailColor);
    if (QTest::currentTestFailed())
        return;

    const QString selected = tree.filePath(names.first());
    auto *stars = engine.singletonInstance<StarredStore *>("Omanta", "StarredStore");
    auto *servers = engine.singletonInstance<ServerStore *>("Omanta", "ServerStore");
    QVERIFY(stars);
    QVERIFY(servers);
    stars->star({selected});
    const QString server = QStringLiteral("sftp://example.invalid/share");
    servers->add(server);
    for (const QString &mode : {QStringLiteral("icon"), QStringLiteral("list")}) {
        tab->setProperty("viewMode", mode);
        tab->setProperty("path", tree.path());
        tab->setProperty("searchQuery", "selected");
        QTRY_VERIFY_WITH_TIMEOUT(!tab->property("searching").toBool()
            && window->property("visibleCount").toInt() == 1, 10000);
        QTRY_VERIFY(findFileRow(tab, selected));
        tab->setProperty("searchQuery", "");
        tab->setProperty("path", "starred:///");
        QTRY_COMPARE(window->property("visibleCount").toInt(), 1);
        QTRY_VERIFY(findFileRow(tab, selected));
        tab->setProperty("path", "network:///");
        QTRY_VERIFY(window->property("visibleCount").toInt() >= 1);
        QTRY_VERIFY(findFileRow(tab, server));
    }
    tab->setProperty("searchQuery", "");
    // Show-hidden is a setting (#3): the tab follows it, and a toggle in the
    // tab (Ctrl+H, the menus) writes it back for every tab and the next run.
    auto *settings = engine.singletonInstance<Settings *>("Omanta", "Settings");
    QVERIFY(settings);
    QCOMPARE(tab->property("showHidden").toBool(), false);
    settings->setShowHiddenFiles(true);
    QTRY_COMPARE(tab->property("showHidden").toBool(), true);
    tab->setProperty("showHidden", false);
    QCOMPARE(settings->showHiddenFiles(), false);
    settings->setShowHiddenFiles(true); // still following after its own write
    QTRY_COMPARE(tab->property("showHidden").toBool(), true);
    settings->setShowHiddenFiles(false);
    QTRY_COMPARE(tab->property("showHidden").toBool(), false);
    checkSidebarNarrowing(qobject_cast<QQuickWindow *>(window), settings);
    if (QTest::currentTestFailed())
        return;
    checkSortRemembered(window, tab, settings);
    if (QTest::currentTestFailed())
        return;
    checkDialogsCloseByMouse(qobject_cast<QQuickWindow *>(window));
    if (QTest::currentTestFailed())
        return;
    checkPathBarClickEdits(qobject_cast<QQuickWindow *>(window), tab, tree.path());
    if (QTest::currentTestFailed())
        return;
    checkNewFolderButton(qobject_cast<QQuickWindow *>(window), tab, tree.path());
    if (QTest::currentTestFailed())
        return;
    checkDisabledMenuItemsDim(qobject_cast<QQuickWindow *>(window), tab, tree.path());
    if (QTest::currentTestFailed())
        return;
    checkMountQuestion(qobject_cast<QQuickWindow *>(window));
    if (QTest::currentTestFailed())
        return;
    checkTrashFallback(engine, window, tab);
    if (QTest::currentTestFailed())
        return;
    checkLiveSelection(qobject_cast<QQuickWindow *>(window), tab,
                       engine.singletonInstance<Settings *>("Omanta", "Settings"));

}

void TestQmlViews::emptyTrashRefreshesOpenViews()
{
    if (qEnvironmentVariable("OMANTA_TEST_TRASH_SANDBOX") != QLatin1String("1")) {
        const QString bwrap = QStandardPaths::findExecutable("bwrap");
        if (bwrap.isEmpty() || !QFileInfo::exists("/usr/lib/gvfsd-trash"))
            QSKIP("The isolated Trash integration test requires bubblewrap and gvfs");

        // Empty Trash must never touch the developer's files. The child gets
        // a fresh filesystem, home, runtime directory and private D-Bus/GVfs.
        QProcess child;
        child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(bwrap, {
            "--unshare-all", "--die-with-parent",
            "--ro-bind", "/usr", "/usr", "--ro-bind", "/etc", "/etc",
            "--symlink", "usr/bin", "/bin", "--symlink", "usr/lib", "/lib",
            "--symlink", "usr/lib", "/lib64", "--proc", "/proc", "--dev", "/dev",
            "--tmpfs", "/tmp", "--dir", "/omanta-test-home", "--dir", "/run/test",
            "--setenv", "HOME", "/omanta-test-home",
            "--setenv", "XDG_DATA_HOME", "/omanta-test-home/.local/share",
            "--setenv", "XDG_CONFIG_HOME", "/omanta-test-home/.config",
            "--setenv", "XDG_CACHE_HOME", "/omanta-test-home/.cache",
            "--setenv", "XDG_RUNTIME_DIR", "/run/test",
            "--setenv", "OMANTA_TEST_TRASH_SANDBOX", "1",
            "--setenv", "QT_QPA_PLATFORM", "offscreen",
            "--unsetenv", "QT_QPA_PLATFORMTHEME",
            "--unsetenv", "DISPLAY", "--unsetenv", "WAYLAND_DISPLAY",
            "--setenv", "QT_QUICK_BACKEND", "software",
            "--ro-bind", QCoreApplication::applicationFilePath(), "/test",
            "--chdir", "/omanta-test-home",
            "dbus-run-session", "--", "/test", "emptyTrashRefreshesOpenViews"
        });
        QVERIFY(child.waitForStarted());
        QVERIFY(child.waitForFinished(30000));
        const QByteArray output = child.readAll();
        if (child.exitStatus() != QProcess::NormalExit || child.exitCode() != 0)
            qWarning().noquote() << output;
        QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
                 output.right(2500).constData());
        return;
    }

    QCOMPARE(QDir::homePath(), QStringLiteral("/omanta-test-home"));
    QVERIFY(QDir().mkpath(QDir::homePath() + "/.local/share/Trash/files"));
    QVERIFY(QDir().mkpath(QDir::homePath() + "/.local/share/Trash/info"));
    // The original bug calls g_file_get_child(trash, "/") for the root's
    // attribute notification, then leaves the removal batch unfinished.
    g_log_set_always_fatal(G_LOG_LEVEL_CRITICAL);
    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(QStringLiteral("trash:///"));
    QList<QQuickWindow *> windows;
    for (QObject *child : application.children()) {
        if (auto *window = qobject_cast<QQuickWindow *>(child))
            windows << window;
    }
    QCOMPARE(windows.size(), 1);
    auto *window = windows.first();
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    auto *model = tab->findChild<DirectoryModel *>();
    QVERIFY(model);
    QTRY_VERIFY(!model->loading());
    QVERIFY2(model->errorMessage().isEmpty(), qPrintable(model->errorMessage()));
    QCOMPARE(model->count(), 0);
    QSignalSpy resets(model, &QAbstractItemModel::modelReset);
    auto *ops = engine.singletonInstance<FileOperations *>("Omanta", "FileOperations");
    auto *settings = engine.singletonInstance<Settings *>("Omanta", "Settings");
    QVERIFY(ops);
    QVERIFY(settings);
    QObject *confirmation = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (child->property("confirmText").toString() == QLatin1String("Empty Trash")) {
            confirmation = child;
            break;
        }
    }
    QVERIFY(confirmation);

    for (const QString &mode : {QStringLiteral("list"), QStringLiteral("icon"), QStringLiteral("tree")}) {
        settings->setUseTreeView(mode == QLatin1String("tree"));
        tab->setProperty("viewMode", mode == QLatin1String("icon") ? "icon" : "list");
        TempTree tree(TempTree::UnderHome);
        const QString first = tree.writeFile("first.txt");
        const QString second = tree.writeFile("with spaces.txt");
        tree.writeFile("folder/child.txt");
        ops->trash({first, second, tree.filePath("folder")});
        QTRY_VERIFY(!ops->busy());
        QVERIFY2(ops->lastError().isEmpty(), qPrintable(ops->lastError()));
        QTRY_COMPARE(window->property("visibleCount").toInt(), 3);

        QVERIFY(QMetaObject::invokeMethod(tab, "selectAll"));
        QCOMPARE(tab->property("selectionCount").toInt(), 3);
        QVERIFY(QMetaObject::invokeMethod(confirmation, "open"));
        QTRY_VERIFY(confirmation->property("visible").toBool());
        auto *button = findItem(window->contentItem(), "text", QStringLiteral("Empty Trash"));
        QVERIFY(button);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
            button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint());
        QTRY_VERIFY(!confirmation->property("visible").toBool());
        QTRY_VERIFY(!ops->busy());
        QVERIFY2(ops->lastError().isEmpty(), qPrintable(ops->lastError()));
        QTRY_COMPARE(model->count(), 0);
        QTRY_COMPARE(window->property("visibleCount").toInt(), 0);
        QCOMPARE(tab->property("path").toString(), QStringLiteral("trash:///"));
        QTRY_COMPARE(tab->property("selectionCount").toInt(), 0);
        QCOMPARE(tab->property("statusText").toString(), QStringLiteral("0 items"));
        QCOMPARE(resets.count(), 0);
    }
}

// The file chooser window as the portal creates it: a request in, exactly
// one answer out. Dimmed (ruled-out) files cannot be picked; Save offers the
// suggested name and answers with a path in the folder being viewed.
static QVariant plain(const QVariant &value)
{
    return value.metaType() == QMetaType::fromType<QJSValue>()
        ? value.value<QJSValue>().toVariant() : value;
}

static bool dims(QObject *pane, const QString &name, const QString &type)
{
    QVariant result;
    QMetaObject::invokeMethod(pane, "pickerDims", Q_RETURN_ARG(QVariant, result),
                              Q_ARG(QVariant, name), Q_ARG(QVariant, type), Q_ARG(QVariant, false));
    return result.toBool();
}

static QObject *createPicker(QQmlEngine &engine, const QVariantMap &request)
{
    QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Omanta/qml/FilePicker.qml")));
    if (component.isError()) {
        qWarning() << component.errors();
        return nullptr;
    }
    QObject *window = component.createWithInitialProperties({ { QStringLiteral("request"), request } });
    if (window)
        QQmlEngine::setObjectOwnership(window, QQmlEngine::CppOwnership);
    return window;
}

void TestQmlViews::filePickerAnswers()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"
                                            "|ReferenceError|Binding loop"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString image = tree.writeFile("beach.jpg");
    tree.writeFile("notes.txt");
    QVERIFY(QDir().mkpath(tree.filePath("scans")));

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);

    const QVariantList images{ QVariantMap{
        { "name", "Images" },
        { "rules", QVariantList{ QVariantMap{ { "type", 0u }, { "pattern", "*.jpg" } } } } } };

    // ---- open: one file, through the Images filter
    std::unique_ptr<QObject> open(createPicker(engine, {
        { "mode", "open" }, { "title", "Open Image" }, { "appName", "Test App" },
        { "filters", images }, { "filterIndex", 0 }, { "folder", tree.path() } }));
    QVERIFY(open);
    QCOMPARE(open->property("title").toString(), QStringLiteral("Open Image — Test App"));
    auto *pane = open->findChild<QQuickItem *>(QStringLiteral("pickerPane"));
    QVERIFY(pane);
    QTRY_COMPARE(pane->property("files").value<QObject *>()->property("count").toInt(), 3);
    QSignalSpy finished(open.get(), SIGNAL(finished(bool,QVariant,int,QVariant)));

    QVERIFY(dims(pane, "notes.txt", "text/plain"));
    QVERIFY(!dims(pane, "beach.jpg", "image/jpeg"));

    // Every column on, in a list squeezed beside the preview: the names keep
    // their room and the columns that do not fit drop off the right. The bug
    // this guards handed Name a negative width and showed no names at all.
    auto *settings = engine.singletonInstance<Settings *>("Omanta", "Settings");
    QVERIFY(settings);
    const QStringList everyColumn{ "name", "size", "type", "owner", "group", "permissions",
                                   "modified", "created", "accessed" };
    settings->setListVisibleColumns(everyColumn);
    QQuickItem *list = nullptr;
    for (QQuickItem *item : pane->findChildren<QQuickItem *>())
        if (item->property("shownColumns").isValid())
            list = item;
    QVERIFY(list);
    QTRY_COMPARE(list->property("listColumns").toStringList(), everyColumn);
    const QStringList shown = plain(list->property("shownColumns")).toStringList();
    QVERIFY(shown.size() < everyColumn.size());
    QCOMPARE(shown.first(), QStringLiteral("name"));
    QCOMPARE(shown, everyColumn.mid(0, shown.size()));
    QVERIFY(list->width() - 20 - list->property("fixedWidth").toReal()
            >= list->property("minNameWidth").toReal());
    QVERIFY(QMetaObject::invokeMethod(pane, "selectOnly", Q_ARG(QVariant, "notes.txt")));
    QTRY_COMPARE(plain(open->property("selectedRows")).toList().size(), 1);
    QVERIFY(!open->property("acceptEnabled").toBool()); // ruled out by the filter
    QVERIFY(QMetaObject::invokeMethod(pane, "selectOnly", Q_ARG(QVariant, "beach.jpg")));
    QTRY_VERIFY(open->property("acceptEnabled").toBool());
    QCOMPARE(open->property("acceptText").toString(), QStringLiteral("Open"));
    QVERIFY(QMetaObject::invokeMethod(open.get(), "accept"));
    QCOMPARE(finished.count(), 1);
    QCOMPARE(finished.at(0).at(0).toBool(), true);
    QCOMPARE(plain(finished.at(0).at(1)).toStringList(), QStringList{ image });
    QCOMPARE(finished.at(0).at(2).toInt(), 0);
    // Closing after the answer must not answer again.
    QVERIFY(QMetaObject::invokeMethod(open.get(), "close"));
    QCOMPARE(finished.count(), 1);

    // ---- save: the suggested name, in the folder being viewed
    std::unique_ptr<QObject> save(createPicker(engine, {
        { "mode", "save" }, { "currentName", "report.pdf" }, { "folder", tree.path() } }));
    QVERIFY(save);
    QSignalSpy saved(save.get(), SIGNAL(finished(bool,QVariant,int,QVariant)));
    QTRY_VERIFY(save->property("acceptEnabled").toBool());
    QCOMPARE(save->property("acceptText").toString(), QStringLiteral("Save"));
    QVERIFY(QMetaObject::invokeMethod(save.get(), "accept"));
    QCOMPARE(saved.count(), 1);
    QCOMPARE(plain(saved.at(0).at(1)).toStringList(),
             QStringList{ tree.filePath("report.pdf") });

    // ---- folder: nothing selected answers with the folder being viewed
    std::unique_ptr<QObject> folder(createPicker(engine, {
        { "mode", "open" }, { "directory", true }, { "folder", tree.path() } }));
    QVERIFY(folder);
    pane = folder->findChild<QQuickItem *>(QStringLiteral("pickerPane"));
    QTRY_COMPARE(pane->property("files").value<QObject *>()->property("count").toInt(), 1); // files hidden
    QSignalSpy chosen(folder.get(), SIGNAL(finished(bool,QVariant,int,QVariant)));
    QVERIFY(QMetaObject::invokeMethod(folder.get(), "accept"));
    QCOMPARE(chosen.count(), 1);
    QCOMPARE(plain(chosen.at(0).at(1)).toStringList(), QStringList{ tree.path() });

    // ---- cancel by closing the window
    std::unique_ptr<QObject> dismissed(createPicker(engine, { { "mode", "open" }, { "folder", tree.path() } }));
    QVERIFY(dismissed);
    QSignalSpy cancelled(dismissed.get(), SIGNAL(finished(bool,QVariant,int,QVariant)));
    QVERIFY(QMetaObject::invokeMethod(dismissed.get(), "close"));
    QCOMPARE(cancelled.count(), 1);
    QCOMPARE(cancelled.at(0).at(0).toBool(), false);
}

QTEST_MAIN(TestQmlViews)
// Copy, then paste: the copied files stay on the clipboard, so they can be
// pasted again (into another folder, or here as a second copy). Only a cut is
// used up by its paste. The bug this guards cleared the clipboard after every
// paste, because paste() passed "from a cut" as true unconditionally.
void TestQmlViews::pasteKeepsCopiedFilesOnClipboard()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString copied = tree.writeFile("source/copied.txt");
    const QString cut = tree.writeFile("source/cut.txt");
    QVERIFY(QDir().mkpath(tree.filePath("target")));

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.filePath("target"));
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    auto *clipboard = engine.singletonInstance<Clipboard *>("Omanta", "Clipboard");
    auto *operations = engine.singletonInstance<QObject *>("Omanta", "FileOperations");
    QVERIFY(clipboard);
    QVERIFY(operations);

    clipboard->copyFiles({copied});
    QVERIFY(QMetaObject::invokeMethod(window, "paste"));
    QTRY_VERIFY(QFileInfo::exists(tree.filePath("target/copied.txt")));
    QTRY_VERIFY(!operations->property("busy").toBool());
    QVERIFY(QFileInfo::exists(copied));
    QCOMPARE(clipboard->paths(), QStringList{copied});
    QVERIFY(!clipboard->isCut());

    // A second paste of the same copy lands too. The name is taken now, so
    // it waits on the conflict dialog; answer Keep both, as a person would.
    QVERIFY(QMetaObject::invokeMethod(window, "paste"));
    QTRY_VERIFY(window->property("pendingTransfer").value<QJSValue>().isObject());
    QVERIFY(QMetaObject::invokeMethod(window, "performTransfer",
                                      Q_ARG(QVariant, int(FileOperations::RenameNew))));
    QTRY_COMPARE(QDir(tree.filePath("target")).entryList(QDir::Files).size(), 2);
    QTRY_VERIFY(!operations->property("busy").toBool());
    QCOMPARE(clipboard->paths(), QStringList{copied});

    clipboard->cutFiles({cut});
    // Reported by email 2026-09-27: a cut looked like a copy until the paste.
    // Cut files are dimmed in both views; a copied one never is.
    QVERIFY(clipboard->isCutPath(cut));
    QVERIFY(!clipboard->isCutPath(copied));
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    const auto dimmed = [tab](const QString &path) {
        QQuickItem *delegate = findFileRow(tab, path);
        if (!delegate)
            return -1;
        for (QQuickItem *child : delegate->childItems()) {
            if (qFuzzyCompare(child->opacity(), 0.5))
                return 1;
        }
        return 0;
    };
    tab->setProperty("path", tree.filePath("source"));
    for (const QString &mode : {QStringLiteral("icon"), QStringLiteral("list")}) {
        tab->setProperty("viewMode", mode);
        QTRY_COMPARE(dimmed(cut), 1);
        QTRY_COMPARE(dimmed(copied), 0);
    }
    tab->setProperty("path", tree.filePath("target"));
    QTRY_COMPARE(tab->property("path").toString(), tree.filePath("target"));
    QVERIFY(QMetaObject::invokeMethod(window, "paste"));
    QTRY_VERIFY(QFileInfo::exists(tree.filePath("target/cut.txt")));
    QTRY_VERIFY(!operations->property("busy").toBool());
    QVERIFY(!QFileInfo::exists(cut));
    QVERIFY(clipboard->paths().isEmpty());
    QVERIFY(!clipboard->isCutPath(cut));
}

// "Move to…" / "Copy to…": the picked folder feeds the same
// transfer flow as paste, clash check included.
void TestQmlViews::moveAndCopyToPickedFolder()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString moved = tree.writeFile("source/moved.txt");
    const QString copied = tree.writeFile("source/copied.txt");
    const QString target = tree.filePath("target");
    QVERIFY(QDir().mkpath(target));

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.filePath("source"));
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    auto *operations = engine.singletonInstance<QObject *>("Omanta", "FileOperations");
    QVERIFY(operations);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_VERIFY(findFileRow(tab, moved));
    QTRY_VERIFY(findFileRow(tab, copied));

    QObject *picker = nullptr;
    const auto pickerLabelled = [&](const QString &label) {
        for (QObject *child : window->findChildren<QObject *>()) {
            if (child->property("acceptLabel").toString() == label)
                return child;
        }
        return static_cast<QObject *>(nullptr);
    };
    const auto pick = [&](const QString &name, bool isMove) {
        QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, name)));
        QVERIFY(QMetaObject::invokeMethod(window, "transferSelectedTo", Q_ARG(QVariant, isMove)));
        QTRY_VERIFY((picker = pickerLabelled(isMove ? QStringLiteral("Move Here")
                                                    : QStringLiteral("Copy Here"))));
        QTRY_VERIFY(picker->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(picker, "picked", Q_ARG(QString, target)));
    };

    pick(QStringLiteral("moved.txt"), true);
    QTRY_VERIFY(QFileInfo::exists(tree.filePath("target/moved.txt")));
    QTRY_VERIFY(!operations->property("busy").toBool());
    QVERIFY(!QFileInfo::exists(moved));

    pick(QStringLiteral("copied.txt"), false);
    QTRY_VERIFY(QFileInfo::exists(tree.filePath("target/copied.txt")));
    QTRY_VERIFY(!operations->property("busy").toBool());
    QVERIFY(QFileInfo::exists(copied));

    // Copying it again clashes, so it waits on the conflict dialog like a
    // paste would; Keep both lands a second copy.
    pick(QStringLiteral("copied.txt"), false);
    QTRY_VERIFY(window->property("pendingTransfer").value<QJSValue>().isObject());
    QVERIFY(QMetaObject::invokeMethod(window, "performTransfer",
                                      Q_ARG(QVariant, int(FileOperations::RenameNew))));
    QTRY_COMPARE(QDir(target).entryList(QDir::Files).size(), 3);
    QTRY_VERIFY(!operations->property("busy").toBool());
}

// "Copy Path": the selected items' paths as plain text, one per line,
// in the order the view shows them.
void TestQmlViews::copyPathPutsSelectionOnClipboard()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString first = tree.writeFile("source/a file.txt");
    const QString second = tree.writeFile("source/b.txt");

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.filePath("source"));
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_VERIFY(findFileRow(tab, first));
    QTRY_VERIFY(findFileRow(tab, second));

    QObject *menu = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (child->objectName() == QLatin1String("contextMenu"))
            menu = child;
    }
    QVERIFY(menu);
    const auto copyPathEntry = [menu]() -> QQuickItem * {
        const int count = menu->property("count").toInt();
        for (int i = 0; i < count; ++i) {
            QQuickItem *item = nullptr;
            QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
            if (item && item->property("text").toString() == QLatin1String("Copy Path"))
                return item;
        }
        return nullptr;
    };
    const auto copyPath = [&]() {
        QVERIFY(QMetaObject::invokeMethod(menu, "popup"));
        QTRY_VERIFY(menu->property("opened").toBool());
        QQuickItem *entry = copyPathEntry();
        QVERIFY(entry);
        QVERIFY(entry->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(entry, "click"));
        QTRY_VERIFY(!menu->property("visible").toBool());
    };

    QGuiApplication::clipboard()->clear();
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("a file.txt"))));
    copyPath();
    QCOMPARE(QGuiApplication::clipboard()->text(), first);

    QVERIFY(QMetaObject::invokeMethod(tab, "selectAll"));
    copyPath();
    QCOMPARE(QGuiApplication::clipboard()->text(), first + QLatin1Char('\n') + second);

    // Nothing selected: the entry is there but off.
    QVERIFY(QMetaObject::invokeMethod(tab, "clearSelection"));
    QVERIFY(QMetaObject::invokeMethod(menu, "popup"));
    QTRY_VERIFY(menu->property("opened").toBool());
    QQuickItem *entry = copyPathEntry();
    QVERIFY(entry);
    QVERIFY(!entry->isEnabled());
    QVERIFY(QMetaObject::invokeMethod(menu, "close"));
}

void TestQmlViews::thumbnailsFollowInPlaceEdits()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());

    // Every edit is stamped with the same whole second: a picture re-saved
    // within the second it was made must still get a fresh preview.
    const QDateTime stamp = QDateTime::currentDateTime().addSecs(-60);
    const auto writePicture = [&](const QString &name, int w, int h) {
        QImage image(w, h, QImage::Format_RGB32);
        image.fill(Qt::darkCyan);
        QVERIFY(image.save(tree.filePath(name), "png"));
        tree.setModified(name, stamp);
    };
    // '#', '%' and '?' would otherwise be read as URL syntax.
    const QStringList names{QStringLiteral("edited.png"),
                            QStringLiteral("shot #1 100% done?.png")};
    for (const QString &name : names)
        writePicture(name, 120, 40);

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_COMPARE(window->property("visibleCount").toInt(), 2);

    // Landscape before the edit, portrait after: the painted shape tells the
    // old picture from the new one without reading pixels back.
    // Visible only: a view mode switch leaves the old view's delegates in
    // the tree until the Loader's deferred delete runs.
    const auto preview = [&](const QString &name) {
        const std::function<QQuickItem *(QQuickItem *)> find = [&](QQuickItem *item) -> QQuickItem * {
            if (!item->isVisible())
                return nullptr;
            if (item->property("previewPath") == tree.filePath(name))
                return item;
            for (QQuickItem *child : item->childItems()) {
                if (auto *found = find(child))
                    return found;
            }
            return nullptr;
        };
        return find(tab);
    };
    const auto isThumbnail = [](QQuickItem *item) {
        return item && item->property("source").toUrl().scheme() == QLatin1String("image")
            && item->property("source").toUrl().host() == QLatin1String("thumbnail")
            && item->property("status").toInt() == 1; // Image.Ready
    };
    const auto isLandscape = [](QQuickItem *item) {
        return item->property("paintedWidth").toReal() > item->property("paintedHeight").toReal();
    };

    for (const QString &mode : {QStringLiteral("icon"), QStringLiteral("list")}) {
        tab->setProperty("viewMode", mode);
        for (const QString &name : names) {
            writePicture(name, 120, 40);
            QTRY_VERIFY2(isThumbnail(preview(name)), qPrintable(mode + ": " + name));
            QTRY_VERIFY2(isLandscape(preview(name)), qPrintable(mode + ": " + name));
        }

        // The file monitor alone must bring the new picture in. Same whole
        // second, so it is the size (and millisecond mtime, where the
        // filesystem keeps one) that tells the versions apart; a different
        // pixel count guarantees the bytes differ.
        for (const QString &name : names) {
            const qint64 before = QFileInfo(tree.filePath(name)).size();
            writePicture(name, 40, 160);
            QVERIFY(QFileInfo(tree.filePath(name)).size() != before);
        }
        for (const QString &name : names) {
            QTRY_VERIFY2(isThumbnail(preview(name)), qPrintable(mode + " live: " + name));
            QTRY_VERIFY2(!isLandscape(preview(name)), qPrintable(mode + " live: " + name));
        }

        // And so must Reload, which rebuilds every row from scratch.
        QVERIFY(QMetaObject::invokeMethod(tab, "reload"));
        QTRY_COMPARE(window->property("visibleCount").toInt(), 2);
        for (const QString &name : names) {
            QTRY_VERIFY2(isThumbnail(preview(name)), qPrintable(mode + " reload: " + name));
            QVERIFY2(!isLandscape(preview(name)), qPrintable(mode + " reload: " + name));
        }
    }
}

void TestQmlViews::dragPreviewSurvivesItsOwner()
{
    // Leaving a view right after pressing a file destroys the drag proxy
    // straight after prepare(). Nothing it set up may outlive it and run
    // against a torn-down scope.
    QTest::failOnWarning(QRegularExpression("TypeError|is not a function|ReferenceError|invalid context"));
    TempTree tree;
    const QString file = tree.writeFile("pressed.txt");
    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);

    // A view delegate, as the list and icon views hold it: navigating away
    // resets the model, which clears the delegate's context straight away
    // and deletes the item later.
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport Omanta\n"
                      "ListView { width: 200; height: 200; model: 1\n"
                      "  delegate: FileDrag { width: 10; height: 10; pressed: true; dragging: false } }",
                      QUrl());
    QScopedPointer<QObject> view(component.create());
    QVERIFY2(view, qPrintable(component.errorString()));
    for (int round = 0; round < 20; ++round) {
        view->setProperty("model", 1);
        QQuickItem *drag = nullptr;
        QTRY_VERIFY(QMetaObject::invokeMethod(view.get(), "itemAtIndex",
                        Q_RETURN_ARG(QQuickItem *, drag), Q_ARG(int, 0)) && drag);
        QVERIFY(QMetaObject::invokeMethod(drag, "prepare",
            Q_ARG(QVariant, QStringList{file}), Q_ARG(QVariant, QStringLiteral("pressed.txt")),
            Q_ARG(QVariant, QString()), Q_ARG(QVariant, QString())));
        view->setProperty("model", 0); // leave the view before the check runs
        QCoreApplication::processEvents();
        QTest::qWait(5);
    }
}

// The card's URL carries the label and the picture sources as query values.
// A name holding the query's own syntax, or a character outside ASCII, must
// reach the painter whole: the card is as wide as the full name needs.
void TestQmlViews::dragCardKeepsEveryCharacter()
{
    TempTree tree;
    const QString name = QStringLiteral("a&label=b#c%d+e ?ü.txt");
    const QString file = tree.writeFile(name);
    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);

    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport Omanta\n"
                      "Window { visible: true; width: 100; height: 100\n"
                      "  FileDrag { objectName: 'drag'; pressed: true; dragging: false } }",
                      QUrl());
    QScopedPointer<QObject> window(component.create());
    QVERIFY2(window, qPrintable(component.errorString()));
    auto *drag = window->findChild<QQuickItem *>("drag");
    QVERIFY(drag);
    QVERIFY(QMetaObject::invokeMethod(drag, "prepare",
        Q_ARG(QVariant, QStringList{file}), Q_ARG(QVariant, name),
        Q_ARG(QVariant, QStringLiteral("image://thumbnail/0-0/%25&dpr=9")),
        Q_ARG(QVariant, QStringLiteral("image://fileicon/text-x-generic?c=ffffff&style=content&detail=full"))));
    const QImage image = dragCard(qobject_cast<QQuickWindow *>(window.get()), drag);
    QVERIFY(!image.isNull());
    QVERIFY(DragCardProvider::cardSize(name).width() > DragCardProvider::cardSize(QStringLiteral("a")).width());
    QCOMPARE(image.width(), qRound(DragCardProvider::cardSize(name).width() * image.devicePixelRatio()));
    // The icon was found despite the picture source's own '&': its square
    // holds something other than the card's own fill.
    const qreal scale = image.devicePixelRatio();
    const QColor fill = image.pixelColor(qRound(5 * scale), qRound(28 * scale));
    bool drawn = false;
    for (int y = qRound(10 * scale); y < qRound(46 * scale) && !drawn; ++y) {
        for (int x = qRound(10 * scale); x < qRound(46 * scale) && !drawn; ++x)
            drawn = image.pixelColor(x, y) != fill;
    }
    QVERIFY(drawn);
}

// Space previews the selected file through the system previewer (Sushi,
// org.gnome.NautilusPreviewer2): Space again closes it, the preview follows
// the selection while it is up, Space inside a type-ahead name is part of the
// name, and with no previewer the item opens instead with a note saying why.
void TestQmlViews::spacePreviewsInSushi()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        QSKIP("needs a session bus");
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    const QString service = qEnvironmentVariable("OMANTA_PREVIEWER_SERVICE");
    FakePreviewer fake;
    QVERIFY(bus.registerObject(QStringLiteral("/org/gnome/NautilusPreviewer"), &fake,
                               QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllProperties));
    QVERIFY(bus.registerService(service));
    const auto cleanup = qScopeGuard([&] {
        bus.unregisterService(service);
        bus.unregisterObject(QStringLiteral("/org/gnome/NautilusPreviewer"));
    });

    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString first = tree.writeFile("alpha.txt");
    const QString second = tree.writeFile("beta notes.md");
    QVERIFY(QDir().mkpath(tree.filePath("folder")));

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_COMPARE(window->property("visibleCount").toInt(), 3);
    window->requestActivate();
    tab->forceActiveFocus();
    QTRY_VERIFY(tab->hasActiveFocus());
    auto *previewer = engine.singletonInstance<QObject *>("Omanta", "Previewer");
    QVERIFY(previewer);
    const QString firstUri = QUrl::fromLocalFile(first).toString(QUrl::FullyEncoded);
    const QString secondUri = QUrl::fromLocalFile(second).toString(QUrl::FullyEncoded);

    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("alpha.txt"))));
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_COMPARE(fake.calls.size(), 1);
    QCOMPARE(fake.calls.last().uri, firstUri);
    QVERIFY(fake.calls.last().toggle);
    QTRY_VERIFY(previewer->property("visible").toBool());

    // It follows the selection while up (the URI is encoded: a space in the name).
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("beta notes.md"))));
    QTRY_COMPARE(fake.calls.size(), 2);
    QCOMPARE(fake.calls.last().uri, secondUri);
    QVERIFY(!fake.calls.last().toggle);

    // An arrow pressed inside the preview (GTK_DIR_LEFT) steps the selection
    // back one item, and the preview follows.
    fake.pressInPreview(uint(4)); // what Sushi 50 actually sends
    QTRY_COMPARE(fake.calls.size(), 3);
    QCOMPARE(fake.calls.last().uri, firstUri);
    QCOMPARE(tab->property("selectionCount").toInt(), 1);
    fake.pressInPreview(ushort(5)); // what it declares: right, forward again
    QTRY_COMPARE(fake.calls.size(), 4);
    QCOMPARE(fake.calls.last().uri, secondUri);

    // Closed from the preview window itself (Escape there): the selection
    // stops driving it.
    QVERIFY(QMetaObject::invokeMethod(&fake, "Close"));
    QTRY_VERIFY(!previewer->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("alpha.txt"))));
    QTest::qWait(100);
    QCOMPARE(fake.calls.size(), 4);

    // Space opens it again, and Space once more closes it.
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_COMPARE(fake.calls.size(), 5);
    QTRY_VERIFY(previewer->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("beta notes.md"))));
    QTRY_COMPARE(fake.calls.size(), 6);
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_COMPARE(fake.calls.size(), 7);
    QVERIFY(fake.calls.last().toggle);
    QTRY_VERIFY(!previewer->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("alpha.txt"))));
    QTest::qWait(100);
    QCOMPARE(fake.calls.size(), 7);

    // Mid type-ahead, Space belongs to the name being typed.
    QTest::keyClick(window, Qt::Key_B);
    QTest::keyClick(window, Qt::Key_Space);
    QTest::qWait(100);
    QCOMPARE(fake.calls.size(), 7);
    QTest::qWait(1000); // the type-ahead prefix times out

    // No previewer: nothing opens — a look-only key must not open or
    // extract (a folder here, so a regression navigates rather than
    // launching an app on the desktop) — and the window says why.
    bus.unregisterService(service);
    QTRY_VERIFY(!previewer->property("visible").toBool()); // its owner left
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("folder"))));
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_VERIFY(window->property("flashText").toString().contains(QStringLiteral("Sushi")));
    QTest::qWait(200);
    QCOMPARE(tab->property("path").toString(), tree.path());
    QCOMPARE(fake.calls.size(), 7);
}

// The tab strip's delegates, in model order. The tab pages carry a tabPath
// too; only a strip delegate has a close button.
static QList<QQuickItem *> tabDelegates(QQuickItem *item)
{
    QList<QQuickItem *> found;
    if (item->property("tabPath").isValid()
        && findItem(item, "objectName", QStringLiteral("tabCloseButton")))
        found.append(item);
    for (QQuickItem *child : item->childItems())
        found += tabDelegates(child);
    std::sort(found.begin(), found.end(), [](QQuickItem *a, QQuickItem *b) {
        return a->property("index").toInt() < b->property("index").toInt();
    });
    return found;
}

static QPoint centreOf(QQuickItem *item)
{
    return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
}

// GitHub #47: type a folder's name, Enter, and straight on with the name of a
// folder inside it — no pause. The letters typed in the parent must not carry
// over into the opened folder, where "codefun" matches nothing.
void TestQmlViews::typeAheadStartsFreshInAnOpenedFolder()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    tree.writeFile("alpha.txt");
    QVERIFY(QDir().mkpath(tree.filePath("code/apple")));
    QVERIFY(QDir().mkpath(tree.filePath("code/fun/deep")));
    QVERIFY(QDir().mkpath(tree.filePath("code/zebra")));

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_COMPARE(window->property("visibleCount").toInt(), 2);
    window->requestActivate();
    tab->forceActiveFocus();
    QTRY_VERIFY(tab->hasActiveFocus());

    for (const char c : {'c', 'o', 'd', 'e'})
        QTest::keyClick(window, c);
    QCOMPARE(window->property("currentName").toString(), QStringLiteral("code"));
    QTest::keyClick(window, Qt::Key_Return);
    QCOMPARE(tab->property("path").toString(), tree.filePath("code"));
    QTRY_COMPARE(window->property("visibleCount").toInt(), 3);
    QVERIFY(tab->hasActiveFocus());

    // Well inside the type-ahead pause: the parent's letters are still fresh.
    for (const char c : {'f', 'u', 'n'})
        QTest::keyClick(window, c);
    QCOMPARE(window->property("currentName").toString(), QStringLiteral("fun"));
    QTest::keyClick(window, Qt::Key_Return);
    QCOMPARE(tab->property("path").toString(), tree.filePath("code/fun"));
    QTRY_COMPARE(window->property("visibleCount").toInt(), 1);

    // The same rule holds for any way of changing folder: Back, here.
    QTest::keyClick(window, 'd');
    QCOMPARE(window->property("currentName").toString(), QStringLiteral("deep"));
    QVERIFY(QMetaObject::invokeMethod(tab, "goBack"));
    QTRY_COMPARE(window->property("visibleCount").toInt(), 3);
    QTest::keyClick(window, 'z');
    QCOMPARE(window->property("currentName").toString(), QStringLiteral("zebra"));
}

void TestQmlViews::tabCloseButtonClosesTab()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    tree.writeFile("alpha.txt");

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    auto *first = window->property("currentTab").value<QObject *>();
    QVERIFY(first);
    window->requestActivate();
    qobject_cast<QQuickItem *>(first)->forceActiveFocus();
    QTRY_VERIFY(qobject_cast<QQuickItem *>(first)->hasActiveFocus());

    // The x closes its own tab, not just switches to it.
    QTest::keyClick(window, Qt::Key_T, Qt::ControlModifier);
    QTRY_COMPARE(window->property("tabCount").toInt(), 2);
    QList<QQuickItem *> tabs;
    QTRY_COMPARE((tabs = tabDelegates(window->contentItem())).size(), 2);
    // The strip's Row lays a new tab out a frame later; a click point taken
    // before then can land on the other tab.
    QTRY_VERIFY(tabs.at(0)->x() < tabs.at(1)->x());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      centreOf(findItem(tabs.at(0), "objectName", QStringLiteral("tabCloseButton"))));
    QTRY_COMPARE(window->property("tabCount").toInt(), 1);
    QVERIFY(window->property("currentTab").value<QObject *>() != first);

    // The rest of the tab still switches on a left-click and closes on a
    // middle one.
    QTest::keyClick(window, Qt::Key_T, Qt::ControlModifier);
    QTRY_COMPARE(window->property("tabCount").toInt(), 2);
    QTRY_COMPARE((tabs = tabDelegates(window->contentItem())).size(), 2);
    QTRY_VERIFY(tabs.at(0)->x() < tabs.at(1)->x());
    const QPointer<QObject> second = window->property("currentTab").value<QObject *>();
    const QPoint label = tabs.at(0)->mapToScene(QPointF(20, tabs.at(0)->height() / 2)).toPoint();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, label);
    QTRY_VERIFY(window->property("currentTab").value<QObject *>() != second.data());
    QCOMPARE(window->property("tabCount").toInt(), 2);
    QTest::mouseClick(window, Qt::MiddleButton, Qt::NoModifier, label);
    QTRY_COMPARE(window->property("tabCount").toInt(), 1);
    QVERIFY(second);
    QCOMPARE(window->property("currentTab").value<QObject *>(), second.data());
}

// The tab strip's labels, in tab order. A strip delegate is the item with
// both a tabPath and a close button (the tab pages carry a tabPath too).
static QStringList tabStripLabels(QQuickItem *root)
{
    QList<QQuickItem *> strip;
    std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
        if (item->property("tabPath").isValid()
            && findItem(item, "objectName", QStringLiteral("tabCloseButton")))
            strip.append(item);
        for (QQuickItem *child : item->childItems())
            walk(child);
    };
    walk(root);
    std::sort(strip.begin(), strip.end(), [](QQuickItem *a, QQuickItem *b) {
        return a->property("index").toInt() < b->property("index").toInt();
    });
    QStringList labels;
    for (QQuickItem *delegate : strip) {
        for (QQuickItem *child : delegate->childItems()) {
            const QString text = child->property("text").toString();
            if (!text.isEmpty() && text != QStringLiteral("×"))
                labels.append(text);
        }
    }
    return labels;
}

void TestQmlViews::tabTitlesFollowNavigation()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    for (const char *folder : {"one", "two", "three"})
        QVERIFY(QDir().mkpath(tree.filePath(folder)));

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    const auto current = [&] { return window->property("currentTab").value<QObject *>(); };
    const auto go = [&](const char *folder) {
        QVERIFY(QMetaObject::invokeMethod(current(), "navigate",
                                          Q_ARG(QVariant, tree.filePath(folder))));
        QTRY_COMPARE(current()->property("path").toString(), tree.filePath(folder));
    };
    const auto openTab = [&](const char *folder) {
        QVERIFY(QMetaObject::invokeMethod(window, "addTab", Q_ARG(QVariant, tree.filePath(folder)),
                                          Q_ARG(QVariant, QVariant())));
    };

    // Browsing with one tab, then opening a second: the first is named for
    // where it is now, not where the window opened.
    go("one");
    openTab("two");
    QTRY_COMPARE(tabStripLabels(window->contentItem()), (QStringList{"one", "two"}));

    // A tab renames as it navigates.
    go("three");
    QTRY_COMPARE(tabStripLabels(window->contentItem()), (QStringList{"one", "three"}));

    // The tab left after closing the first keeps following its own location.
    QVERIFY(QMetaObject::invokeMethod(window, "closeTab", Q_ARG(QVariant, 0)));
    QTRY_COMPARE(window->property("tabCount").toInt(), 1);
    go("two");
    openTab("one");
    QTRY_COMPARE(tabStripLabels(window->contentItem()), (QStringList{"two", "one"}));
}

// Drives drag events through the window the way the platform does, so the
// drop targets, the hint under the drag image and the sidebar's New Bookmark
// row are exercised end to end without a compositor.
void TestQmlViews::dropHintAndSidebarBookmarkDrop()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString album = tree.filePath("album");
    const QString other = tree.filePath("other");
    QVERIFY(QDir().mkpath(album));
    QVERIFY(QDir().mkpath(other));
    const QString photo = tree.writeFile("photo.txt");

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    window->requestActivate();
    QTRY_VERIFY(window->isActive());
    auto *hint = engine.singletonInstance<QObject *>("Omanta", "DragDrop");
    QVERIFY(hint);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_VERIFY(findFileRow(tab, album));
    QTRY_VERIFY(findFileRow(tab, other));
    const std::function<QQuickItem *(QQuickItem *)> findSidebar = [&](QQuickItem *item) -> QQuickItem * {
        if (item->property("placesCount").isValid())
            return item;
        for (QQuickItem *child : item->childItems()) {
            if (auto *found = findSidebar(child))
                return found;
        }
        return nullptr;
    };
    QQuickItem *sidebar = findSidebar(window->contentItem());
    QVERIFY(sidebar);
    QTRY_VERIFY(sidebar->property("placesCount").toInt() >= 5);

    const auto centre = [](QQuickItem *item) {
        return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
    };
    const auto placeholder = [&] { return findItem(sidebar, "placeholder", true); };
    const Qt::DropActions actions = Qt::CopyAction | Qt::MoveAction;
    const auto enter = [&](const QPoint &at, QMimeData *mime) {
        QDragEnterEvent event(at, actions, mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
    };
    const auto move = [&](const QPoint &at, QMimeData *mime) {
        QDragMoveEvent event(at, actions, mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
    };
    const auto drop = [&](const QPoint &at, QMimeData *mime) {
        QDropEvent event(at, actions, mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
    };
    const auto leave = [&] {
        QDragLeaveEvent event;
        QCoreApplication::sendEvent(window, &event);
    };

    // A folder dragged over the sidebar's empty space raises the New Bookmark
    // row; dropping on it writes the GTK bookmark and the row goes away.
    QMimeData folderMime;
    folderMime.setUrls({ QUrl::fromLocalFile(album) });
    QVERIFY(!placeholder());
    const QPoint blank = sidebar->mapToScene(QPointF(sidebar->width() / 2,
                                                     sidebar->height() - 60)).toPoint();
    enter(blank, &folderMime);
    move(blank, &folderMime);
    QTRY_VERIFY(placeholder());
    QCOMPARE(placeholder()->property("name").toString(), QStringLiteral("New Bookmark"));
    move(centre(placeholder()), &folderMime);
    QTRY_COMPARE(hint->property("text").toString(), QStringLiteral("Bookmark “album”"));
    // Window grabs for looking at the row and the hint, when asked for.
    const QString screenshot = qEnvironmentVariable("OMANTA_TEST_DROP_SCREENSHOT");
    if (!screenshot.isEmpty())
        QVERIFY(window->grabWindow().save(screenshot + "-bookmark.png"));
    // Crossing back onto the blank space is an exit then an enter; the row
    // must not blink out in between.
    move(blank, &folderMime);
    QTest::qWait(50);
    QVERIFY(placeholder());
    move(centre(placeholder()), &folderMime);
    drop(centre(placeholder()), &folderMime);
    QTRY_VERIFY(!placeholder());
    QCOMPARE(hint->property("text").toString(), QString());
    QVERIFY(!hint->property("active").toBool());
    QFile bookmarks(config.filePath("OMANTA_BOOKMARKS_FILE"));
    QVERIFY(bookmarks.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(bookmarks.readAll()),
             QUrl::fromLocalFile(album).toString() + QLatin1Char('\n'));
    QTRY_VERIFY(findItem(sidebar, "location", album));

    // A folder that is already bookmarked raises no placeholder; neither
    // does a plain file.
    enter(blank, &folderMime);
    move(blank, &folderMime);
    QTest::qWait(50);
    QVERIFY(!placeholder());
    leave();
    QMimeData fileMime;
    fileMime.setUrls({ QUrl::fromLocalFile(photo) });
    enter(blank, &fileMime);
    move(blank, &fileMime);
    QTest::qWait(50);
    QVERIFY(!placeholder());
    leave();
    QTRY_VERIFY(!hint->property("active").toBool());

    // Over a folder in the view the hint follows the Nautilus rule: a move
    // within the filesystem, a copy while Ctrl is held — and it updates
    // without the pointer moving.
    QQuickItem *otherRow = findFileRow(tab, other);
    QVERIFY(otherRow);
    enter(centre(otherRow), &fileMime);
    move(centre(otherRow), &fileMime);
    QTRY_COMPARE(hint->property("text").toString(), QStringLiteral("Move to “other”"));
    QTest::keyPress(window, Qt::Key_Control, Qt::ControlModifier);
    QTRY_COMPARE(hint->property("text").toString(), QStringLiteral("Copy to “other”"));
    if (!screenshot.isEmpty())
        QVERIFY(window->grabWindow().save(screenshot + "-copy.png"));
    QTest::keyRelease(window, Qt::Key_Control, Qt::NoModifier);
    QTRY_COMPARE(hint->property("text").toString(), QStringLiteral("Move to “other”"));

    // Over the view's own empty space the file would land in the folder it
    // is already in: an abandoned drag, so nothing is promised — and Ctrl
    // must not turn it into a "name (copy)" beside the original.
    const QPoint viewBlank = tab->mapToScene(QPointF(tab->width() / 2,
                                                     tab->height() - 60)).toPoint();
    move(viewBlank, &fileMime);
    QTRY_COMPARE(hint->property("text").toString(), QString());
    QVERIFY(hint->property("active").toBool());
    QTest::keyPress(window, Qt::Key_Control, Qt::ControlModifier);
    QTest::qWait(120);
    QCOMPARE(hint->property("text").toString(), QString());
    drop(viewBlank, &fileMime);
    QTest::qWait(300);
    QCOMPARE(QDir(tree.path()).entryList(QDir::Files), QStringList{ QStringLiteral("photo.txt") });
    QTest::keyRelease(window, Qt::Key_Control, Qt::NoModifier);
    QTRY_VERIFY(!hint->property("active").toBool());
    enter(viewBlank, &fileMime);
    move(viewBlank, &fileMime);
    QTRY_VERIFY(hint->property("active").toBool());
    QCOMPARE(hint->property("text").toString(), QString());

    // Sidebar rows with a fixed meaning say so outright.
    QQuickItem *trash = findItem(sidebar, "location", QStringLiteral("trash:///"));
    QVERIFY(trash);
    move(centre(trash), &fileMime);
    QTRY_COMPARE(hint->property("text").toString(), QStringLiteral("Move to Trash"));
    leave();
    QTRY_VERIFY(!hint->property("active").toBool());
    QCOMPARE(hint->property("text").toString(), QString());
}

// The sidebar's bookmark rows, top to bottom.
static QList<QQuickItem *> bookmarkRows(QQuickItem *root)
{
    QList<QQuickItem *> rows;
    collectItems(root, "bookmark", true, rows);
    std::sort(rows.begin(), rows.end(), [](QQuickItem *a, QQuickItem *b) {
        return a->property("index").toInt() < b->property("index").toInt();
    });
    return rows;
}

void TestQmlViews::bookmarksReorderByHolding()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    QStringList lines;
    for (const char *folder : {"one", "two", "three"}) {
        QVERIFY(QDir().mkpath(tree.filePath(folder)));
        lines << QUrl::fromLocalFile(tree.filePath(folder)).toString() + QStringLiteral(" ") + folder;
    }
    const QString bookmarksFile = config.filePath("OMANTA_BOOKMARKS_FILE");
    {
        QFile file(bookmarksFile);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write((lines.join('\n') + '\n').toUtf8());
    }
    const auto savedOrder = [&] {
        QFile file(bookmarksFile);
        if (!file.open(QIODevice::ReadOnly))
            return QStringList();
        QStringList names;
        for (const QString &line : QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts))
            names << line.section(' ', 1);
        return names;
    };

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QObject *sidebar = findDialog(window, "Sidebar");
    QVERIFY(sidebar);
    const auto reordering = [&] { return sidebar->property("reorderMode").toBool(); };
    const auto current = [&] { return window->property("currentTab").value<QObject *>(); };
    QTRY_COMPARE(bookmarkRows(window->contentItem()).size(), 3);

    // A quick click still just opens the bookmark.
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      centreOf(bookmarkRows(window->contentItem()).at(1)));
    QTRY_COMPARE(current()->property("path").toString(), tree.filePath("two"));
    QVERIFY(!reordering());

    // Held for the default second: reorder mode, with "one" in hand. Dragged
    // below "three" and let go, the file takes the new order.
    const QList<QQuickItem *> rows = bookmarkRows(window->contentItem());
    const QPoint start = centreOf(rows.at(0));
    const QPoint end = centreOf(rows.at(2)) + QPoint(0, 4);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    QTest::qWait(600);
    QVERIFY(!reordering());
    QTRY_VERIFY(reordering());
    for (int step = 1; step <= 12; ++step) {
        QTest::mouseMove(window, start + (end - start) * step / 12, 15);
    }
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
    QTRY_COMPARE(savedOrder(), (QStringList{"two", "three", "one"}));
    QVERIFY(reordering());
    // Holding did not also open the bookmark.
    QCOMPARE(current()->property("path").toString(), tree.filePath("two"));

    // In reorder mode a click on a bookmark opens nothing; a press on the
    // files ends the mode and goes no further.
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      centreOf(bookmarkRows(window->contentItem()).at(0)));
    QTest::qWait(100);
    QCOMPARE(current()->property("path").toString(), tree.filePath("two"));
    QVERIFY(reordering());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      QPoint(window->width() - 40, window->height() / 2));
    QTRY_VERIFY(!reordering());

    // Escape ends it too.
    QVERIFY(sidebar->setProperty("reorderMode", true));
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!reordering());
    QCOMPARE(savedOrder(), (QStringList{"two", "three", "one"}));
}

// The file picker reuses the sidebar but has nothing that would end reorder
// mode again, so holding a bookmark there must not start it.
void TestQmlViews::pickerBookmarksDoNotReorder()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    QVERIFY(QDir().mkpath(tree.filePath("one")));
    {
        QFile file(config.filePath("OMANTA_BOOKMARKS_FILE"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write((QUrl::fromLocalFile(tree.filePath("one")).toString() + " one\n").toUtf8());
    }

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    std::unique_ptr<QObject> picker(createPicker(engine, {
        { "mode", "open" }, { "title", "Open" }, { "folder", tree.path() } }));
    auto *window = qobject_cast<QQuickWindow *>(picker.get());
    QVERIFY(window);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QObject *sidebar = findDialog(window, "Sidebar");
    QVERIFY(sidebar);
    QTRY_COMPARE(bookmarkRows(window->contentItem()).size(), 1);

    const QPoint row = centreOf(bookmarkRows(window->contentItem()).at(0));
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, row);
    QTest::qWait(1500);
    QVERIFY(!sidebar->property("reorderMode").toBool());
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, row);
    QVERIFY(!sidebar->property("reorderMode").toBool());
}

#include "tst_qmlviews.moc"
