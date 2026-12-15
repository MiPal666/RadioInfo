#include "networkinfo.h"

#include <QDateTime>
#include <QFileInfo>
#include <QHostAddress>
#include <QDBusInterface>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <QProcessEnvironment>
#include <QSharedPointer>
#include <algorithm>

namespace {
// Keep all command output bounded, including stderr. Drain on readyRead rather
// than retaining an unlimited QProcess buffer until the process exits.
class DiagnosticProcess final : public QProcess
{
public:
    explicit DiagnosticProcess(QObject *parent) : QProcess(parent)
    {
        QProcessEnvironment env;
        env.insert(QStringLiteral("PATH"), QStringLiteral("/usr/bin:/usr/sbin:/bin:/sbin"));
        env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
        setProcessEnvironment(env);
        connect(this, &QProcess::readyReadStandardOutput, this, [this]() { drain(true); });
        connect(this, &QProcess::readyReadStandardError, this, [this]() { drain(false); });
        QTimer::singleShot(5000, this, [this]() {
            if (state() != QProcess::NotRunning) {
                m_failed = true;
                kill();
            }
        });
    }

    bool succeeded(int code, QProcess::ExitStatus status)
    {
        drain(true);
        drain(false);
        return !m_failed && code == 0 && status == QProcess::NormalExit;
    }

    QByteArray readAllStandardOutput()
    {
        drain(true);
        return m_failed ? QByteArray() : m_out;
    }

    QByteArray readAllStandardError()
    {
        drain(false);
        return m_failed ? QByteArray("Diagnostic command timed out or exceeded output limit") : m_err;
    }

private:
    void drain(bool stdoutChannel)
    {
        setReadChannel(stdoutChannel ? QProcess::StandardOutput : QProcess::StandardError);
        QByteArray &buffer = stdoutChannel ? m_out : m_err;
        const int limit = stdoutChannel ? 2 * 1024 * 1024 : 16 * 1024;
        while (bytesAvailable() > 0) {
            const QByteArray chunk = read(qMin<qint64>(bytesAvailable(), 16384));
            if (chunk.isEmpty())
                break;
            if (!m_failed && chunk.size() <= limit - buffer.size()) {
                buffer.append(chunk);
            } else if (!m_failed) {
                m_failed = true;
                m_out.clear();
                m_err.clear();
                if (state() != QProcess::NotRunning)
                    kill();
            }
        }
    }

    bool m_failed = false;
    QByteArray m_out;
    QByteArray m_err;
};

QString cleanExternalText(QString value)
{
    value = value.left(256);
    for (int i = 0; i < value.size(); ++i) {
        const auto category = value.at(i).category();
        if (category == QChar::Other_Control || category == QChar::Other_Format
                || category == QChar::Separator_Line || category == QChar::Separator_Paragraph)
            value[i] = QLatin1Char(' ');
    }
    return value.trimmed();
}

QStringList validDnsAddresses(const QStringList &values)
{
    QStringList result;
    for (const QString &value : values) {
        QHostAddress address;
        if (value.size() <= 128 && address.setAddress(value)
                && !result.contains(value)) {
            result.append(value);
            if (result.size() == 16)
                break;
        }
    }
    return result;
}

// ConnMan GetServices and oFono GetModems both return a(oa{sv}).
// Never select DNS from an idle service, cellular service or VPN.
QStringList connmanWifiDns(const OfonoModemList &services, const QString &iface)
{
    QStringList result;
    int matches = 0;
    for (const auto &service : services) {
        const auto &p = service.properties;
        if (p.value(QStringLiteral("Type")).toString() != QStringLiteral("wifi"))
            continue;
        const QString state = p.value(QStringLiteral("State")).toString();
        if (state != QStringLiteral("ready") && state != QStringLiteral("online"))
            continue;
        const QVariantMap ethernet = qdbus_cast<QVariantMap>(p.value(QStringLiteral("Ethernet")));
        if (ethernet.value(QStringLiteral("Interface")).toString() != iface)
            continue;
        ++matches;
        result = validDnsAddresses(qdbus_cast<QStringList>(p.value(QStringLiteral("Nameservers"))));
    }
    // Ambiguous active services are not a reliable DNS source.
    return matches == 1 ? result : QStringList();
}

bool validInterface(const QString &name)
{
    // Linux IFNAMSIZ includes the trailing NUL. Restrict command arguments
    // to ordinary interface identifiers and reject option-like names.
    static const QRegularExpression re(QStringLiteral("\\A[A-Za-z0-9_][A-Za-z0-9_.-]{0,14}\\z"));
    return re.match(name).hasMatch();
}
}

QDBusArgument &operator<<(QDBusArgument &argument, const OfonoModem &modem)
{
    argument.beginStructure();
    argument << modem.path << modem.properties;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, OfonoModem &modem)
{
    argument.beginStructure();
    argument >> modem.path >> modem.properties;
    argument.endStructure();
    return argument;
}

NetworkInfo::NetworkInfo(QObject *parent)
    : QObject(parent),
      m_bus(QDBusConnection::systemBus())
{
    qDBusRegisterMetaType<OfonoModem>();
    qDBusRegisterMetaType<OfonoModemList>();

    if (!m_bus.isConnected()) {
        m_status = tr("Error: system D-Bus is not available");
        return;
    }

    m_status = tr("Searching for modem…");
    detectModemAsync();
}

void NetworkInfo::detectModemAsync()
{
    if (m_detectingModem)
        return;

    m_detectingModem = true;

    QDBusInterface *manager = new QDBusInterface(
        QStringLiteral("org.ofono"),
        QStringLiteral("/"),
        QStringLiteral("org.ofono.Manager"),
        m_bus,
        this);
    manager->setTimeout(5000);

    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(
        manager->asyncCall(QStringLiteral("GetModems")), this);

    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, watcher, manager](QDBusPendingCallWatcher *) {
        QDBusPendingReply<OfonoModemList> reply = *watcher;
        m_detectingModem = false;

        if (reply.isError()) {
            m_status = tr("oFono modem not found: %1")
                    .arg(reply.error().message());
            emit dataChanged();
            watcher->deleteLater();
            manager->deleteLater();
            return;
        }

        m_modems = reply.value();

        // Keep /ril_0, /ril_1 ... in deterministic physical-slot order.
        std::sort(m_modems.begin(), m_modems.end(),
                  [](const OfonoModem &a, const OfonoModem &b) {
            return a.path.path() < b.path.path();
        });

        if (m_modems.isEmpty()) {
            m_status = tr("No oFono modem was found");
            emit dataChanged();
            emit simListChanged();
            watcher->deleteLater();
            manager->deleteLater();
            return;
        }

        m_simLabels.clear();
        for (int i = 0; i < m_modems.size(); ++i)
            m_simLabels << baseSimLabel(i);

        emit simListChanged();

        // Prefer the first online/powered modem which exposes network registration.
        int preferred = 0;
        for (int i = 0; i < m_modems.size(); ++i) {
            const QVariantMap p = m_modems.at(i).properties;
            const QStringList interfaces =
                    p.value(QStringLiteral("Interfaces")).toStringList();
            if (interfaces.contains(QStringLiteral("org.ofono.NetworkRegistration")) &&
                    p.value(QStringLiteral("Online")).toBool() &&
                    p.value(QStringLiteral("Powered")).toBool()) {
                preferred = i;
                break;
            }
        }

        // Resolve operator/SPN labels for both slots independently.
        for (int i = 0; i < m_modems.size(); ++i)
            readSimLabelAsync(i);

        applySelectedModem(preferred);

        watcher->deleteLater();
        manager->deleteLater();
    });
}

QString NetworkInfo::baseSimLabel(int index) const
{
    if (index < 0 || index >= m_modems.size())
        return QStringLiteral("SIM %1").arg(index + 1);

    const QString path = m_modems.at(index).path.path();
    QRegularExpression re(QStringLiteral("/ril_(\\d+)$"));
    QRegularExpressionMatch match = re.match(path);
    if (match.hasMatch())
        return QStringLiteral("SIM %1").arg(match.captured(1).toInt() + 1);

    return QStringLiteral("SIM %1").arg(index + 1);
}

void NetworkInfo::readSimLabelAsync(int index)
{
    if (index < 0 || index >= m_modems.size())
        return;

    const OfonoModem modem = m_modems.at(index);
    const QString path = modem.path.path();
    const QStringList interfaces =
            modem.properties.value(QStringLiteral("Interfaces")).toStringList();
    const QString base = baseSimLabel(index);

    if (interfaces.contains(QStringLiteral("org.ofono.NetworkRegistration"))) {
        QDBusInterface *iface = new QDBusInterface(
            QStringLiteral("org.ofono"),
            path,
            QStringLiteral("org.ofono.NetworkRegistration"),
            m_bus,
            this);
        iface->setTimeout(5000);

        QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(
            iface->asyncCall(QStringLiteral("GetProperties")), this);

        connect(watcher, &QDBusPendingCallWatcher::finished, this,
                [this, watcher, iface, index, base, path, interfaces](QDBusPendingCallWatcher *) {
            QDBusPendingReply<QVariantMap> reply = *watcher;
            if (!reply.isError()) {
                const QVariantMap p = reply.value();
                QString name = cleanExternalText(p.value(QStringLiteral("Name")).toString());
                if (name.isEmpty()) {
                    const QString mcc = p.value(QStringLiteral("MobileCountryCode")).toString();
                    const QString mnc = p.value(QStringLiteral("MobileNetworkCode")).toString();
                    if (!mcc.isEmpty() && !mnc.isEmpty())
                        name = QStringLiteral("%1/%2").arg(mcc, mnc);
                }

                if (!name.isEmpty() && index < m_simLabels.size()) {
                    m_simLabels[index] = base + QStringLiteral(" — ") + name;
                    emit simListChanged();
                }
            } else if (interfaces.contains(QStringLiteral("org.nemomobile.ofono.SimInfo"))) {
                // Registration can be temporarily unavailable; fall back to SIM SPN.
                QDBusInterface *sim = new QDBusInterface(
                    QStringLiteral("org.ofono"),
                    path,
                    QStringLiteral("org.nemomobile.ofono.SimInfo"),
                    m_bus,
                    this);
                sim->setTimeout(5000);
                QDBusPendingCallWatcher *sw = new QDBusPendingCallWatcher(
                    sim->asyncCall(QStringLiteral("GetServiceProviderName")), this);
                connect(sw, &QDBusPendingCallWatcher::finished, this,
                        [this, sw, sim, index, base](QDBusPendingCallWatcher *) {
                    QDBusPendingReply<QString> sr = *sw;
                    if (!sr.isError() && !cleanExternalText(sr.value()).isEmpty() &&
                            index < m_simLabels.size()) {
                        m_simLabels[index] = base + QStringLiteral(" — ") + cleanExternalText(sr.value());
                        emit simListChanged();
                    }
                    sw->deleteLater();
                    sim->deleteLater();
                });
            }

            watcher->deleteLater();
            iface->deleteLater();
        });
        return;
    }

    if (interfaces.contains(QStringLiteral("org.nemomobile.ofono.SimInfo"))) {
        QDBusInterface *iface = new QDBusInterface(
            QStringLiteral("org.ofono"),
            path,
            QStringLiteral("org.nemomobile.ofono.SimInfo"),
            m_bus,
            this);
        iface->setTimeout(5000);

        QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(
            iface->asyncCall(QStringLiteral("GetServiceProviderName")), this);

        connect(watcher, &QDBusPendingCallWatcher::finished, this,
                [this, watcher, iface, index, base](QDBusPendingCallWatcher *) {
            QDBusPendingReply<QString> reply = *watcher;
            if (!reply.isError() && !cleanExternalText(reply.value()).isEmpty() &&
                    index < m_simLabels.size()) {
                m_simLabels[index] = base + QStringLiteral(" — ") + cleanExternalText(reply.value());
                emit simListChanged();
            }
            watcher->deleteLater();
            iface->deleteLater();
        });
    }
}

void NetworkInfo::selectSim(int index)
{
    if (index < 0 || index >= m_modems.size() || index == m_selectedSim)
        return;

    if (m_refreshing)
        return;

    applySelectedModem(index);
}

void NetworkInfo::applySelectedModem(int index)
{
    if (index < 0 || index >= m_modems.size())
        return;

    ++m_modemGeneration;
    ++m_cellRevision;
    disconnectCellInfoSignals();
    disconnectWatchedCells();

    m_selectedSim = index;
    m_modemPath = m_modems.at(index).path.path();
    m_modemInterfaces = m_modems.at(index).properties.value(
                QStringLiteral("Interfaces")).toStringList();

    clearCellularData();

    connectCellInfoSignals();

    emit selectedSimChanged();
    emit dataChanged();

    refresh();
}

void NetworkInfo::disconnectCellInfoSignals()
{
    if (m_modemPath.isEmpty())
        return;

    m_bus.disconnect(
        QStringLiteral("org.ofono"),
        m_modemPath,
        QStringLiteral("org.nemomobile.ofono.CellInfo"),
        QStringLiteral("CellsAdded"),
        this,
        SLOT(cellsAdded(QList<QDBusObjectPath>,QDBusMessage)));

    m_bus.disconnect(
        QStringLiteral("org.ofono"),
        m_modemPath,
        QStringLiteral("org.nemomobile.ofono.CellInfo"),
        QStringLiteral("CellsRemoved"),
        this,
        SLOT(cellsRemoved(QList<QDBusObjectPath>,QDBusMessage)));

    m_cellInfoSignalsConnected = false;
}

void NetworkInfo::disconnectWatchedCells()
{
    const auto paths = m_watchedCells;
    for (const QString &path : paths)
        unwatchCell(path);
}

void NetworkInfo::unwatchCell(const QString &path)
{
    m_bus.disconnect(
        QStringLiteral("org.ofono"),
        path,
        QStringLiteral("org.nemomobile.ofono.Cell"),
        QStringLiteral("RegisteredChanged"),
        this,
        SLOT(cellRegisteredChanged(bool,QDBusMessage)));

    m_bus.disconnect(
        QStringLiteral("org.ofono"),
        path,
        QStringLiteral("org.nemomobile.ofono.Cell"),
        QStringLiteral("PropertyChanged"),
        this,
        SLOT(cellPropertyChanged(QString,QDBusVariant,QDBusMessage)));
    m_watchedCells.remove(path);
}

void NetworkInfo::clearServingCell()
{
    m_servingCellPath.clear();
    m_servingCellType.clear();
    m_band = m_earfcn = m_cellId = m_eNbId = m_localCellId = QStringLiteral("—");
    m_tac = m_pci = m_rsrp = m_rsrq = m_sinr = m_cqi = m_timingAdvance = QStringLiteral("—");
    updateTechnologyDisplay();
}

void NetworkInfo::clearCellularData()
{
    m_servingCellPath.clear();
    m_servingCellType.clear();

    m_operatorName = QStringLiteral("—");
    m_mccMnc = QStringLiteral("—");
    m_registrationTechnology.clear();
    m_technology = QStringLiteral("—");
    m_nrActive = false;

    m_band = QStringLiteral("—");
    m_bandLabel = tr("Band");
    m_earfcn = QStringLiteral("—");
    m_earfcnLabel = QStringLiteral("EARFCN");
    m_nrBand = QStringLiteral("—");

    m_cellId = QStringLiteral("—");
    m_eNbId = QStringLiteral("—");
    m_localCellId = QStringLiteral("—");
    m_tac = QStringLiteral("—");
    m_pci = QStringLiteral("—");
    m_rsrp = QStringLiteral("—");
    m_rsrq = QStringLiteral("—");
    m_sinr = QStringLiteral("—");
    m_cqi = QStringLiteral("—");
    m_timingAdvance = QStringLiteral("—");
    m_ims = QStringLiteral("—");
}

void NetworkInfo::connectCellInfoSignals()
{
    if (m_cellInfoSignalsConnected || m_modemPath.isEmpty())
        return;

    if (!m_modemInterfaces.contains(QStringLiteral("org.nemomobile.ofono.CellInfo")))
        return;

    const bool added = m_bus.connect(
        QStringLiteral("org.ofono"),
        m_modemPath,
        QStringLiteral("org.nemomobile.ofono.CellInfo"),
        QStringLiteral("CellsAdded"),
        this,
        SLOT(cellsAdded(QList<QDBusObjectPath>,QDBusMessage)));

    const bool removed = m_bus.connect(
        QStringLiteral("org.ofono"),
        m_modemPath,
        QStringLiteral("org.nemomobile.ofono.CellInfo"),
        QStringLiteral("CellsRemoved"),
        this,
        SLOT(cellsRemoved(QList<QDBusObjectPath>,QDBusMessage)));

    m_cellInfoSignalsConnected = added && removed;
    if (!m_cellInfoSignalsConnected)
        disconnectCellInfoSignals();
}

void NetworkInfo::refresh()
{
    if (m_refreshing)
        return;

    if (m_modemPath.isEmpty()) {
        m_status = tr("Searching for modem…");
        emit dataChanged();
        detectModemAsync();
        return;
    }

    m_refreshing = true;
    m_pendingRefreshParts = 4; // registration, IMS, mobile IP, Wi-Fi
    m_refreshWarnings.clear();
    m_status = tr("Refreshing…");
    emit refreshingChanged();
    emit dataChanged();

    if (!m_servingCellPath.isEmpty()) {
        readCellTypeAsync(m_servingCellPath);
        readCellPropertiesAsync(m_servingCellPath);
    } else {
        subscribeCellInfoAsync();
    }

    if (m_modemInterfaces.contains(QStringLiteral("org.ofono.NetworkRegistration"))) {
        readRegistrationAsync();
    } else {
        m_operatorName = selectedSimLabel();
        m_technology = tr("Unavailable");
        m_refreshWarnings << tr("SIM is not registered on the network");
        emit dataChanged();
        finishRefreshPart();
    }

    readImsAsync();
    readMobileIpAsync();
    readWifiAsync();
}

void NetworkInfo::finishRefreshPart()
{
    if (m_pendingRefreshParts > 0)
        --m_pendingRefreshParts;

    if (m_pendingRefreshParts != 0)
        return;

    m_refreshing = false;
    const QString when = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"));
    if (m_refreshWarnings.isEmpty())
        m_status = tr("Updated %1").arg(when);
    else
        m_status = tr("Updated %1 — %2")
                .arg(when, m_refreshWarnings.join(QStringLiteral("; ")));

    emit refreshingChanged();
    emit dataChanged();
}

void NetworkInfo::subscribeCellInfoAsync()
{
    if (m_modemPath.isEmpty() ||
            !m_modemInterfaces.contains(QStringLiteral("org.nemomobile.ofono.CellInfo")))
        return;

    QDBusInterface *iface = new QDBusInterface(
        QStringLiteral("org.ofono"),
        m_modemPath,
        QStringLiteral("org.nemomobile.ofono.CellInfo"),
        m_bus,
        this);
    iface->setTimeout(5000);

    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(
        iface->asyncCall(QStringLiteral("GetCells")), this);

    const quint64 generation = m_modemGeneration;
    const quint64 revision = m_cellRevision;
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, watcher, iface, generation, revision](QDBusPendingCallWatcher *) {
        if (generation != m_modemGeneration || revision != m_cellRevision) {
            watcher->deleteLater();
            iface->deleteLater();
            return;
        }
        QDBusPendingReply<QList<QDBusObjectPath>> reply = *watcher;
        if (!reply.isError()) {
            for (const QDBusObjectPath &cell : reply.value())
                readCellAsync(cell.path());
        }
        watcher->deleteLater();
        iface->deleteLater();
    });
}

void NetworkInfo::cellsAdded(const QList<QDBusObjectPath> &cells, const QDBusMessage &message)
{
    if (message.path() != m_modemPath)
        return;
    for (const QDBusObjectPath &cell : cells)
        readCellAsync(cell.path());
}

void NetworkInfo::cellsRemoved(const QList<QDBusObjectPath> &cells, const QDBusMessage &message)
{
    if (message.path() != m_modemPath)
        return;
    ++m_cellRevision;
    for (const QDBusObjectPath &cell : cells) {
        unwatchCell(cell.path());
        if (cell.path() == m_servingCellPath) {
            clearServingCell();
            m_status = tr("Serving cell removed, waiting for a new one…");
            emit dataChanged();
        }
    }
    subscribeCellInfoAsync();
}

void NetworkInfo::readCellAsync(const QString &path)
{
    watchCell(path);
    QDBusInterface *iface = new QDBusInterface(
        QStringLiteral("org.ofono"),
        path,
        QStringLiteral("org.nemomobile.ofono.Cell"),
        m_bus,
        this);
    iface->setTimeout(5000);

    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(
        iface->asyncCall(QStringLiteral("GetRegistered")), this);

    const quint64 generation = m_modemGeneration;
    const quint64 revision = m_cellRevision;
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, watcher, iface, generation, revision, path](QDBusPendingCallWatcher *) {
        if (generation != m_modemGeneration || revision != m_cellRevision || !m_watchedCells.contains(path)) {
            watcher->deleteLater();
            iface->deleteLater();
            return;
        }
        QDBusPendingReply<bool> reply = *watcher;
        if (!reply.isError() && reply.value()) {
            if (m_servingCellPath != path)
                clearServingCell();
            m_servingCellPath = path;
            readCellTypeAsync(path);
            readCellPropertiesAsync(path);
        }
        watcher->deleteLater();
        iface->deleteLater();
    });
}

void NetworkInfo::readCellTypeAsync(const QString &path)
{
    QDBusInterface *iface = new QDBusInterface(
        QStringLiteral("org.ofono"),
        path,
        QStringLiteral("org.nemomobile.ofono.Cell"),
        m_bus,
        this);
    iface->setTimeout(5000);

    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(
        iface->asyncCall(QStringLiteral("GetType")), this);

    const quint64 generation = m_modemGeneration;
    const quint64 revision = m_cellRevision;
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, watcher, iface, generation, revision, path](QDBusPendingCallWatcher *) {
        if (generation != m_modemGeneration || revision != m_cellRevision || path != m_servingCellPath) {
            watcher->deleteLater();
            iface->deleteLater();
            return;
        }
        QDBusPendingReply<QString> reply = *watcher;
        if (!reply.isError()) {
            m_servingCellType = reply.value().toLower();
            if (m_servingCellType == QStringLiteral("nr")) {
                // Do not carry an old LTE band/channel into a true NR serving cell.
                m_band = QStringLiteral("—");
                m_earfcn = QStringLiteral("—");
            }
            updateTechnologyDisplay();
            emit dataChanged();
        }
        watcher->deleteLater();
        iface->deleteLater();
    });
}

void NetworkInfo::readCellPropertiesAsync(const QString &path)
{
    QDBusInterface *iface = new QDBusInterface(
        QStringLiteral("org.ofono"),
        path,
        QStringLiteral("org.nemomobile.ofono.Cell"),
        m_bus,
        this);
    iface->setTimeout(5000);

    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(
        iface->asyncCall(QStringLiteral("GetProperties")), this);

    const quint64 generation = m_modemGeneration;
    const quint64 revision = m_cellRevision;
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, watcher, iface, generation, revision, path](QDBusPendingCallWatcher *) {
        if (generation != m_modemGeneration || revision != m_cellRevision || path != m_servingCellPath) {
            watcher->deleteLater();
            iface->deleteLater();
            return;
        }
        QDBusPendingReply<QVariantMap> reply = *watcher;
        if (!reply.isError()) {
            const QVariantMap p = reply.value();

            if (m_mccMnc == QStringLiteral("—") &&
                    p.contains(QStringLiteral("mcc")) && p.contains(QStringLiteral("mnc")))
                m_mccMnc = QStringLiteral("%1 / %2")
                        .arg(p.value(QStringLiteral("mcc")).toInt())
                        .arg(p.value(QStringLiteral("mnc")).toInt());

            if (p.contains(QStringLiteral("ci")))
                updateLteCellIdentity(p.value(QStringLiteral("ci")).toUInt());
            if (p.contains(QStringLiteral("pci")))
                m_pci = QString::number(p.value(QStringLiteral("pci")).toInt());
            if (p.contains(QStringLiteral("tac")))
                m_tac = QString::number(p.value(QStringLiteral("tac")).toInt());

            // Sailfish CellInfo currently exposes the LTE anchor EARFCN on the
            // tested MediaTek stack even while NetworkRegistration reports NR.
            if (p.contains(QStringLiteral("earfcn"))) {
                const int e = p.value(QStringLiteral("earfcn")).toInt();
                m_earfcn = QString::number(e);
                m_band = lteBandFromEarfcn(e);
            }

            if (p.contains(QStringLiteral("rsrp"))) {
                const int v = p.value(QStringLiteral("rsrp")).toInt();
                m_rsrp = QStringLiteral("-%1 dBm (raw %1)").arg(v);
            }
            if (p.contains(QStringLiteral("rsrq"))) {
                const int v = p.value(QStringLiteral("rsrq")).toInt();
                m_rsrq = QStringLiteral("-%1 dB (raw %1)").arg(v);
            }
            if (p.contains(QStringLiteral("rssnr"))) {
                const int v = p.value(QStringLiteral("rssnr")).toInt();
                m_sinr = QStringLiteral("%1 dB (raw %2)")
                        .arg(v / 10.0, 0, 'f', 1)
                        .arg(v);
            }
            if (p.contains(QStringLiteral("cqi")))
                m_cqi = QString::number(p.value(QStringLiteral("cqi")).toInt());
            if (p.contains(QStringLiteral("timingAdvance")))
                m_timingAdvance = QString::number(
                            p.value(QStringLiteral("timingAdvance")).toInt())
                        + QStringLiteral(" (raw)");

            updateTechnologyDisplay();
            emit dataChanged();
        }
        watcher->deleteLater();
        iface->deleteLater();
    });
}

void NetworkInfo::watchCell(const QString &path)
{
    if (m_watchedCells.contains(path))
        return;

    m_watchedCells.insert(path);

    m_bus.connect(
        QStringLiteral("org.ofono"),
        path,
        QStringLiteral("org.nemomobile.ofono.Cell"),
        QStringLiteral("RegisteredChanged"),
        this,
        SLOT(cellRegisteredChanged(bool,QDBusMessage)));

    m_bus.connect(
        QStringLiteral("org.ofono"),
        path,
        QStringLiteral("org.nemomobile.ofono.Cell"),
        QStringLiteral("PropertyChanged"),
        this,
        SLOT(cellPropertyChanged(QString,QDBusVariant,QDBusMessage)));
}

void NetworkInfo::cellRegisteredChanged(bool registered, const QDBusMessage &message)
{
    if (!m_watchedCells.contains(message.path()))
        return;
    ++m_cellRevision;
    if (!registered && message.path() == m_servingCellPath) {
        clearServingCell();
        emit dataChanged();
    }
    subscribeCellInfoAsync();
}

void NetworkInfo::cellPropertyChanged(const QString &name, const QDBusVariant &value, const QDBusMessage &message)
{
    if (message.path() != m_servingCellPath || !m_watchedCells.contains(message.path()))
        return;
    if (name == QStringLiteral("rsrp")) {
        const int v = value.variant().toInt();
        m_rsrp = QStringLiteral("-%1 dBm (raw %1)").arg(v);
    } else if (name == QStringLiteral("rsrq")) {
        const int v = value.variant().toInt();
        m_rsrq = QStringLiteral("-%1 dB (raw %1)").arg(v);
    } else if (name == QStringLiteral("rssnr")) {
        const int v = value.variant().toInt();
        m_sinr = QStringLiteral("%1 dB (raw %2)")
                .arg(v / 10.0, 0, 'f', 1)
                .arg(v);
    } else if (name == QStringLiteral("pci")) {
        m_pci = QString::number(value.variant().toInt());
    } else if (name == QStringLiteral("tac")) {
        m_tac = QString::number(value.variant().toInt());
    } else if (name == QStringLiteral("ci")) {
        updateLteCellIdentity(value.variant().toUInt());
    } else if (name == QStringLiteral("earfcn")) {
        const int e = value.variant().toInt();
        m_earfcn = QString::number(e);
        m_band = lteBandFromEarfcn(e);
    } else if (name == QStringLiteral("cqi")) {
        m_cqi = QString::number(value.variant().toInt());
    } else if (name == QStringLiteral("timingAdvance")) {
        m_timingAdvance = QString::number(value.variant().toInt()) + QStringLiteral(" (raw)");
    }

    updateTechnologyDisplay();
    emit dataChanged();
}

void NetworkInfo::updateLteCellIdentity(quint32 ci)
{
    // LTE E-UTRAN Cell Identifier (ECI) is 28 bits:
    // upper 20 bits = eNodeB ID, lower 8 bits = local Cell ID.
    // 0x0fffffff is commonly used by telephony stacks as "unknown".
    if (ci == 0x0fffffffU) {
        m_cellId = QStringLiteral("—");
        m_eNbId = QStringLiteral("—");
        m_localCellId = QStringLiteral("—");
        return;
    }

    m_cellId = QString::number(ci);
    m_eNbId = QString::number(ci >> 8);
    m_localCellId = QString::number(ci & 0xffU);
}

void NetworkInfo::updateTechnologyDisplay()
{
    const QString raw = m_registrationTechnology.toLower();
    m_nrActive = (raw == QStringLiteral("nr") || raw == QStringLiteral("5g"));

    if (m_nrActive) {
        if (m_servingCellType == QStringLiteral("lte"))
            m_technology = QStringLiteral("5G NSA");
        else if (m_servingCellType == QStringLiteral("nr"))
            m_technology = QStringLiteral("5G SA");
        else
            m_technology = QStringLiteral("5G NR");

        if (m_servingCellType == QStringLiteral("nr")) {
            m_bandLabel = tr("NR band");
            m_earfcnLabel = QStringLiteral("NR-ARFCN");
        } else {
            m_bandLabel = tr("LTE anchor");
            m_earfcnLabel = tr("LTE EARFCN");
        }
        // Current oFono/CellInfo on the tested device does not expose a
        // separate NR cell/NRARFCN, so never invent an NR band.
        m_nrBand = tr("Unavailable");
        return;
    }

    m_nrBand = QStringLiteral("—");
    m_bandLabel = tr("Band");
    m_earfcnLabel = QStringLiteral("EARFCN");

    if (raw == QStringLiteral("lte"))
        m_technology = QStringLiteral("LTE");
    else if (raw == QStringLiteral("umts"))
        m_technology = QStringLiteral("UMTS");
    else if (raw == QStringLiteral("gsm"))
        m_technology = QStringLiteral("GSM");
    else if (!raw.isEmpty())
        m_technology = raw.toUpper();
    else
        m_technology = QStringLiteral("—");
}

void NetworkInfo::readRegistrationAsync()
{
    QDBusInterface *iface = new QDBusInterface(
        QStringLiteral("org.ofono"),
        m_modemPath,
        QStringLiteral("org.ofono.NetworkRegistration"),
        m_bus,
        this);
    iface->setTimeout(5000);

    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(
        iface->asyncCall(QStringLiteral("GetProperties")), this);

    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, watcher, iface](QDBusPendingCallWatcher *) {
        QDBusPendingReply<QVariantMap> reply = *watcher;
        if (!reply.isError()) {
            const QVariantMap p = reply.value();

            const QString mcc = p.value(QStringLiteral("MobileCountryCode")).toString();
            const QString mnc = p.value(QStringLiteral("MobileNetworkCode")).toString();

            if (!mcc.isEmpty() && !mnc.isEmpty())
                m_mccMnc = mcc + QStringLiteral(" / ") + mnc;

            const QString name = cleanExternalText(p.value(QStringLiteral("Name")).toString());
            if (!name.isEmpty())
                m_operatorName = name;
            else if (!mcc.isEmpty() && !mnc.isEmpty())
                m_operatorName = QStringLiteral("%1/%2").arg(mcc, mnc);
            else
                m_operatorName = QStringLiteral("—");

            m_registrationTechnology = p.value(
                        QStringLiteral("Technology")).toString().toLower();
            updateTechnologyDisplay();

            if (p.contains(QStringLiteral("CellId")) && m_cellId == QStringLiteral("—"))
                updateLteCellIdentity(p.value(QStringLiteral("CellId")).toUInt());

            emit dataChanged();
        } else {
            m_refreshWarnings << tr("oFono registration unavailable");
        }
        watcher->deleteLater();
        iface->deleteLater();
        finishRefreshPart();
    });
}

void NetworkInfo::readImsAsync()
{
    if (!m_modemInterfaces.contains(QStringLiteral("org.ofono.IpMultimediaSystem"))) {
        m_ims = tr("Unavailable");
        emit dataChanged();
        finishRefreshPart();
        return;
    }

    QDBusInterface *iface = new QDBusInterface(
        QStringLiteral("org.ofono"),
        m_modemPath,
        QStringLiteral("org.ofono.IpMultimediaSystem"),
        m_bus,
        this);
    iface->setTimeout(5000);

    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(
        iface->asyncCall(QStringLiteral("GetProperties")), this);

    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, watcher, iface](QDBusPendingCallWatcher *) {
        QDBusPendingReply<QVariantMap> reply = *watcher;
        if (!reply.isError()) {
            const QVariantMap p = reply.value();
            if (p.value(QStringLiteral("Registered")).toBool()) {
                QStringList caps;
                if (p.value(QStringLiteral("VoiceCapable")).toBool())
                    caps << tr("voice");
                if (p.value(QStringLiteral("SmsCapable")).toBool())
                    caps << QStringLiteral("SMS");
                m_ims = tr("Registered");
                if (!caps.isEmpty())
                    m_ims += QStringLiteral(" (%1)").arg(caps.join(QStringLiteral(", ")));
            } else {
                m_ims = tr("Not registered");
            }
            emit dataChanged();
        } else {
            m_ims = tr("Unavailable");
            m_refreshWarnings << tr("IMS unavailable");
        }
        watcher->deleteLater();
        iface->deleteLater();
        finishRefreshPart();
    });
}

QString NetworkInfo::findProgram(const QString &name) const
{
    const QStringList allowed = {QStringLiteral("iw"), QStringLiteral("ip"),
                                 QStringLiteral("wpa_cli"), QStringLiteral("resolvectl"),
                                 QStringLiteral("systemd-resolve")};
    if (!allowed.contains(name))
        return QString();

    const QStringList candidates = QStringList()
            << QStringLiteral("/usr/bin/") + name
            << QStringLiteral("/usr/sbin/") + name
            << QStringLiteral("/bin/") + name
            << QStringLiteral("/sbin/") + name;

    for (const QString &candidate : candidates) {
        if (QFileInfo(candidate).isFile() && QFileInfo(candidate).isExecutable())
            return candidate;
    }
    return QString();
}

QString NetworkInfo::detectWifiInterface(const QString &output) const
{
    QString current;
    QString firstManaged;
    QString connectedManaged;
    bool managed = false;
    bool hasSsid = false;

    auto finishCurrent = [&]() {
        if (!validInterface(current) || !managed)
            return;
        if (firstManaged.isEmpty())
            firstManaged = current;
        if (hasSsid && connectedManaged.isEmpty())
            connectedManaged = current;
    };

    const QStringList lines = output.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QString t = line.trimmed();
        if (t.startsWith(QStringLiteral("Interface "))) {
            finishCurrent();
            current = t.mid(QStringLiteral("Interface ").size()).trimmed();
            managed = false;
            hasSsid = false;
        } else if (t == QStringLiteral("type managed")) {
            managed = true;
        } else if (t.startsWith(QStringLiteral("ssid "))) {
            hasSsid = true;
        }
    }
    finishCurrent();

    return !connectedManaged.isEmpty() ? connectedManaged : firstManaged;
}


void NetworkInfo::readMobileIpAsync()
{
    m_mobileIpEntries.clear();
    emit dataChanged();

    const QString ip = findProgram(QStringLiteral("ip"));
    if (ip.isEmpty()) {
        m_refreshWarnings << tr("Mobile IP: missing program ip");
        emit dataChanged();
        finishRefreshPart();
        return;
    }

    DiagnosticProcess *addr = new DiagnosticProcess(this);
    connect(addr, static_cast<void(QProcess::*)(int,QProcess::ExitStatus)>(&QProcess::finished), this,
            [this, addr](int code, QProcess::ExitStatus exitStatus) {
        const QString out = QString::fromUtf8(addr->readAllStandardOutput());
        const QString err = cleanExternalText(QString::fromUtf8(addr->readAllStandardError()));
        if (addr->succeeded(code, exitStatus)) {
            parseMobileAddresses(out);
        } else {
            m_refreshWarnings << tr("Mobile IP: %1")
                    .arg(err.isEmpty() ? tr("error") : err);
        }
        addr->deleteLater();
        emit dataChanged();
        finishRefreshPart();
    });
    connect(addr, &QProcess::errorOccurred, this,
            [this, addr](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        m_refreshWarnings << tr("Mobile IP: cannot start ip (%1)")
                .arg(addr->errorString());
        addr->deleteLater();
        emit dataChanged();
        finishRefreshPart();
    });

    // AIDA64 exposes the same kernel network interfaces.  On the tested
    // MediaTek Sailfish device the packet-data interfaces are named ccmniN.
    // Do not map ccmniN to SIM slots: one SIM can have several PDP contexts.
    addr->start(ip, QStringList() << QStringLiteral("-o")
                                  << QStringLiteral("addr")
                                  << QStringLiteral("show"));
}

void NetworkInfo::parseMobileAddresses(const QString &output)
{
    QVariantList entries;
    const QRegularExpression re(
                QStringLiteral("^\\d+:\\s+(ccmni\\d+)\\s+(inet6?)\\s+([^\\s]+)"));

    const QStringList lines = output.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QRegularExpressionMatch match = re.match(line.trimmed());
        if (!match.hasMatch())
            continue;

        QVariantMap item;
        item.insert(QStringLiteral("name"), match.captured(1));
        item.insert(QStringLiteral("family"),
                    match.captured(2) == QStringLiteral("inet6")
                    ? QStringLiteral("IPv6") : QStringLiteral("IPv4"));
        item.insert(QStringLiteral("address"), match.captured(3));
        entries.append(item);
    }

    m_mobileIpEntries = entries;
}

void NetworkInfo::readWifiAsync()
{
    m_wifiInterface = QStringLiteral("—");
    m_wifiSsid = m_wifiBssid = m_wifiStandard = m_wifiBand = m_wifiChannel = QStringLiteral("—");
    m_wifiChannelWidth = m_wifiFrequency = m_wifiRssi = QStringLiteral("—");
    m_wifiRxRate = m_wifiTxRate = m_wifiNss = QStringLiteral("—");
    m_wifiIp = m_wifiIpv6 = m_wifiGateway = m_wifiGateway6 = m_wifiDns = QStringLiteral("—");
    m_wifiStatus = tr("Loading…");
    emit dataChanged();

    const QString iw = findProgram(QStringLiteral("iw"));
    const QString ip = findProgram(QStringLiteral("ip"));

    if (iw.isEmpty() || ip.isEmpty()) {
        QStringList missing;
        if (iw.isEmpty()) missing << QStringLiteral("iw");
        if (ip.isEmpty()) missing << QStringLiteral("ip");
        m_wifiStatus = tr("Missing program: %1").arg(missing.join(QStringLiteral(", ")));
        m_refreshWarnings << QStringLiteral("Wi-Fi: %1").arg(m_wifiStatus);
        emit dataChanged();
        finishRefreshPart();
        return;
    }

    QString dnsTool = findProgram(QStringLiteral("resolvectl"));
    if (dnsTool.isEmpty())
        dnsTool = findProgram(QStringLiteral("systemd-resolve"));

    // Optional source for the actual negotiated Wi-Fi generation. Some
    // drivers omit HE/VHT details from `iw link`, while wpa_supplicant still
    // exposes wifi_generation. Failure remains silent and iw is used as a
    // fallback.
    const QString wpaCli = findProgram(QStringLiteral("wpa_cli"));

    DiagnosticProcess *dev = new DiagnosticProcess(this);
    connect(dev, static_cast<void(QProcess::*)(int,QProcess::ExitStatus)>(&QProcess::finished), this,
            [this, dev, iw, ip, dnsTool, wpaCli](int code, QProcess::ExitStatus exitStatus) {
        const QString out = QString::fromUtf8(dev->readAllStandardOutput());
        const QString err = cleanExternalText(QString::fromUtf8(dev->readAllStandardError()));
        dev->deleteLater();

        if (!dev->succeeded(code, exitStatus)) {
            m_wifiStatus = QStringLiteral("iw dev: %1")
                    .arg(err.isEmpty() ? tr("no data") : err);
            m_refreshWarnings << QStringLiteral("Wi-Fi: %1").arg(m_wifiStatus);
            emit dataChanged();
            finishRefreshPart();
            return;
        }

        const QString iface = detectWifiInterface(out);
        if (iface.isEmpty()) {
            m_wifiStatus = tr("Wi-Fi interface not found");
            emit dataChanged();
            finishRefreshPart();
            return;
        }

        m_wifiInterface = iface;
        parseWifiDeviceInfo(out, iface);
        emit dataChanged();
        readWifiInterfaceAsync(iw, ip, dnsTool, wpaCli, iface);
    });
    connect(dev, &QProcess::errorOccurred, this,
            [this, dev](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        m_wifiStatus = tr("iw: cannot start (%1)").arg(dev->errorString());
        m_refreshWarnings << QStringLiteral("Wi-Fi: %1").arg(m_wifiStatus);
        dev->deleteLater();
        emit dataChanged();
        finishRefreshPart();
    });
    dev->start(iw, QStringList() << QStringLiteral("dev"));
}

void NetworkInfo::readWifiInterfaceAsync(const QString &iw, const QString &ip,
                                         const QString &dnsTool, const QString &wpaCli,
                                         const QString &iface)
{
    struct SharedState {
        // Link, cached scan, addresses, IPv4 route, IPv6 route and DNS.
        int pending = 6;
        bool disconnected = false;
        QStringList errors;
    };

    const auto state = QSharedPointer<SharedState>::create();
    if (!wpaCli.isEmpty())
        ++state->pending;

    auto done = [this, state]() {
        --state->pending;
        if (state->pending != 0)
            return;

        if (state->disconnected) {
            m_wifiDns = QStringLiteral("—");
            m_wifiStatus = tr("Disconnected");
        } else if (state->errors.isEmpty()) {
            m_wifiStatus = QStringLiteral("OK");
        } else {
            m_wifiStatus = state->errors.join(QStringLiteral("; "));
            m_refreshWarnings << QStringLiteral("Wi-Fi: %1").arg(m_wifiStatus);
        }

        emit dataChanged();
        finishRefreshPart();
    };

    DiagnosticProcess *link = new DiagnosticProcess(this);
    connect(link, static_cast<void(QProcess::*)(int,QProcess::ExitStatus)>(&QProcess::finished), this,
            [this, link, state, done](int code, QProcess::ExitStatus exitStatus) {
        const QString out = QString::fromUtf8(link->readAllStandardOutput());
        const QString err = cleanExternalText(QString::fromUtf8(link->readAllStandardError()));
        if (link->succeeded(code, exitStatus)) {
            if (out.contains(QStringLiteral("Not connected"), Qt::CaseInsensitive))
                state->disconnected = true;
            else
                parseWifiLink(out);
        } else {
            state->errors << QStringLiteral("iw: %1")
                    .arg(err.isEmpty() ? tr("no data") : err);
        }
        link->deleteLater();
        done();
    });
    connect(link, &QProcess::errorOccurred, this,
            [this, link, state, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        state->errors << tr("iw: cannot start (%1)").arg(link->errorString());
        link->deleteLater();
        done();
    });
    link->start(iw, QStringList() << QStringLiteral("dev") << iface << QStringLiteral("link"));

    // Cached scan data can expose the current BSS channel width on drivers
    // which omit it from `iw dev` and `iw ... link`. This does not trigger a
    // new scan. Failure is ignored because it is an optional enrichment path.
    DiagnosticProcess *scan = new DiagnosticProcess(this);
    connect(scan, static_cast<void(QProcess::*)(int,QProcess::ExitStatus)>(&QProcess::finished), this,
            [this, scan, done](int code, QProcess::ExitStatus exitStatus) {
        if (scan->succeeded(code, exitStatus))
            parseWifiScanDump(QString::fromUtf8(scan->readAllStandardOutput()));
        scan->deleteLater();
        done();
    });
    connect(scan, &QProcess::errorOccurred, this,
            [scan, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        scan->deleteLater();
        done();
    });
    scan->start(iw, QStringList() << QStringLiteral("dev") << iface
                                  << QStringLiteral("scan") << QStringLiteral("dump"));

    if (!wpaCli.isEmpty()) {
        DiagnosticProcess *wpa = new DiagnosticProcess(this);
        connect(wpa, static_cast<void(QProcess::*)(int,QProcess::ExitStatus)>(&QProcess::finished), this,
                [this, wpa, done](int code, QProcess::ExitStatus exitStatus) {
            if (wpa->succeeded(code, exitStatus))
                parseWifiWpaStatus(QString::fromUtf8(wpa->readAllStandardOutput()));
            wpa->deleteLater();
            done();
        });
        connect(wpa, &QProcess::errorOccurred, this,
                [wpa, done](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart)
                return;
            wpa->deleteLater();
            done();
        });
        wpa->start(wpaCli, QStringList() << QStringLiteral("-i") << iface
                                         << QStringLiteral("status"));
    }

    DiagnosticProcess *addr = new DiagnosticProcess(this);
    connect(addr, static_cast<void(QProcess::*)(int,QProcess::ExitStatus)>(&QProcess::finished), this,
            [this, addr, state, done](int code, QProcess::ExitStatus exitStatus) {
        const QString out = QString::fromUtf8(addr->readAllStandardOutput());
        const QString err = cleanExternalText(QString::fromUtf8(addr->readAllStandardError()));
        if (addr->succeeded(code, exitStatus))
            parseWifiAddress(out);
        else
            state->errors << QStringLiteral("ip addr: %1")
                    .arg(err.isEmpty() ? tr("error") : err);
        addr->deleteLater();
        done();
    });
    connect(addr, &QProcess::errorOccurred, this,
            [this, addr, state, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        state->errors << tr("ip addr: cannot start (%1)").arg(addr->errorString());
        addr->deleteLater();
        done();
    });
    // Read both IPv4 and IPv6 addresses. This also exposes an IPv6 link-local
    // address on networks without routed IPv6, which is useful for diagnostics.
    addr->start(ip, QStringList() << QStringLiteral("-o")
                                  << QStringLiteral("addr") << QStringLiteral("show")
                                  << QStringLiteral("dev") << iface);

    DiagnosticProcess *route = new DiagnosticProcess(this);
    connect(route, static_cast<void(QProcess::*)(int,QProcess::ExitStatus)>(&QProcess::finished), this,
            [this, route, state, done](int code, QProcess::ExitStatus exitStatus) {
        const QString out = QString::fromUtf8(route->readAllStandardOutput());
        const QString err = cleanExternalText(QString::fromUtf8(route->readAllStandardError()));
        if (route->succeeded(code, exitStatus))
            parseWifiRoute(out);
        else
            state->errors << QStringLiteral("ip route: %1")
                    .arg(err.isEmpty() ? tr("error") : err);
        route->deleteLater();
        done();
    });
    connect(route, &QProcess::errorOccurred, this,
            [this, route, state, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        state->errors << tr("ip route: cannot start (%1)").arg(route->errorString());
        route->deleteLater();
        done();
    });
    route->start(ip, QStringList() << QStringLiteral("route") << QStringLiteral("show")
                                   << QStringLiteral("default") << QStringLiteral("dev") << iface);

    DiagnosticProcess *route6 = new DiagnosticProcess(this);
    connect(route6, static_cast<void(QProcess::*)(int,QProcess::ExitStatus)>(&QProcess::finished), this,
            [this, route6, state, done](int code, QProcess::ExitStatus exitStatus) {
        const QString out = QString::fromUtf8(route6->readAllStandardOutput());
        const QString err = cleanExternalText(QString::fromUtf8(route6->readAllStandardError()));
        if (route6->succeeded(code, exitStatus))
            parseWifiRoute6(out);
        else
            state->errors << QStringLiteral("ip -6 route: %1")
                    .arg(err.isEmpty() ? tr("error") : err);
        route6->deleteLater();
        done();
    });
    connect(route6, &QProcess::errorOccurred, this,
            [this, route6, state, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        state->errors << tr("ip -6 route: cannot start (%1)").arg(route6->errorString());
        route6->deleteLater();
        done();
    });
    route6->start(ip, QStringList() << QStringLiteral("-6") << QStringLiteral("route")
                                    << QStringLiteral("show") << QStringLiteral("default")
                                    << QStringLiteral("dev") << iface);

    const auto request = QDBusMessage::createMethodCall(
                QStringLiteral("net.connman"), QStringLiteral("/"),
                QStringLiteral("net.connman.Manager"), QStringLiteral("GetServices"));
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(request, 5000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, watcher, iface, dnsTool, done](QDBusPendingCallWatcher *) {
        const QDBusPendingReply<OfonoModemList> reply = *watcher;
        const QStringList servers = reply.isError() ? QStringList() : connmanWifiDns(reply.value(), iface);
        watcher->deleteLater();
        if (!servers.isEmpty()) {
            m_wifiDns = servers.join(QStringLiteral(", "));
            done();
            return;
        }
        // Optional fallback for environments where the executable is visible.
        if (!dnsTool.isEmpty()) {
            DiagnosticProcess *dns = new DiagnosticProcess(this);
            connect(dns, static_cast<void(QProcess::*)(int,QProcess::ExitStatus)>(&QProcess::finished), this,
                    [this, dns, done](int code, QProcess::ExitStatus exitStatus) {
                if (dns->succeeded(code, exitStatus))
                    parseWifiDns(QString::fromUtf8(dns->readAllStandardOutput()));
                dns->deleteLater();
                done();
            });
            connect(dns, &QProcess::errorOccurred, this,
                    [dns, done](QProcess::ProcessError error) {
                if (error != QProcess::FailedToStart)
                    return;
                dns->deleteLater();
                done();
            });
    
            if (QFileInfo(dnsTool).fileName() == QStringLiteral("resolvectl"))
                dns->start(dnsTool, QStringList() << QStringLiteral("dns") << iface);
            else
                dns->start(dnsTool, QStringList() << QStringLiteral("--status") << iface);
        } else {
            done();
        }
    });
}

void NetworkInfo::parseWifiDeviceInfo(const QString &output, const QString &iface)
{
    // Parse only the selected interface block from `iw dev`.  This output
    // often exposes the channel width even when `iw ... link` omits it.
    QStringList block;
    bool inSelected = false;

    const QStringList lines = output.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QStringLiteral("Interface "))) {
            const QString current = trimmed.mid(QStringLiteral("Interface ").size()).trimmed();
            if (inSelected && current != iface)
                break;
            inSelected = (current == iface);
            continue;
        }
        if (inSelected)
            block << trimmed;
    }

    const QString selected = block.join(QStringLiteral("\n"));
    QRegularExpression re(QStringLiteral(
        "\\bchannel\\s+([0-9]+)\\s+\\(([0-9]+)\\s+MHz\\),\\s+width:\\s*([0-9.]+)\\s+MHz"));
    const QRegularExpressionMatch m = re.match(selected);
    if (!m.hasMatch())
        return;

    m_wifiChannel = m.captured(1);
    const int mhz = m.captured(2).toInt();
    m_wifiFrequency = QStringLiteral("%1 MHz").arg(mhz);
    m_wifiChannelWidth = m.captured(3) + QStringLiteral(" MHz");

    if (mhz >= 2400 && mhz < 2500)
        m_wifiBand = QStringLiteral("2.4 GHz");
    else if (mhz >= 4900 && mhz < 5925)
        m_wifiBand = QStringLiteral("5 GHz");
    else if (mhz >= 5925)
        m_wifiBand = QStringLiteral("6 GHz");
}

void NetworkInfo::parseWifiLink(const QString &output)
{
    QRegularExpression re;
    QRegularExpressionMatch m;

    re.setPattern(QStringLiteral("Connected to\\s+([^\\s]+)"));
    m = re.match(output);
    if (m.hasMatch()) m_wifiBssid = cleanExternalText(m.captured(1));

    re.setPattern(QStringLiteral("\\bSSID:\\s*(.+)"));
    m = re.match(output);
    if (m.hasMatch()) m_wifiSsid = cleanExternalText(m.captured(1));

    re.setPattern(QStringLiteral("\\bfreq:\\s*([0-9.]+)"));
    m = re.match(output);
    if (m.hasMatch()) {
        const int mhz = qRound(m.captured(1).toDouble());
        m_wifiFrequency = QStringLiteral("%1 MHz").arg(mhz);
        const int channel = wifiChannelFromFrequency(mhz);
        m_wifiChannel = channel > 0 ? QString::number(channel) : QStringLiteral("—");
        if (mhz >= 2400 && mhz < 2500) m_wifiBand = QStringLiteral("2.4 GHz");
        else if (mhz >= 4900 && mhz < 5925) m_wifiBand = QStringLiteral("5 GHz");
        else if (mhz >= 5925) m_wifiBand = QStringLiteral("6 GHz");
    }

    re.setPattern(QStringLiteral("\\bsignal:\\s*(-?[0-9.]+)\\s*dBm"));
    m = re.match(output);
    if (m.hasMatch()) m_wifiRssi = m.captured(1) + QStringLiteral(" dBm");

    QString rxDetails;
    QString txDetails;

    re.setPattern(QStringLiteral("\\brx bitrate:\\s*([^\\n]+)"));
    m = re.match(output);
    if (m.hasMatch()) {
        rxDetails = m.captured(1).trimmed();
        m_wifiRxRate = rxDetails;
    }

    re.setPattern(QStringLiteral("\\btx bitrate:\\s*([^\\n]+)"));
    m = re.match(output);
    if (m.hasMatch()) {
        txDetails = m.captured(1).trimmed();
        m_wifiTxRate = txDetails;
    }

    // The bitrate lines emitted by iw carry PHY details such as
    // "160MHz HE-MCS 6 HE-NSS 2". We report only information explicitly
    // exposed by the driver.
    const QString phyDetails = rxDetails + QLatin1Char(' ') + txDetails;

    // Fallback standard detection. wpa_supplicant's wifi_generation, when
    // available, is parsed separately and may override this value.
    if (m_wifiStandard == QStringLiteral("—")) {
        if (phyDetails.contains(QRegularExpression(QStringLiteral("\\bEHT(?:-|\\b)"))))
            m_wifiStandard = QStringLiteral("Wi-Fi 7 / 802.11be");
        else if (phyDetails.contains(QRegularExpression(QStringLiteral("\\bHE(?:-|\\b)"))))
            m_wifiStandard = QStringLiteral("Wi-Fi 6 / 802.11ax");
        else if (phyDetails.contains(QRegularExpression(QStringLiteral("\\bVHT(?:-|\\b)"))))
            m_wifiStandard = QStringLiteral("Wi-Fi 5 / 802.11ac");
        else if (phyDetails.contains(QRegularExpression(QStringLiteral("\\bHT(?:-|\\b)"))))
            m_wifiStandard = QStringLiteral("Wi-Fi 4 / 802.11n");
    }

    // `iw dev` is preferred for channel width. Use the current rate only as a
    // fallback when the interface block did not expose a width.
    if (m_wifiChannelWidth == QStringLiteral("—")) {
        QRegularExpression widthRe(QStringLiteral("\\b([0-9]+(?:\\.[0-9]+)?)\\s*MHz\\b"));
        QRegularExpressionMatch widthMatch = widthRe.match(rxDetails);
        if (!widthMatch.hasMatch())
            widthMatch = widthRe.match(txDetails);
        if (widthMatch.hasMatch())
            m_wifiChannelWidth = widthMatch.captured(1) + QStringLiteral(" MHz");
    }

    // Never infer NSS from link speed. Show only EHT-NSS / HE-NSS / VHT-NSS
    // reported explicitly by the driver; RX and TX may legitimately differ.
    QRegularExpression nssRe(QStringLiteral("\\b(?:EHT|HE|VHT)-NSS\\s+([0-9]+)\\b"));
    const QRegularExpressionMatch rxNss = nssRe.match(rxDetails);
    const QRegularExpressionMatch txNss = nssRe.match(txDetails);
    if (rxNss.hasMatch() && txNss.hasMatch()) {
        m_wifiNss = QStringLiteral("RX %1 / TX %2")
                .arg(rxNss.captured(1), txNss.captured(1));
    } else if (rxNss.hasMatch()) {
        m_wifiNss = QStringLiteral("RX %1").arg(rxNss.captured(1));
    } else if (txNss.hasMatch()) {
        m_wifiNss = QStringLiteral("TX %1").arg(txNss.captured(1));
    }
}

void NetworkInfo::parseWifiWpaStatus(const QString &output)
{
    const QRegularExpression re(QStringLiteral("(?:^|\\n)wifi_generation=([0-9]+)(?:\\r?$|\\n)"),
                                QRegularExpression::MultilineOption);
    const QRegularExpressionMatch match = re.match(output);
    if (!match.hasMatch())
        return;

    const int generation = match.captured(1).toInt();
    switch (generation) {
    case 7:
        m_wifiStandard = QStringLiteral("Wi-Fi 7 / 802.11be");
        break;
    case 6:
        m_wifiStandard = QStringLiteral("Wi-Fi 6 / 802.11ax");
        break;
    case 5:
        m_wifiStandard = QStringLiteral("Wi-Fi 5 / 802.11ac");
        break;
    case 4:
        m_wifiStandard = QStringLiteral("Wi-Fi 4 / 802.11n");
        break;
    default:
        break;
    }
}

void NetworkInfo::parseWifiScanDump(const QString &output)
{
    if (m_wifiChannelWidth != QStringLiteral("—"))
        return;

    // Only inspect the BSS which iw explicitly marks as associated. AP
    // capability blocks may advertise newer PHY generations than the active
    // connection, so this function extracts channel width only.
    const QStringList lines = output.split(QLatin1Char('\n'));
    QStringList associatedBlock;
    bool inAssociated = false;

    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QStringLiteral("BSS "))) {
            if (inAssociated)
                break;
            inAssociated = trimmed.contains(QStringLiteral("-- associated"));
            continue;
        }
        if (inAssociated)
            associatedBlock << trimmed;
    }

    if (associatedBlock.isEmpty())
        return;

    const QString block = associatedBlock.join(QStringLiteral("\n"));
    const QRegularExpression widthRe(
                QStringLiteral("\\bchannel width:\\s*[0-9]+\\s*\\(([0-9]+(?:\\.[0-9]+)?)\\s*MHz\\)"),
                QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch width = widthRe.match(block);
    if (width.hasMatch())
        m_wifiChannelWidth = width.captured(1) + QStringLiteral(" MHz");
}

void NetworkInfo::parseWifiAddress(const QString &output)
{
    QStringList ipv4;
    QStringList ipv6;

    const QRegularExpression re(
                QStringLiteral("^\\d+:\\s+[^\\s]+\\s+(inet6?)\\s+([^\\s]+)"));

    const QStringList lines = output.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QRegularExpressionMatch match = re.match(line.trimmed());
        if (!match.hasMatch())
            continue;

        if (match.captured(1) == QStringLiteral("inet6"))
            ipv6 << match.captured(2);
        else
            ipv4 << match.captured(2);
    }

    if (!ipv4.isEmpty())
        m_wifiIp = ipv4.join(QStringLiteral(", "));
    if (!ipv6.isEmpty())
        m_wifiIpv6 = ipv6.join(QStringLiteral(", "));
}

void NetworkInfo::parseWifiRoute(const QString &output)
{
    QRegularExpression re(QStringLiteral("\\bvia\\s+([^\\s]+)"));
    const QRegularExpressionMatch m = re.match(output);
    if (m.hasMatch()) m_wifiGateway = m.captured(1);
}

void NetworkInfo::parseWifiRoute6(const QString &output)
{
    QRegularExpression re(QStringLiteral("\\bvia\\s+([^\\s]+)"));
    const QRegularExpressionMatch m = re.match(output);
    if (m.hasMatch()) m_wifiGateway6 = m.captured(1);
}


void NetworkInfo::parseWifiDns(const QString &output)
{
    QStringList servers;

    if (output.contains(QStringLiteral("DNS Servers:"))) {
        bool collecting = false;
        const QStringList lines = output.split(QLatin1Char('\n'));
        for (const QString &line : lines) {
            const QString trimmed = line.trimmed();
            if (trimmed.startsWith(QStringLiteral("DNS Servers:"))) {
                collecting = true;
                const QString first = trimmed.mid(QStringLiteral("DNS Servers:").size()).trimmed();
                if (!first.isEmpty())
                    servers << first;
                continue;
            }
            if (collecting) {
                QHostAddress address;
                if (!address.setAddress(trimmed))
                    break;
                servers << trimmed;
            }
        }
    } else {
        // resolvectl dns <iface>: "Link N (iface): address address ..."
        const int colon = output.indexOf(QStringLiteral("):"));
        QString values;
        if (colon >= 0)
            values = output.mid(colon + 2).trimmed();
        else {
            const int simpleColon = output.indexOf(QLatin1Char(':'));
            if (simpleColon >= 0)
                values = output.mid(simpleColon + 1).trimmed();
        }
        if (!values.isEmpty())
            servers = values.split(QRegularExpression(QStringLiteral("\\s+")), QString::SkipEmptyParts);
    }

    servers = validDnsAddresses(servers);
    if (!servers.isEmpty())
        m_wifiDns = servers.join(QStringLiteral(", "));
}

QString NetworkInfo::lteBandFromEarfcn(int e)
{
    if (e >= 0 && e <= 599)       return QStringLiteral("B1");
    if (e >= 600 && e <= 1199)    return QStringLiteral("B2");
    if (e >= 1200 && e <= 1949)   return QStringLiteral("B3");
    if (e >= 1950 && e <= 2399)   return QStringLiteral("B4");
    if (e >= 2400 && e <= 2649)   return QStringLiteral("B5");
    if (e >= 2750 && e <= 3449)   return QStringLiteral("B7");
    if (e >= 3450 && e <= 3799)   return QStringLiteral("B8");
    if (e >= 6150 && e <= 6449)   return QStringLiteral("B20");
    if (e >= 9210 && e <= 9659)   return QStringLiteral("B28");
    return QStringLiteral("—");
}

int NetworkInfo::wifiChannelFromFrequency(int mhz)
{
    if (mhz == 2484) return 14;
    if (mhz >= 2412 && mhz <= 2472) return (mhz - 2407) / 5;
    if (mhz >= 5000 && mhz <= 5900) return (mhz - 5000) / 5;
    if (mhz >= 5955 && mhz <= 7115) return (mhz - 5950) / 5;
    return 0;
}
