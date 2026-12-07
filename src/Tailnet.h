#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>

class QProcess;

// The machines on the user's Tailscale network, for the Network view.
// Read from `tailscale status --json`; nothing here talks to the network
// itself, and a machine without Tailscale simply has no rows.
namespace Tailnet {

struct Machine {
    QString name;   // what the machine calls itself ("guardian")
    QString host;   // its full tailnet name, the address SFTP connects to
    QString system; // "Linux", "macOS" or "Windows"

    bool operator==(const Machine &other) const = default;
};

// The tailscale program: $OMANTA_TAILSCALE when set (the tests point it at
// a stand-in), otherwise `tailscale` from PATH. Empty when there is none.
QString program();

// The peers that can be browsed right now: online, not expired, the user's
// own (not shared in by someone else), and a system that can serve files.
// Phones cannot be browsed over SFTP, and an offline machine would only be
// a dead end. Empty when the tailnet is not running, or on anything that is
// not the JSON tailscale prints. Sorted by name.
QList<Machine> parseStatus(const QByteArray &json);

} // namespace Tailnet

// The one list of tailnet machines every view shares: the sidebar's Tailnet
// section and the Network view show the same machines, and the window asks
// here whether an address that refused a mount is one of them.
//
// tailscale is asked on refresh() and, while anything is attached, every
// half minute. It only reads its own daemon's state, so asking costs no
// network round-trip; a run that hangs anyway is stopped after five seconds.
// A machine without Tailscale, or with it stopped, has an empty list.
class TailnetWatcher : public QObject
{
    Q_OBJECT

public:
    static TailnetWatcher *instance();

    QList<Tailnet::Machine> machines() const { return m_machines; }

    // Ask now. The answer arrives as changed() when it differs.
    void refresh();
    // Keep the list current for as long as something shows it.
    void attach();
    void detach();

    // The name of the machine a bare SFTP address (no login name) reaches,
    // or nothing. A machine that is online yet refuses the mount most likely
    // wants another login name, which the window then asks for.
    QString machineName(const QString &location) const;
    // The same machine's address with that login name, or nothing when the
    // location is not a tailnet machine or the name cannot be one.
    QString loginAddress(const QString &location, const QString &user) const;

    // True for the top of a tailnet machine, under any login name: the
    // address a click on the machine opens, which is better answered with
    // the login's home folder than with the machine's root.
    bool isMachineTop(const QString &location) const;

    // The machine an SFTP address reaches, lower-cased; empty for any other
    // kind of address.
    static QString sftpHost(const QString &uri);

Q_SIGNALS:
    void changed();

private:
    explicit TailnetWatcher(QObject *parent = nullptr);
    void stop();
    void setMachines(QList<Tailnet::Machine> machines);

    QList<Tailnet::Machine> m_machines;
    QProcess *m_process = nullptr;
    QTimer m_poll;
    int m_attached = 0;
};
