// The monitoring of the backend: what the servers answer, read; the security checks; the probe's greeting.
// The same cases as the first Lemuri's: both apps must read a server the same way.
#include "base/core/Error.h"
#include "base/system/Net.h"
#include "monitoring/live/Alerts.h"
#include "monitoring/live/Metrics.h"
#include "monitoring/live/Probe.h"
#include "monitoring/live/UpdateAlerts.h"
#include "monitoring/audit/SecurityAudit.h"

#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <unistd.h>

using namespace SecurityAudit;

namespace {
Level level(const Report &r, const QString &id) {
    const Check *c = r.find(id);
    if (!c) qFatal("no check %s", qPrintable(id));
    return c->level;
}

QString shell(const QString &command, int seconds) {
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start("sh", {"-c", command});
    if (!p.waitForFinished(seconds * 1000)) return "did not finish";
    return QString::fromUtf8(p.readAll());
}

const Connection MODERN{"SSH-2.0-OpenSSH_9.6p1 Ubuntu-3ubuntu13.5", "mlkem768x25519-sha256", "chacha20-poly1305@openssh.com",
                        "hmac-sha2-256-etm@openssh.com", true, "ssh-ed25519", 0};

QByteArray sshString(const QByteArray &b) {
    QByteArray out(4, 0);
    qToBigEndian(quint32(b.size()), out.data());
    return out + b;
}
}  // namespace

class MonitoringTest : public QObject {
    Q_OBJECT
private slots:
    void metrics() {
        QJsonObject r = Metrics::parse(QStringList{"N 4", "C cpu  100 0 100 800 0 0 0 0 0 0", "C cpu  150 0 150 900 0 0 0 0 0 0",
                                                   "M MemTotal: 4000000", "M MemAvailable: 1000000", "U 3600.5", "D 1000 400 500 /",
                                                   "D 2000 100 1800 /data"}.join('\n'));
        QCOMPARE(r["cpu"].toInt(), 4);
        QCOMPARE(r["cpuUsage"].toDouble(), 0.5);
        QCOMPARE(r["memTotalKb"].toInteger(), 4000000);
        QCOMPARE(r["onForS"].toInteger(), 3600);
        QCOMPARE(r["disks"].toArray().size(), 2);
        QCOMPARE(r["disks"][0]["dot"].toString(), "/");
    }

    /** Alerts of a round where each host answers (+) or not (-), as "kind:hosts". */
    static QStringList round(Alerts &a, const QStringList &hosts) {
        QList<Alerts::Outcome> l;
        for (const QString &h : hosts) l << Alerts::Outcome{h.mid(1), h.mid(1) + ":22", h[0] == '+'};
        QStringList out;
        for (const Alerts::Alert &x : a.probed(l)) {
            QStringList ids;
            for (const QJsonValue &v : x.json()["hosts"].toArray()) ids << v.toString();
            out << x.json()["kind"].toString() + ":" + ids.join(",");
        }
        return out;
    }

    void aServerIsDownAfterTwoMissedAnswersAndToldOnce() {
        Alerts a;
        // Never seen answering: not news, however often it is silent.
        for (int i = 0; i < 3; i++) QCOMPARE(round(a, {"+a", "+b", "-off"}), QStringList());
        QCOMPARE(round(a, {"-a", "+b"}), QStringList());
        QVERIFY(a.inDoubt());
        QCOMPARE(round(a, {"+a", "+b"}), QStringList());  // a restart
        QVERIFY(!a.inDoubt());
        QCOMPARE(round(a, {"-a", "+b"}), QStringList());
        QCOMPARE(round(a, {"-a", "+b"}), QStringList{"down:a"});
        QCOMPARE(round(a, {"-a", "+b"}), QStringList());
        QCOMPARE(round(a, {"+a", "+b"}), QStringList{"up:a"});
        // Its address changed: it starts afresh.
        QCOMPARE(round(a, {"-a", "+b"}), QStringList());
        QCOMPARE(a.probed({{"a", "elsewhere:22", false}}).size(), 0);
        QCOMPARE(a.probed({{"a", "elsewhere:22", false}}).size(), 0);
    }

    void allTheServersTogetherAreTheNetwork() {
        Alerts a;
        round(a, {"+a", "+b", "+c"});
        QCOMPARE(round(a, {"-a", "-b", "-c"}), QStringList());
        QCOMPARE(round(a, {"-a", "-b", "-c"}), QStringList{"network:a,b,c"});
        QVERIFY(!a.inDoubt());
        QCOMPARE(round(a, {"-a", "-b", "-c"}), QStringList());
        // Back, but not all: the one still silent is told if it stays so.
        QCOMPARE(round(a, {"+a", "+b", "-c"}), QStringList{"networkBack:"});
        QVERIFY(a.inDoubt());
        QCOMPARE(round(a, {"+a", "+b", "-c"}), QStringList{"down:c"});
        // Two behind the same jump host are knocked on in one place: that is a server down.
        Alerts j;
        j.probed({{"x", "jump:22", true}, {"y", "jump:22", true}});
        j.probed({{"x", "jump:22", false}, {"y", "jump:22", false}});
        auto l = j.probed({{"x", "jump:22", false}, {"y", "jump:22", false}});
        QCOMPARE(l.size(), 1);
        QVERIFY(l[0].kind == Alerts::Kind::Down);
    }

    void aFullDiskIsToldOnceUntilItHasRoom() {
        auto disk = [](const QString &mount, int used) { return QJsonObject{{"dot", mount}, {"usedKb", used}, {"freeKb", 100 - used}}; };
        auto disks = [&](int root, int data) { return QJsonObject{{"disks", QJsonArray{disk("/", root), disk("/data", data)}}}; };
        Alerts a;
        QVERIFY(!a.disks("h", disks(89, 10)));
        auto first = a.disks("h", disks(91, 95));
        QVERIFY(first);
        QCOMPARE(first->mount, "/data");
        QVERIFY(!a.disks("h", disks(91, 95)));
        QVERIFY(!a.disks("h", disks(88, 95)));  // still over the lower limit
        QVERIFY(!a.disks("h", disks(90, 95)));
        // Another start of the app: not told again.
        Alerts later;
        later.setTold(a.told());
        QVERIFY(!later.disks("h", disks(91, 95)));
        QVERIFY(!later.disks("h", disks(50, 95)));
        QVERIFY(later.disks("h", disks(90, 95)));
        later.forget("h");
        QVERIFY(later.told().isEmpty());
    }

    static QJsonObject pending(int security, bool reboot = false, bool automatic = false) {
        return {{"security", security}, {"reboot", reboot}, {"automatic", automatic}, {"error", QJsonValue()}};
    }

    void updatesAreToldOnceADayAndTogether() {
        constexpr qint64 H = UpdateAlerts::HOUR_MS, T0 = 1'000'000 * H;
        UpdateAlerts a;
        a.read("a", pending(3), T0);
        a.read("b", pending(0, true), T0);
        a.read("c", pending(0), T0);
        QVERIFY(a.due(T0));
        auto first = a.take(T0);
        QVERIFY(first);
        QCOMPARE(first->security, (QMap<QString, int>{{"a", 3}}));
        QCOMPARE(first->reboot, QStringList{"b"});
        QCOMPARE(first->json()["hosts"].toArray(), (QJsonArray{"a", "b"}));
        // News within the day waits, also over another start of the app; what was told is not told again.
        UpdateAlerts later;
        later.restore(a.saved());
        for (int h = 6; h < 24; h += 6) {
            later.read("a", pending(3), T0 + h * H);
            later.read("b", pending(0, true), T0 + h * H);
            later.read("c", pending(2), T0 + h * H);
            QVERIFY(!later.take(T0 + h * H));
        }
        auto second = later.take(T0 + 24 * H);
        QVERIFY(second);
        QCOMPARE(second->security, (QMap<QString, int>{{"c", 2}}));
        QVERIFY(second->reboot.isEmpty());
        // Unchanged for days: silence.
        for (int h = 30; h < 24 * 10; h += 6) {
            for (const char *id : {"a", "c"}) later.read(id, pending(id[0] == 'a' ? 3 : 2), T0 + h * H);
            later.read("b", pending(0, true), T0 + h * H);
            QVERIFY(!later.take(T0 + h * H));
        }
    }

    void updatesInstalledMakeTheNextOnesNews() {
        constexpr qint64 H = UpdateAlerts::HOUR_MS, T0 = 1'000'000 * H;
        UpdateAlerts a;
        a.read("a", pending(5, true), T0);
        QVERIFY(a.take(T0));
        a.read("a", pending(1, false), T0 + 30 * H);
        QVERIFY(!a.take(T0 + 30 * H));
        a.read("a", pending(2, true), T0 + 36 * H);
        auto next = a.take(T0 + 36 * H);
        QVERIFY(next);
        QCOMPARE(next->security.value("a"), 2);
        QCOMPARE(next->reboot, QStringList{"a"});
        // An old reading, a failed one, a system that cannot tell: nothing to say.
        a.read("a", pending(9), T0 + 100 * H);
        QVERIFY(!a.due(T0 + 113 * H));
        UpdateAlerts b;
        b.read("x", {{"security", QJsonValue()}, {"reboot", QJsonValue()}, {"error", QJsonValue()}}, T0);
        b.read("y", {{"security", 4}, {"error", "no"}}, T0);
        QVERIFY(!b.due(T0));
        // A clock once in the future does not silence it.
        b.restore({{"last", T0 + 5000 * H}});
        b.read("x", pending(1), T0);
        QVERIFY(b.take(T0));
        b.forget("x");
        QVERIFY(b.saved()["hosts"].toObject().isEmpty());
    }

    void automaticUpdatesAreToldOnlyWhenTheyDoNotWork() {
        constexpr qint64 H = UpdateAlerts::HOUR_MS, T0 = 1'000'000 * H;
        UpdateAlerts a;
        // Installed every day: never told.
        for (int h = 0; h < 24 * 7; h += 6) {
            a.read("a", pending(h % 24 == 0 ? 0 : 4, false, true), T0 + h * H);
            QVERIFY(!a.due(T0 + h * H));
        }
        // Lemuri closed for a week: those of now may be others.
        const qint64 T1 = T0 + 14 * 24 * H;
        a.read("a", pending(4, false, true), T1);
        QVERIFY(!a.due(T1));
        for (int h = 6; h < 48; h += 6) {
            a.read("a", pending(4, false, true), T1 + h * H);
            QVERIFY(!a.due(T1 + h * H));
        }
        a.read("a", pending(4, false, true), T1 + 48 * H);
        QVERIFY(a.take(T1 + 48 * H));
        QVERIFY(Metrics::parseUpdates("A 1;1\nR no\nS yes\n", 0)["automatic"].toBool());
        QVERIFY(!Metrics::parseUpdates("A 1;1\nR no\n", 0)["automatic"].toBool());
    }

    void metricsFromANonLinuxReply() {
        bool failed = false;
        try {
            Metrics::parse("Welcome!\nnothing here");
        } catch (const Fail &) {
            failed = true;
        }
        QVERIFY(failed);
    }

    /** The commands, really run by a Linux shell as the server would. */
    void commandRunsAndGivesValidResources() {
        QString output = shell(Metrics::COMMAND, 20);
        QJsonObject r = Metrics::parse(output);
        QVERIFY2(r["cpu"].toInt() > 0, qPrintable(output));
        QVERIFY2(r["memTotalKb"].toDouble() > 0, qPrintable(output));
        QVERIFY2(!r["disks"].toArray().isEmpty(), qPrintable(output));
        QVERIFY(r["cpuUsage"].isDouble());
    }

    void updatesCommandRuns() {
        QString output = shell(Metrics::UPDATES, 60);
        QVERIFY2(output != "did not finish", "the command must finish");
        QVERIFY(Metrics::parseUpdates(output, 0)["error"].isNull());
    }

    void securityCommandRuns() {
        QString output = shell(SecurityAudit::COMMAND, 30);
        QVERIFY2(SecurityAudit::parse(output).uid.has_value(), qPrintable(output));
    }

    /** The reason for a reboot is written by the server and shown in a label. */
    void theReasonForARebootIsCleanedAndCut() {
        QString evil = QString("R yes linux") + QChar(0x202E) + "evil" + QChar(0x200B) + QChar(7) + " base " + QString(4'000'000, 'x') + "\n";
        QString because = Metrics::parseUpdates(evil, 0)["rebootBecause"].toString();
        QVERIFY2(because.startsWith("linuxevil base x"), qPrintable(because.left(20)));
        QVERIFY(because.size() <= Metrics::MAX_BECAUSE + 1);
        QVERIFY(because.endsWith(QString::fromUtf8("…")));
    }

    void updatesAreRead() {
        QJsonObject apt = Metrics::parseUpdates("A 12;3\nR yes linux-image-6.8.0-50 linux-base \n", 0);
        QCOMPARE(apt["packages"].toInt(), 12);
        QCOMPARE(apt["security"].toInt(), 3);
        QCOMPARE(apt["reboot"].toBool(), true);
        QCOMPARE(apt["rebootBecause"].toString(), "linux-image-6.8.0-50 linux-base");
        QJsonObject dnf = Metrics::parseUpdates("A 4;\nR no\n", 0);
        QCOMPARE(dnf["packages"].toInt(), 4);
        QVERIFY(dnf["security"].isNull());
        QCOMPARE(dnf["reboot"], QJsonValue(false));
        QJsonObject nothing = Metrics::parseUpdates("welcome\n", 0);
        QVERIFY(nothing["packages"].isNull());
        QVERIFY(nothing["reboot"].isNull());
    }

    void aModernHardenedServerIsAllGreen() {
        SecurityAudit::Server srv = parse(QStringList{"I 1000", "F /etc/ssh/sshd_config", "L Include /etc/ssh/sshd_config.d/*.conf", "L Port 2222",
                                       "L PasswordAuthentication no", "L KbdInteractiveAuthentication no", "L PermitRootLogin no",
                                       "L UsePAM yes", "G fail2ban", ""}.join('\n'));
        Report s = audit(Host::Auth::Key, ClientKey{"ED25519", 256, true}, MODERN, srv, {}, 0);
        for (const Check &c : s.checks) QVERIFY2(c.level == Level::Ok, qPrintable(c.id));
        QCOMPARE(*s.score(), 1.0);
    }

    void anOpenServerIsRed() {
        Connection old{"SSH-2.0-OpenSSH_7.2p2 Ubuntu-4ubuntu2.10", "diffie-hellman-group14-sha1", "aes128-cbc", "hmac-sha1-etm@openssh.com",
                       false, "ssh-rsa", 1024};
        // Nothing written: the defaults of OpenSSH, passwords on.
        SecurityAudit::Server srv = parse("I 0\nF /etc/ssh/sshd_config\nL PermitRootLogin yes\n");
        Report s = audit(Host::Auth::Password, std::nullopt, old, srv, {}, 0);
        for (const char *id : {"conn.version", "conn.kex", "conn.cipher", "conn.terrapin", "conn.hostkey", "client.auth", "server.password",
                               "server.root", "server.bruteforce"})
            QVERIFY2(level(s, id) == Level::Bad, id);
        QCOMPARE(level(s, "conn.mac"), Level::Warn);
        QCOMPARE(level(s, "server.port"), Level::Warn);
        QCOMPARE(level(s, "server.user"), Level::Warn);
        QVERIFY2(!s.find("client.key"), "no key file with a password");
        QVERIFY(*s.score() < 0.2);
    }

    void theFirstValueWinsAndIncludesComeInTheirPlace() {
        // As on Ubuntu cloud images: the include on top, and cloud-init turning passwords on before the main file.
        Files files{{"/etc/ssh/sshd_config",
                     {"Include /etc/ssh/sshd_config.d/*.conf", "PasswordAuthentication no", "Match User backup", "  PasswordAuthentication yes",
                      "  PermitRootLogin yes"}},
                    {"/etc/ssh/sshd_config.d/60-later.conf", {"PermitRootLogin no"}},
                    {"/etc/ssh/sshd_config.d/50-cloud-init.conf", {"# comment", "PasswordAuthentication=yes"}}};
        QHash<QString, QString> d = sshdConfig(files);
        QCOMPARE(d.value("passwordauthentication"), "yes");
        QCOMPARE(d.value("permitrootlogin"), "no");
    }

    void sshdDashTWinsOverTheFiles() {
        SecurityAudit::Server srv = parse("I 0\nS port 22\nS port 2222\nS passwordauthentication no\nF /etc/ssh/sshd_config\nL PasswordAuthentication yes\n");
        QCOMPARE(srv.sshd->value("passwordauthentication"), "no");
        QCOMPARE(srv.sshd->value("port"), "22");
    }

    void unreadableSettingsLeaveOnlyWhatIsKnown() {
        SecurityAudit::Server srv = parse("Welcome!\nI 1000\n");
        QVERIFY(!srv.sshd);
        Report s = audit(Host::Auth::Agent, std::nullopt, MODERN, srv, {}, 0);
        QVERIFY(!s.find("server.password"));
        QCOMPARE(level(s, "server.bruteforce"), Level::Warn);
        QCOMPARE(level(s, "server.user"), Level::Ok);
    }

    void passwordsThroughPamAreAWarning() {
        SecurityAudit::Server srv = parse("I 1000\nF /etc/ssh/sshd_config\nL PasswordAuthentication no\nL UsePAM yes\n");
        Report s = audit(Host::Auth::Key, std::nullopt, MODERN, srv, {}, 0);
        QCOMPARE(level(s, "server.password"), Level::Warn);
        QCOMPARE(s.find("server.password")->fix, "KbdInteractiveAuthentication no");
    }

    void terrapinOnlyWhereItApplies() {
        Connection gcm{"SSH-2.0-OpenSSH_8.9p1", "curve25519-sha256", "aes256-gcm@openssh.com", "hmac-sha2-256", false, "rsa-sha2-512", 3072};
        Report s = audit(Host::Auth::Key, std::nullopt, gcm, std::nullopt, {}, 0);
        QCOMPARE(level(s, "conn.terrapin"), Level::Ok);
        QCOMPARE(level(s, "conn.hostkey"), Level::Ok);
        Connection chacha{"SSH-2.0-OpenSSH_8.9p1", "curve25519-sha256", "chacha20-poly1305@openssh.com", "hmac-sha2-256", false, "ssh-ed25519", 0};
        QCOMPARE(level(audit(Host::Auth::Key, std::nullopt, chacha, std::nullopt, {}, 0), "conn.terrapin"), Level::Bad);
    }

    void clientKeys() {
        Report rsa = audit(Host::Auth::Key, ClientKey{"RSA", 2048, false}, MODERN, std::nullopt, {}, 0);
        QCOMPARE(level(rsa, "client.key"), Level::Warn);
        QCOMPARE(level(rsa, "client.passphrase"), Level::Warn);
        Report dsa = audit(Host::Auth::Key, ClientKey{"DSA", 1024, true}, MODERN, std::nullopt, {}, 0);
        QCOMPARE(level(dsa, "client.key"), Level::Bad);
    }

    void theReportAsTheFrontendReadsIt() {
        QJsonObject j = audit(Host::Auth::Password, std::nullopt, std::nullopt, std::nullopt, "unreachable", 7).json();
        QCOMPARE(j["error"].toString(), "unreachable");
        QCOMPARE(j["when"].toInt(), 7);
        QJsonObject c = j["checks"][0].toObject();
        QCOMPARE(c["id"].toString(), "client.auth");
        QCOMPARE(c["level"].toString(), "BAD");
        QCOMPARE(c["fix"].toString(), "ssh-copy-id");
        QCOMPARE(c["weight"].toInt(), 3);
        QCOMPARE(j["score"].toDouble(), 0.0);
        QVERIFY((Report{{}, {}, 0}.json()["score"].isNull()));
    }

    void rsaBitsFromTheKeyBlob() {
        QByteArray n(385, 0);
        n[1] = char(0x80);  // a leading zero, then the top bit of 3072
        n[384] = 1;
        QCOMPARE(rsaBits(sshString("ssh-rsa") + sshString(QByteArray("\x01\x00\x01", 3)) + sshString(n)), 3072);
        QCOMPARE(rsaBits(QByteArray("\0\0\0\x63", 4)), 0);
    }

    /** The probe greets sshd before closing: a silent connection is what fail2ban counts as an attempt. */
    void theProbeAnswersTheServerVersionLine() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int fd = Net::connect("127.0.0.1", server.serverPort(), 3000);
        QVERIFY(fd >= 0);
        QVERIFY(server.waitForNewConnection(3000));
        QTcpSocket *c = server.nextPendingConnection();
        c->write("SSH-2.0-OpenSSH_9.6\r\n");
        c->flush();
        Probe::greetAndClose(fd);
        ::close(fd);
        for (int i = 0; i < 50 && !c->canReadLine(); i++) c->waitForReadyRead(100);
        QCOMPARE(c->readLine().trimmed(), QByteArray("SSH-2.0-Lemuri_probe"));
    }

    void anUnreachablePortIsOffline() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        quint16 port = server.serverPort();
        server.close();
        QVERIFY(!Probe::reachable("127.0.0.1", port));
        QVERIFY(!Probe::reachable("", 22));
    }

    /** Many hosts in one round, a few workers; a host with a connection open is not knocked on. */
    void aRoundOfManyHostsAndTheConnectedOnes() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        quint16 closed = server.serverPort();
        server.close();
        QList<Probe::Target> targets;
        for (int i = 0; i < 3 * Probe::POOL; i++) targets.append({QString("h%1").arg(i), "127.0.0.1", closed});
        std::mutex m;
        std::condition_variable done;
        QHash<QString, Host::Reach> states;
        std::atomic<int> asked{0};
        Probe probe;
        probe.launch(
            [&](const QHash<QString, Host::Reach> &s) {
                std::lock_guard<std::mutex> l(m);
                states = s;
                done.notify_all();
            },
            [&](const QString &id) {
                asked++;
                return id.endsWith('0');
            });
        probe.list(targets);
        std::unique_lock<std::mutex> l(m);
        QVERIFY(done.wait_for(l, std::chrono::seconds(10), [&] { return !states.isEmpty(); }));
        QCOMPARE(states.size(), targets.size());
        QCOMPARE(asked.load(), int(targets.size()));
        for (const Probe::Target &t : targets)
            QCOMPARE(states.value(t.id), t.id.endsWith('0') ? Host::Reach::Online : Host::Reach::Offline);
    }
};

QTEST_GUILESS_MAIN(MonitoringTest)
#include "MonitoringTest.moc"
