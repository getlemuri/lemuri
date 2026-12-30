#include "window/main/Notifier.h"

#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QVariantMap>

namespace {
const QString SERVICE = "org.freedesktop.Notifications", PATH = "/org/freedesktop/Notifications";

QDBusMessage call(const char *method) {
    return QDBusMessage::createMethodCall(SERVICE, PATH, SERVICE, method);
}
}  // namespace

Notifier::Notifier(const QDBusConnection &bus, QObject *parent) : QObject(parent), bus(bus) {
    if (!this->bus.isConnected()) return;
    this->bus.connect(SERVICE, PATH, SERVICE, "ActionInvoked", this, SLOT(onAction(uint, QString)));
    this->bus.connect(SERVICE, PATH, SERVICE, "NotificationClosed", this, SLOT(onClosed(uint, uint)));
    this->bus.connect(SERVICE, PATH, SERVICE, "ActivationToken", this, SLOT(onToken(uint, QString)));
    auto *w = new QDBusPendingCallWatcher(this->bus.asyncCall(call("GetCapabilities")), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this, w] {
        w->deleteLater();
        if (QDBusPendingReply<QStringList> r = *w; !r.isError()) markup = r.value().contains("body-markup");
    });
}

void Notifier::send(const Notice &n, std::function<void()> otherwise) {
    if (!bus.isConnected()) {
        if (otherwise) otherwise();
        return;
    }
    uint before = 0;
    if (!n.key.isEmpty())
        for (auto it = shown.constBegin(); it != shown.constEnd(); ++it)
            if (it->key == n.key) before = it.key();
    QStringList actions{"default", QString()};
    if (!n.button.isEmpty()) actions << "open" << n.button;
    // The name of the .desktop file: where the desktop takes the name and the icon from.
    const QVariantMap hints{{"desktop-entry", "lemuri"}};
    QDBusMessage m = call("Notify");
    m << "Lemuri" << before << "lemuri" << n.title << (markup ? n.message.toHtmlEscaped() : n.message) << actions << hints << -1;
    auto *w = new QDBusPendingCallWatcher(bus.asyncCall(m), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this, w, n, otherwise] {
        w->deleteLater();
        QDBusPendingReply<uint> r = *w;
        if (!r.isError()) shown.insert(r.value(), n);
        else if (otherwise) otherwise();
    });
}

void Notifier::onAction(uint id, const QString &) {
    // Every application hears the clicks on everyone's notifications.
    auto it = shown.constFind(id);
    if (it != shown.constEnd()) emit clicked(Notice(*it));
}

void Notifier::onClosed(uint id, uint) {
    shown.remove(id);
}

void Notifier::onToken(uint id, const QString &token) {
    // Comes just before the click: on Wayland a window may come forward only with it (Qt reads it from here).
    if (shown.contains(id)) qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8());
}
