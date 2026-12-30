#pragma once

#include <QDBusConnection>
#include <QHash>
#include <QObject>
#include <QString>
#include <functional>

/** A notification of the desktop, as text: names and messages may come from a server or a contact. */
struct Notice {
    QString title;
    /** Short: GNOME shows one line of it, and joins more. */
    QString message;
    /** The server a click opens; empty when it is about many, or none. */
    QString hostId;
    /** A later notice with the same key takes the place of this one, instead of piling up. Empty: on its own. */
    QString key;
    /** The text of its button, which does what a click does; empty for none. */
    QString button;
};

/**
 * Notifications sent straight to the desktop (org.freedesktop.Notifications): with Lemuri's name and icon, a button,
 * and the newest of a kind in place of the one before. The tray's own message can do none of it, and hands the text
 * over as it is, to desktops that read it as markup.
 */
class Notifier : public QObject {
    Q_OBJECT
public:
    explicit Notifier(const QDBusConnection &bus = QDBusConnection::sessionBus(), QObject *parent = nullptr);
    /** `otherwise` is called if the desktop does not take it (no such service). */
    void send(const Notice &n, std::function<void()> otherwise = nullptr);

signals:
    void clicked(const Notice &n);

private slots:
    void onAction(uint id, const QString &action);
    void onClosed(uint id, uint reason);
    void onToken(uint id, const QString &token);

private:
    QDBusConnection bus;
    /** The desktop reads the text as markup, until it says otherwise: then what looks like it is escaped. */
    bool markup = true;
    /** Those on the screen or in the desktop's list. */
    QHash<uint, Notice> shown;
};
