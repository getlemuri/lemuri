// The desktop's notifications, against a made-up notification service on a bus of the test's own.
#include "window/main/Notifier.h"

#include <QProcess>
#include <QStandardPaths>
#include <QtTest>

class FakeDesktop : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Notifications")
public:
    struct Got {
        uint replaces;
        QString title, body;
        QStringList actions;
        QVariantMap hints;
    };
    QList<Got> got;

public slots:
    QStringList GetCapabilities() { return {"body", "body-markup", "actions"}; }
    uint Notify(const QString &, uint replaces, const QString &, const QString &title, const QString &body, const QStringList &actions,
                const QVariantMap &hints, int) {
        got << Got{replaces, title, body, actions, hints};
        return replaces ? replaces : ++last;
    }

signals:
    void ActionInvoked(uint id, const QString &action);
    void NotificationClosed(uint id, uint reason);

private:
    uint last = 0;
};

class NotifierTest : public QObject {
    Q_OBJECT
    QProcess daemon;
    QString address;

private slots:
    void initTestCase() {
        if (QStandardPaths::findExecutable("dbus-daemon").isEmpty()) QSKIP("no dbus-daemon here");
        daemon.start("dbus-daemon", {"--session", "--nofork", "--print-address"});
        QVERIFY(daemon.waitForReadyRead(10000));
        address = QString::fromUtf8(daemon.readLine()).trimmed();
    }

    void cleanupTestCase() {
        daemon.kill();
        daemon.waitForFinished();
    }

    void noServiceNoNotice() {
        Notifier n(QDBusConnection::connectToBus(address, "alone"));
        bool told = false;
        n.send({"t", "m", {}, {}, {}}, [&] { told = true; });
        QTRY_VERIFY(told);
        Notifier noBus(QDBusConnection("no such connection"));
        told = false;
        noBus.send({"t", "m", {}, {}, {}}, [&] { told = true; });
        QVERIFY(told);
    }

    void aNoticeIsTextAndTakesThePlaceOfTheOneBefore() {
        FakeDesktop desktop;
        QDBusConnection theirs = QDBusConnection::connectToBus(address, "desktop");
        QVERIFY(theirs.registerObject("/org/freedesktop/Notifications", &desktop, QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals));
        QVERIFY(theirs.registerService("org.freedesktop.Notifications"));
        Notifier n(QDBusConnection::connectToBus(address, "app"));
        QStringList clicked;
        connect(&n, &Notifier::clicked, this, [&](const Notice &x) { clicked << x.hostId; });
        n.send({"a & b", "<a href=\"x\">web</a>\nsecond", "h1", "updates", "Open"});
        QTRY_COMPARE(desktop.got.size(), 1);
        QCOMPARE(desktop.got[0].title, "a & b");
        QCOMPARE(desktop.got[0].body, "&lt;a href=&quot;x&quot;&gt;web&lt;/a&gt;\nsecond");
        QCOMPARE(desktop.got[0].actions, (QStringList{"default", "", "open", "Open"}));
        QCOMPARE(desktop.got[0].hints["desktop-entry"].toString(), "lemuri");
        QTest::qWait(100);
        // Another application's notification: not ours to answer.
        emit desktop.ActionInvoked(77, "default");
        emit desktop.ActionInvoked(1, "open");
        QTRY_COMPARE(clicked.size(), 1);
        QCOMPARE(clicked[0], "h1");
        n.send({"c", {}, {}, "updates", {}});
        n.send({"d", {}, {}, "disk", {}});
        QTRY_COMPARE(desktop.got.size(), 3);
        QCOMPARE(desktop.got[1].replaces, 1u);
        QCOMPARE(desktop.got[2].replaces, 0u);
        QTest::qWait(100);
        // Closed: the next one is new, and comes into view.
        emit desktop.NotificationClosed(1, 2);
        QTest::qWait(100);
        n.send({"e", {}, {}, "updates", {}});
        QTRY_COMPARE(desktop.got.size(), 4);
        QCOMPARE(desktop.got[3].replaces, 0u);
    }
};

QTEST_GUILESS_MAIN(NotifierTest)
#include "NotifierTest.moc"
