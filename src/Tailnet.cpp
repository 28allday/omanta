#include "Tailnet.h"

#include <QJsonDocument>
#include <QCoreApplication>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace Tailnet {

QString program()
{
    const QString override = qEnvironmentVariable("OMANTA_TAILSCALE");
    if (!override.isEmpty())
        return QStandardPaths::findExecutable(override);
    return QStandardPaths::findExecutable(QStringLiteral("tailscale"));
}

QList<Machine> parseStatus(const QByteArray &json)
{
    QList<Machine> machines;
    const QJsonObject status = QJsonDocument::fromJson(json).object();
    if (status.value(QLatin1String("BackendState")).toString() != QLatin1String("Running")
        || !status.value(QLatin1String("Self")).toObject().value(QLatin1String("Online")).toBool())
        return machines;

    // The host goes into an address, so only a plain DNS name passes.
    static const QRegularExpression plainHost(
        QStringLiteral("^[a-z0-9]([a-z0-9-]*[a-z0-9])?(\\.[a-z0-9]([a-z0-9-]*[a-z0-9])?)*$"));

    const QJsonObject peers = status.value(QLatin1String("Peer")).toObject();
    for (const QJsonValue &value : peers) {
        const QJsonObject peer = value.toObject();
        if (!peer.value(QLatin1String("Online")).toBool()
            || peer.value(QLatin1String("Expired")).toBool()
            || peer.value(QLatin1String("ShareeNode")).toBool())
            continue;

        const QString os = peer.value(QLatin1String("OS")).toString();
        QString system;
        if (os == QLatin1String("linux"))
            system = QStringLiteral("Linux");
        else if (os == QLatin1String("macOS"))
            system = QStringLiteral("macOS");
        else if (os == QLatin1String("windows"))
            system = QStringLiteral("Windows");
        else
            continue;

        QString host = peer.value(QLatin1String("DNSName")).toString().toLower();
        while (host.endsWith(QLatin1Char('.')))
            host.chop(1);
        const QString name = peer.value(QLatin1String("HostName")).toString().trimmed();
        if (name.isEmpty() || host.size() > 253 || !plainHost.match(host).hasMatch())
            continue;

        machines.append({ name, host, system });
    }

    std::sort(machines.begin(), machines.end(), [](const Machine &a, const Machine &b) {
        const int byName = QString::compare(a.name, b.name, Qt::CaseInsensitive);
        return byName != 0 ? byName < 0 : a.host < b.host;
    });
    return machines;
}

} // namespace Tailnet

TailnetWatcher *TailnetWatcher::instance()
{
    static TailnetWatcher *watcher = new TailnetWatcher(QCoreApplication::instance());
    return watcher;
}

TailnetWatcher::TailnetWatcher(QObject *parent)
    : QObject(parent)
{
    m_poll.setInterval(30000);
    connect(&m_poll, &QTimer::timeout, this, &TailnetWatcher::refresh);
}

void TailnetWatcher::attach()
{
    if (++m_attached == 1)
        m_poll.start();
    refresh();
}

void TailnetWatcher::detach()
{
    if (m_attached > 0 && --m_attached == 0)
        m_poll.stop();
}

void TailnetWatcher::stop()
{
    if (!m_process)
        return;
    QProcess *process = m_process;
    m_process = nullptr;
    process->disconnect(this);
    process->kill();
    process->deleteLater();
}

void TailnetWatcher::setMachines(QList<Tailnet::Machine> machines)
{
    if (machines == m_machines)
        return;
    m_machines = std::move(machines);
    Q_EMIT changed();
}

void TailnetWatcher::refresh()
{
    stop();
    const QString program = Tailnet::program();
    if (program.isEmpty()) {
        setMachines({});
        return;
    }

    auto *process = new QProcess(this);
    m_process = process;
    process->setProcessChannelMode(QProcess::SeparateChannels);
    process->setStandardInputFile(QProcess::nullDevice());
    connect(process, &QProcess::finished, this,
            [this, process](int code, QProcess::ExitStatus status) {
        if (process != m_process)
            return;
        m_process = nullptr;
        process->deleteLater();
        // A tailscale that fails has no machines to offer, whatever it
        // offered before.
        setMachines(status == QProcess::NormalExit && code == 0
                        ? Tailnet::parseStatus(process->readAllStandardOutput())
                        : QList<Tailnet::Machine>());
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (process != m_process || error != QProcess::FailedToStart)
            return;
        m_process = nullptr;
        process->deleteLater();
        setMachines({});
    });
    QTimer::singleShot(5000, process, [process] { process->kill(); });
    process->start(program, { QStringLiteral("status"), QStringLiteral("--json") });
}

QString TailnetWatcher::sftpHost(const QString &uri)
{
    const QUrl url(uri);
    return url.scheme().compare(QLatin1String("sftp"), Qt::CaseInsensitive) == 0
        ? url.host().toLower() : QString();
}

QString TailnetWatcher::machineName(const QString &location) const
{
    const QString host = sftpHost(location);
    if (host.isEmpty() || !QUrl(location).userName().isEmpty())
        return {};
    for (const Tailnet::Machine &machine : m_machines) {
        if (machine.host == host)
            return machine.name;
    }
    return {};
}

bool TailnetWatcher::isMachineTop(const QString &location) const
{
    const QString host = sftpHost(location);
    const QString path = QUrl(location).path();
    if (host.isEmpty() || !(path.isEmpty() || path == QLatin1String("/")))
        return false;
    for (const Tailnet::Machine &machine : m_machines) {
        if (machine.host == host)
            return true;
    }
    return false;
}

QString TailnetWatcher::loginAddress(const QString &location, const QString &user) const
{
    if (machineName(location).isEmpty())
        return {};
    // What a login name can be on any system worth signing in to; the rest
    // would only be a way to write a different address.
    static const QRegularExpression plainUser(QStringLiteral("^[A-Za-z0-9_][A-Za-z0-9._-]{0,63}$"));
    const QString name = user.trimmed();
    if (!plainUser.match(name).hasMatch())
        return {};
    return QStringLiteral("sftp://%1@%2/").arg(name, sftpHost(location));
}
