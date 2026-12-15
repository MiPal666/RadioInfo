#include <QtTest/QtTest>
#include <QEventLoop>
#include <QTimer>
#include "../src/networkinfo.cpp"

class MaintenanceTest : public QObject
{
    Q_OBJECT
private slots:
    void interfaceNames()
    {
        QVERIFY(validInterface(QStringLiteral("wlan0")));
        QVERIFY(validInterface(QStringLiteral("wlp2s0.100")));
        QVERIFY(validInterface(QStringLiteral("a12345678901234")));
        QVERIFY(!validInterface(QStringLiteral("a123456789012345")));
        QVERIFY(!validInterface(QStringLiteral("-help")));
        QVERIFY(!validInterface(QStringLiteral("wlan0\n")));
        QVERIFY(!validInterface(QStringLiteral("wlan 0")));
        QVERIFY(!validInterface(QStringLiteral("")));
    }

    void externalText()
    {
        QCOMPARE(cleanExternalText(QStringLiteral("<b>SSID</b>")), QStringLiteral("<b>SSID</b>"));
        QCOMPARE(cleanExternalText(QStringLiteral("A\nB\tC")), QStringLiteral("A B C"));
        QCOMPARE(cleanExternalText(QString(300, QLatin1Char('x'))).size(), 256);
    }

    void connmanDns()
    {
        auto service = [](const QString &type, const QString &state,
                          const QString &iface, const QStringList &dns) {
            OfonoModem entry;
            entry.properties.insert(QStringLiteral("Type"), type);
            entry.properties.insert(QStringLiteral("State"), state);
            QVariantMap ethernet;
            ethernet.insert(QStringLiteral("Interface"), iface);
            entry.properties.insert(QStringLiteral("Ethernet"), ethernet);
            entry.properties.insert(QStringLiteral("Nameservers"), dns);
            return entry;
        };
        OfonoModemList services;
        services << service("cellular", "online", "ccmni0", {"192.0.2.3"})
                 << service("vpn", "online", "wlan0", {"192.0.2.4"})
                 << service("wifi", "idle", "wlan0", {"192.0.2.5"})
                 << service("wifi", "online", "wlan1", {"192.0.2.6"})
                 << service("wifi", "ready", "wlan0", {"192.0.2.1", "2001:db8::53", "bad", "192.0.2.1"});
        const QStringList expected = {"192.0.2.1", "2001:db8::53"};
        QCOMPARE(connmanWifiDns(services, "wlan0"), expected);
        QVERIFY(connmanWifiDns(services, "wlan2").isEmpty());
        services << service("wifi", "online", "wlan0", {"192.0.2.7"});
        QVERIFY(connmanWifiDns(services, "wlan0").isEmpty());
        services.removeLast();
        services.removeLast();
        QVERIFY(connmanWifiDns(services, "wlan0").isEmpty());
    }

    void commands_data()
    {
        QTest::addColumn<QString>("command");
        QTest::addColumn<bool>("expected");
        QTest::newRow("normal") << QStringLiteral("printf hello; printf warning >&2") << true;
        QTest::newRow("exit-error") << QStringLiteral("exit 7") << false;
        QTest::newRow("timeout") << QStringLiteral("exec sleep 30") << false;
        QTest::newRow("stdout-limit") << QStringLiteral("exec head -c 3145728 /dev/zero") << false;
        QTest::newRow("stderr-limit") << QStringLiteral("exec head -c 32768 /dev/zero >&2") << false;
    }

    void commands()
    {
        QFETCH(QString, command);
        QFETCH(bool, expected);
        DiagnosticProcess process(this);
        QEventLoop loop;
        bool finished = false;
        bool success = false;
        connect(&process, static_cast<void(QProcess::*)(int,QProcess::ExitStatus)>(&QProcess::finished),
                &loop, [&](int code, QProcess::ExitStatus status) {
            finished = true;
            success = process.succeeded(code, status);
            loop.quit();
        });
        QTimer::singleShot(8000, &loop, &QEventLoop::quit);
        process.start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), command});
        loop.exec();
        QVERIFY(finished);
        QCOMPARE(success, expected);
        if (expected) {
            QCOMPARE(process.readAllStandardOutput(), QByteArray("hello"));
            QCOMPARE(process.readAllStandardError(), QByteArray("warning"));
        }
        QVERIFY(process.readAllStandardOutput().size() <= 2 * 1024 * 1024);
        QVERIFY(process.readAllStandardError().size() <= 16 * 1024);
    }
};
QTEST_GUILESS_MAIN(MaintenanceTest)
#include "maintenance.moc"
