#pragma once

#include <QAbstractListModel>
#include <QList>
#include <QPointer>
#include <QtQmlIntegration>

#include <gio/gio.h>

#include "FileEntry.h"
#include "ServerStore.h"

// The listing behind network:/// — Nautilus parity for the Network view.
// Four sources, merged and deduplicated by URI:
//
//   1. Known servers from the ServerStore (addresses connected to before).
//      Deliberately never stat'ed: an unmounted server row must not cost a
//      network round-trip — or trigger a mount — just by being listed.
//   2. Currently mounted network shares from GVolumeMonitor ("connected").
//   3. The online machines on the user's Tailscale network, each opening
//      over SFTP at its tailnet name. Left out when a known server or a
//      mounted share already reaches the same machine over SFTP — that row
//      carries the login name the user chose.
//   4. Whatever gvfs discovers under network:/// (SMB browse, DNS-SD).
//
// Speaks DirectoryModel's roles, so the proxy and the views cannot tell the
// difference (the same trick StarredModel plays). The name role is the URI —
// unique, which keeps name-keyed selection correct. Activating a row
// navigates to the URI; the normal needsMount flow does the rest.
class NetworkModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    // The QML singleton instance, handed in by the Tab.
    Q_PROPERTY(ServerStore *store READ store WRITE setStore NOTIFY storeChanged)
    // Only an active model enumerates anything — every tab owns one of
    // these, and most tabs are never looking at network:///.
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    explicit NetworkModel(QObject *parent = nullptr);
    ~NetworkModel() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    ServerStore *store() const { return m_store; }
    void setStore(ServerStore *store);
    bool active() const { return m_active; }
    void setActive(bool active);
    int count() const { return int(m_rows.size()); }

    // The name of the tailnet machine a bare SFTP address (no login name)
    // reaches, or nothing. A machine that is online yet refuses the mount
    // most likely wants another login name, which the window then asks for.
    Q_INVOKABLE QString tailnetMachineName(const QString &location) const;
    // The same machine's address with that login name, or nothing when the
    // location is not a tailnet machine or the name cannot be one.
    Q_INVOKABLE QString tailnetLoginAddress(const QString &location, const QString &user) const;
    // True for the top of a tailnet machine, under any login name.
    Q_INVOKABLE bool isTailnetMachineTop(const QString &location) const;

Q_SIGNALS:
    void storeChanged();
    void activeChanged();
    void countChanged();

private:
    struct Row {
        QString uri;
        FileEntry entry;
    };

    struct Pending {
        QPointer<NetworkModel> model;
        quint64 generation = 0;
    };

    static void onEnumerateReady(GObject *source, GAsyncResult *res, gpointer data);
    static void onNextFiles(GObject *source, GAsyncResult *res, gpointer data);
    static void onMountsChanged(GVolumeMonitor *, GMount *, gpointer data);

    static Row tailnetRow(const QString &name, const QString &host, const QString &system);

    void reload();
    void applyRows();
    void appendUnique(QList<Row> &rows, Row row) const;

    QList<Row> immediateRows() const; // known servers + mounted shares
    static Row serverRow(const QString &uri);

    ServerStore *m_store = nullptr;
    bool m_active = false;
    QList<Row> m_rows;
    QList<Row> m_discovered;

    quint64 m_generation = 0;
    GCancellable *m_cancellable = nullptr;
    GVolumeMonitor *m_monitor = nullptr;
    gulong m_addedHandler = 0;
    gulong m_removedHandler = 0;
};
