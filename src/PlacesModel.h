#pragma once

#include <QAbstractListModel>
#include <QList>
#include <QString>
#include <QTimer>
#include <QtQmlIntegration>

#include <gio/gio.h>

#include "ServerStore.h"

class Mounter;
class QFileSystemWatcher;

// The sidebar's model: XDG user folders, Trash and Recent, GTK bookmarks
// (shared with Nautilus and the file chooser), and the volumes and mounts
// GVolumeMonitor reports.
//
// Independent sections, each kept current by its own change source —
// GVolumeMonitor signals for devices, a file watch for bookmarks, the
// tailnet watcher for the machines on the user's Tailscale network. A change
// re-derives only its own section's rows, in place; the other sections'
// rows are never touched, so selection and hover state in the view survive
// a USB stick appearing.
class PlacesModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    // Supplies GMountOperations, so a volume that needs credentials asks
    // through the window's one dialog rather than failing.
    Q_PROPERTY(Mounter *mounter READ mounter WRITE setMounter NOTIFY mounterChanged)
    // The known servers: a tailnet machine connected to before opens at the
    // address remembered for it, which has the login name.
    Q_PROPERTY(ServerStore *store READ store WRITE setStore NOTIFY storeChanged)
    // While a folder drag hovers the sidebar, the Bookmarks section ends in a
    // "New Bookmark" row to drop it on — Nautilus's placeholder. The row is
    // part of the model so it takes its place in the section like any other
    // bookmark, hairline and all, and goes when the drag does.
    Q_PROPERTY(bool bookmarkDropTarget READ bookmarkDropTarget WRITE setBookmarkDropTarget
               NOTIFY bookmarkDropTargetChanged)

public:
    enum Roles {
        NameRole = Qt::UserRole + 1,
        LocationRole,   // navigable location; empty for an unmounted volume
        IconSourceRole, // ready-made image://fileicon/... url
        SectionRole,    // "Places" | "Bookmarks" | "Devices" | "Tailnet"
        MountableRole,  // a volume that needs mounting before it has a location
        EjectableRole,
        PlaceholderRole, // the "New Bookmark" drop row, not a place
    };
    Q_ENUM(Roles)

    explicit PlacesModel(QObject *parent = nullptr);
    ~PlacesModel() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return int(m_places.size()); }

    Mounter *mounter() const { return m_mounter; }
    void setMounter(Mounter *mounter);
    ServerStore *store() const { return m_store; }
    void setStore(ServerStore *store);

    // Mount the volume at `row`, then report where it landed. Asynchronous:
    // the result arrives as mounted()/mountFailed(), and the Devices section
    // refreshes itself off the monitor's mount-added signal.
    Q_INVOKABLE void mount(int row);

    // Unmount or eject whatever is at `row`, whichever the device supports.
    Q_INVOKABLE void eject(int row);

    // The row currently showing `location`, or -1 — for highlighting the
    // sidebar entry matching the tab.
    Q_INVOKABLE int rowForLocation(const QString &location) const;

    // Bookmark writes go to the same GTK bookmarks file the section reads, so
    // Nautilus and the file chooser see the change too — and the file watch
    // refreshes this model's own rows.
    Q_INVOKABLE bool isBookmarked(const QString &location) const;
    Q_INVOKABLE void addBookmark(const QString &location);
    Q_INVOKABLE void removeBookmark(const QString &location);

    // The subset of `locations` a drop could bookmark: folders that are not
    // bookmarked yet. Files and existing bookmarks fall out, so a drag of
    // nothing bookmarkable raises no placeholder.
    Q_INVOKABLE QStringList bookmarkable(const QStringList &locations) const;

    bool bookmarkDropTarget() const { return m_bookmarkDropTarget; }
    void setBookmarkDropTarget(bool on);

    // Reordering, as the sidebar's drag does it: moveBookmark shifts one
    // Bookmarks row in the model only, so the drag previews every step, and
    // saveBookmarkOrder writes the order shown back to the GTK file, each
    // line (label and all) intact. Neither touches the "New Bookmark"
    // placeholder: it is not a bookmark and has no line in the file.
    Q_INVOKABLE void moveBookmark(int from, int to);
    Q_INVOKABLE void saveBookmarkOrder();

Q_SIGNALS:
    void countChanged();
    void mounterChanged();
    void storeChanged();
    void bookmarkDropTargetChanged();
    void mounted(const QString &location);
    void mountFailed(const QString &name, const QString &message);

private:
    struct Place {
        QString name;
        QString location;
        QString icon;      // theme icon names, comma-joined
        QString section;
        bool mountable = false;
        bool ejectable = false;
        // Set only for device rows; owned references, released on splice.
        GVolume *volume = nullptr;
        GMount *mount = nullptr;
        bool placeholder = false;
    };

    static void onVolumeEvent(GVolumeMonitor *, gpointer, gpointer data);
    static void onMountReady(GObject *source, GAsyncResult *res, gpointer data);
    static void onUnmountReady(GObject *source, GAsyncResult *res, gpointer data);
    static void onEjectReady(GObject *source, GAsyncResult *res, gpointer data);

    QList<Place> placesSection() const;
    QList<Place> devicesSection() const;
    QList<Place> bookmarksSection() const;
    // The online tailnet machines. One that is connected carries its mount
    // (and so its eject button) here rather than as a second row in Devices.
    QList<Place> tailnetSection() const;
    void refreshNetworkSections();
    QString bookmarkIcon(const QString &location) const;

    // Replace one section's rows with fresh ones, leaving the rest alone.
    void spliceSection(const QString &section, QList<Place> fresh);
    static void releaseRefs(QList<Place> &places);

    QString bookmarksFilePath() const;

    QList<Place> m_places;
    Mounter *m_mounter = nullptr;
    ServerStore *m_store = nullptr;
    GVolumeMonitor *m_monitor = nullptr;
    QList<gulong> m_monitorHandlers;

    // The Trash row's icon flips to the full-can variant while anything is
    // in the trash, as Nautilus. Kept current by a monitor on trash:///.
    static void onTrashEvent(GFileMonitor *, GFile *, GFile *, gint, gpointer data);
    void refreshTrashState();
    void applyTrashFull(bool full);
    QString trashIcon() const;
    GFileMonitor *m_trashMonitor = nullptr;
    gulong m_trashMonitorHandler = 0;
    QTimer m_trashSettle;
    bool m_trashFull = false;
    QFileSystemWatcher *m_bookmarksWatcher = nullptr;
    QTimer m_devicesSettle;
    QTimer m_bookmarksSettle;
    bool m_bookmarkDropTarget = false;
};
