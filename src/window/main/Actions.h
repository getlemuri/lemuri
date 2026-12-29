#pragma once

#include <QList>
#include <QObject>
#include <QString>

class Model;
class QMenu;
class QWidget;
class Session;

/**
 * Operations on hosts, folders, sessions and the vault with their dialogs and confirmations. Used by the tree, the
 * lists, the buttons and the terminals.
 */
class Actions : public QObject {
    Q_OBJECT
public:
    Actions(Model *model, QWidget *window);

    // ── Hosts ──
    void newHost(const QString &folder);
    void editHost(const QString &id);
    void duplicateHost(const QString &id);
    void moveHost(const QString &id);
    /** Marks these servers as in production, or no longer. */
    void setProduction(const QStringList &ids, bool on);
    void removeHost(const QString &id);
    void sendHost(const QString &id);
    void sshImport(const QString &folder);
    /** Reads the disks of these hosts again, unlocking the vault first if some sign in with a password. */
    void checkDisks(const QStringList &ids);

    // ── Folders ──
    void newFolder(const QString &parent);
    void renameFolder(const QString &path);
    void moveFolder(const QString &path);
    void moveFolderTo(const QString &path, const QString &dest);
    void deleteFolder(const QString &path);

    // ── Vault ──
    /** Asks the master password (or creates the vault); `then` runs once it is open. */
    void unlockVault(std::function<void()> then = nullptr);
    void toggleVault();
    void changeVaultPassword();

    // ── Menus and buttons ──
    QMenu *hostMenu(const QString &id);
    QMenu *folderMenu(const QString &path);
    QMenu *datacenterMenu();
    /**
     * The servers last started (Ctrl+Shift+O), numbered: 1 to 5 on the keyboard opens one (or shows its terminal);
     * then the launch groups, each opening its servers split in a tab, and the commands to make, edit, delete them.
     */
    QMenu *recentMenu();
    /** Ctrl+Shift+O on `window`: recentMenu over it. A shortcut works only while its window is visible, so each window
     *  (the normal one and the ghost) has its own. Ctrl+Shift+K, the same way: the saved commands. */
    void recentShortcut(QWidget *window);
    /** A launch group made (index -1) or changed: its name and its servers, ticked and in order. */
    void editLaunch(int index);
    void deleteLaunch(int index);
    /** recentMenu beside a button of the left column (on its right, from its top). */
    void recentBeside(QWidget *button);
    /** Right click on a terminal: copy, paste, split, upload, close the pane. */
    QMenu *terminalMenu(Session *s);
    /** Typing in all the parts of a tab, on or off; with a server in production among them, asked first. */
    void toggleSync(Session *tab);
    /** The saved commands, to write one at the prompt of this terminal; then to make, edit and delete them. */
    QMenu *commandMenu(Session *s);
    /** The forwards of a terminal's host: each one started or stopped with a click, opened in the browser, managed. */
    QMenu *tunnelMenu(Session *s);
    /** The forwards of a host, added, changed and removed; saved with the host. */
    void tunnelsDialog(const QString &hostId);
    /** Disconnect, Edit, Move, Send, Remove: the head of the host page. */
    QList<QWidget *> hostButtons(const QString &id);
    /** The band over a terminal: the host's name (not on a local shell), then the commands for its right end. */
    QList<QWidget *> terminalButtons(Session *s);

    /** Uploads into the folder the shell of `s` is in; `files` empty: chosen from the computer. */
    void upload(Session *s, const QStringList &files);
    /** Downloads a name listed by `lsCommand` in the shell of `s`, into a folder chosen here. */
    void download(Session *s, const QString &name, const QString &lsCommand);
    /** Double click on a name listed by ls: a folder is entered and listed, a text file opened with nano. */
    void openName(Session *s, const QString &name, const QString &lsCommand, const QPoint &at);

private:
    QString folderNameError(const QString &parent, const QString &name, const QString &excluded) const;
    void hostDialog(const QString &existingId, QJsonObject host, bool duplicate);
    void sendUpload(Session *s, const QStringList &files, const QString &folder);

    Model *model;
    QWidget *window;
};
