#include "dialogs/Settings.h"

#include "app/core/Backend.h"
#include "app/launch/Dock.h"
#include "app/core/Model.h"
#include "app/tools/Texts.h"
#include "terminal/TerminalView.h"
#include "widgets/look/Icons.h"
#include "widgets/look/Theme.h"
#include "widgets/parts/Ui.h"
#include "window/main/Actions.h"
#include "window/main/Splash.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDate>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <memory>

namespace {
QLabel *note(const QString &text) {
    QLabel *l = Ui::faint(text);
    l->setWordWrap(true);
    return l;
}

/**
 * A step of an update: its mark (to do, in progress, done, failed), its label and a detail below, both wrapped.
 * The mark of the step in progress turns.
 */
class UpdateStep : public QWidget {
public:
    enum State { Todo, Now, Done, Failed };

    explicit UpdateStep(const QString &label) {
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(10);
        mark = new QLabel;
        mark->setFixedSize(18, 18);
        row->addWidget(mark, 0, Qt::AlignTop);
        auto *texts = new QVBoxLayout;
        texts->setSpacing(2);
        title = new QLabel(label);
        title->setWordWrap(true);
        detail = Ui::faint("");
        detail->setWordWrap(true);
        detail->hide();
        texts->addWidget(title);
        texts->addWidget(detail);
        row->addLayout(texts, 1);
        spin = new QTimer(this);
        spin->setInterval(60);
        connect(spin, &QTimer::timeout, this, [this] {
            angle = (angle + 30) % 360;
            draw();
        });
        set(Todo, {}, {});
    }

    /** A new state; a label or a detail that is null stays as it is (an empty detail hides it). */
    void set(State s, const QString &label, const QString &text) {
        state = s;
        if (!label.isNull()) title->setText(label);
        if (!text.isNull()) {
            detail->setText(text);
            detail->setVisible(!text.isEmpty());
        }
        Theme::style(title, s == Todo ? "color: @faint;" : "color: @text;");
        Theme::style(detail, s == Failed ? "color: @errorText;" : "color: @faint;");
        if (s == Now) spin->start();
        else spin->stop();
        draw();
    }

private:
    void draw() {
        qreal ratio = devicePixelRatioF();
        QPixmap px(QSize(18, 18) * ratio);
        px.setDevicePixelRatio(ratio);
        px.fill(Qt::transparent);
        QPainter p(&px);
        p.setRenderHint(QPainter::Antialiasing);
        QRectF box(0, 0, 18, 18);
        auto pen = [](const QColor &c, double width) {
            QPen q(c, width);
            q.setCapStyle(Qt::RoundCap);
            q.setJoinStyle(Qt::RoundJoin);
            return q;
        };
        if (state == Done || state == Failed) {
            p.setPen(Qt::NoPen);
            p.setBrush(state == Done ? Theme::ok : Theme::critical);
            p.drawEllipse(box);
            p.setBrush(Qt::NoBrush);
            if (state == Done) {
                p.setPen(pen(Theme::okBack, 2));
                p.drawPolyline(QPolygonF({QPointF(5, 9.2), QPointF(7.6, 11.8), QPointF(13, 6.4)}));
            } else {
                p.setPen(pen(Qt::white, 2));
                p.drawLine(QPointF(6, 6), QPointF(12, 12));
                p.drawLine(QPointF(12, 6), QPointF(6, 12));
            }
        } else if (state == Now) {
            QRectF ring = box.adjusted(1.5, 1.5, -1.5, -1.5);
            p.setPen(pen(Theme::accentOff, 2.5));
            p.drawEllipse(ring);
            p.setPen(pen(Theme::accent, 2.5));
            p.drawArc(ring, (90 - angle) * 16, -90 * 16);
        } else {
            p.setPen(pen(Theme::disabled, 1.5));
            p.drawEllipse(box.adjusted(1.5, 1.5, -1.5, -1.5));
        }
        p.end();
        mark->setPixmap(px);
    }

    QLabel *mark, *title, *detail;
    QTimer *spin;
    State state = Todo;
    int angle = 0;
};

QLabel *warnLabel() {
    auto *l = new QLabel;
    Theme::style(l, "color: @warn;");
    l->setWordWrap(true);
    return l;
}

/** The files of ~/.ssh as a table: a check box, the name in monospace, the kind and a detail. */
QTableWidget *sshTable(const QJsonArray &rows, const QString &detailTitle, QList<QCheckBox *> &boxes) {
    auto *t = new QTableWidget(int(rows.size()), 4);
    t->setHorizontalHeaderLabels({"", T("backup.col.file"), T("backup.col.kind"), detailTitle});
    t->verticalHeader()->hide();
    t->verticalHeader()->setDefaultSectionSize(28);
    t->setSelectionMode(QAbstractItemView::NoSelection);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setFocusPolicy(Qt::NoFocus);
    t->setShowGrid(false);
    t->horizontalHeader()->setStretchLastSection(true);
    t->setColumnWidth(0, 36);
    t->setColumnWidth(1, 160);
    t->setColumnWidth(2, 160);
    for (int i = 0; i < rows.size(); i++) {
        QJsonObject r = rows[i].toObject();
        auto *c = new QCheckBox;
        c->setChecked(r["chosen"].toBool());
        boxes << c;
        auto *cell = new QWidget;
        auto *l = new QHBoxLayout(cell);
        l->setContentsMargins(0, 0, 0, 0);
        l->setAlignment(Qt::AlignCenter);
        l->addWidget(c);
        t->setCellWidget(i, 0, cell);
        auto *name = new QTableWidgetItem(r["name"].toString());
        name->setFont(QFont("DejaVu Sans Mono", 9));
        name->setTextAlignment(Qt::AlignCenter);
        t->setItem(i, 1, name);
        auto *kind = new QTableWidgetItem(r["kind"].toString());
        kind->setTextAlignment(Qt::AlignCenter);
        t->setItem(i, 2, kind);
        QString d = r["detail"].toString();
        auto *detail = new QTableWidgetItem(d.isEmpty() ? "-" : d);
        detail->setTextAlignment(Qt::AlignCenter);
        detail->setToolTip(r["tip"].toString(d));
        if (d.isEmpty()) detail->setForeground(Theme::faint);
        t->setItem(i, 3, detail);
    }
    int shown = std::max(1, std::min(6, int(rows.size())));
    t->setFixedHeight(t->horizontalHeader()->sizeHint().height() + shown * 28 + 4);
    return t;
}

QString readable(QString markdown) {
    if (markdown.trimmed().isEmpty()) return T("update.noNotes");
    QString b;
    for (QString l : markdown.remove('\r').split('\n')) {
        while (l.endsWith(' ')) l.chop(1);
        if (l.startsWith('#')) {
            if (!b.isEmpty() && !b.endsWith("\n\n")) b += '\n';
            b += l.remove(QRegularExpression("^#+\\s*")).toUpper() + '\n';
        } else if (QRegularExpression("^\\s*[-*] ").match(l).hasMatch()) {
            b += l.replace(QRegularExpression("[-*] "), "• ") + '\n';
        } else {
            b += l + '\n';
        }
    }
    return b.remove("**").remove('`').trimmed();
}
}  // namespace

// ── Backup ──

void BackupDialogs::exportAll(Model *model, Actions *actions, QWidget *parent) {
    // The passwords are part of it: the vault must be open.
    actions->unlockVault([=] {
        model->request("backup.sshFiles", {}, [=](const QJsonValue &v) {
            QJsonObject r = v.toObject();
            QJsonArray files = r["files"].toArray();
            int min = r["minPassphrase"].toInt(10);
            FramedDialog d(parent, T("backup.export.title"));
            auto *what = new QLabel(T("backup.export.what", r["hosts"].toInt(), r["folders"].toInt(), r["secrets"].toInt()));
            what->setWordWrap(true);
            d.body()->addWidget(what);
            d.body()->addWidget(new QLabel(T("backup.sshKeys")));
            QList<QCheckBox *> boxes;
            if (files.isEmpty()) d.body()->addWidget(Ui::faint(T("backup.noKeys", r["dir"].toString())));
            else d.body()->addWidget(sshTable(files, T("backup.col.usedBy"), boxes));
            d.body()->addWidget(new QLabel(T("backup.passphrase")));
            auto *pass = new QLineEdit;
            Ui::revealable(pass);
            d.body()->addWidget(pass);
            d.body()->addWidget(new QLabel(T("vault.repeat")));
            auto *again = new QLineEdit;
            Ui::revealable(again);
            d.body()->addWidget(again);
            QLabel *problem = warnLabel();
            d.body()->addWidget(problem);
            d.body()->addWidget(note(T("backup.passphraseNote")));
            d.setMinimumWidth(680);
            QPushButton *ok = d.buttons(T("backup.export.button"));
            auto check = [&] {
                QString why = pass->text().size() < min ? T("backup.passphraseShort", min) : pass->text() != again->text() ? T("backup.passphraseDiffers") : QString();
                problem->setText(why);
                ok->setEnabled(why.isEmpty());
            };
            QObject::connect(pass, &QLineEdit::textChanged, &d, check);
            QObject::connect(again, &QLineEdit::textChanged, &d, check);
            check();
            pass->setFocus();
            if (d.exec() != QDialog::Accepted) return;
            QString to = QFileDialog::getSaveFileName(parent, T("backup.export.title"),
                                                      QDir::homePath() + "/lemuri-backup-" + QDate::currentDate().toString(Qt::ISODate) + ".lemuri",
                                                      T("backup.fileType") + " (*.lemuri)");
            if (to.isEmpty()) return;
            QJsonArray chosen;
            for (int i = 0; i < boxes.size(); i++)
                if (boxes[i]->isChecked()) chosen.append(files[i].toObject()["name"]);
            model->request("backup.export", {{"path", to}, {"passphrase", pass->text()}, {"files", chosen}}, [parent](const QJsonValue &out) {
                Ui::warning(parent, T("backup.export.title"), out.toObject()["message"].toString());
            }, [parent](const QString &why) { Ui::warning(parent, T("backup.export.title"), T("backup.export.failed", why)); });
        });
    });
}

void BackupDialogs::importFrom(Model *model, Actions *actions, QWidget *parent) {
    QString from = QFileDialog::getOpenFileName(parent, T("backup.import.title"), QDir::homePath(),
                                                T("backup.fileType") + " (*.lemuri);;" + T("backup.allFiles") + " (*)");
    if (from.isEmpty()) return;
    // The passphrase, asked until it opens the file: with a wrong one the window stays open.
    FramedDialog d(parent, T("backup.import.title"));
    d.body()->addWidget(new QLabel(T("backup.passphrase")));
    auto *pass = new QLineEdit;
    Ui::revealable(pass);
    pass->setMinimumWidth(420);
    d.body()->addWidget(pass);
    QLabel *error = warnLabel();
    d.body()->addWidget(error);
    QPushButton *cancel = d.addButton(T("common.cancel"));
    QObject::connect(cancel, &QPushButton::clicked, &d, &QDialog::reject);
    QPushButton *ok = d.addButton(T("backup.open"));
    ok->setProperty("kind", "primary");
    ok->setDefault(true);
    QJsonObject opened;
    auto alive = std::make_shared<bool>(true);
    QObject::connect(ok, &QPushButton::clicked, &d, [&, alive] {
        ok->setEnabled(false);
        model->request("backup.open", {{"path", from}, {"passphrase", pass->text()}}, [&, alive](const QJsonValue &v) {
            if (!*alive) return;
            opened = v.toObject();
            d.accept();
        }, [&, alive](const QString &why) {
            if (!*alive) return;
            ok->setEnabled(true);
            error->setText(why);
            pass->selectAll();
        });
    });
    pass->setFocus();
    bool yes = d.exec() == QDialog::Accepted;
    *alive = false;
    if (!yes || opened.isEmpty()) return;
    QString token = opened["token"].toString();
    // The passwords go into this PC's vault: open it, or create it the first time.
    bool unlocked = false;
    actions->unlockVault([&] { unlocked = true; });
    if (!unlocked) {
        model->request("backup.close", {{"token", token}});
        return;
    }

    FramedDialog i(parent, T("backup.import.title"));
    auto *what = new QLabel(T("backup.import.what", opened["from"].toString(), Ui::dateTime(qint64(opened["created"].toDouble())),
                              opened["hosts"].toInt(), opened["folders"].toInt(), opened["secrets"].toInt()));
    what->setWordWrap(true);
    i.body()->addWidget(what);
    auto *merge = new QRadioButton(T("backup.merge"));
    auto *replace = new QRadioButton(T("backup.replace"));
    auto *group = new QButtonGroup(&i);
    group->addButton(merge);
    group->addButton(replace);
    // A PC with nothing yet takes everything; otherwise adding is the safe choice.
    (opened["replaceByDefault"].toBool() ? replace : merge)->setChecked(true);
    i.body()->addWidget(merge);
    i.body()->addWidget(note(T("backup.merge.note")));
    i.body()->addWidget(replace);
    i.body()->addWidget(note(T("backup.replace.note")));
    i.body()->addWidget(new QLabel(T("backup.import.ssh", "~/.ssh")));
    QJsonArray files = opened["files"].toArray();
    QList<QCheckBox *> boxes;
    if (files.isEmpty()) i.body()->addWidget(Ui::faint(T("backup.import.noSsh")));
    else i.body()->addWidget(sshTable(files, T("backup.col.state"), boxes));
    i.body()->addWidget(note(T("backup.import.sshNote")));
    i.setMinimumWidth(680);
    i.buttons(T("backup.import.button"));
    int here = opened["hostsHere"].toInt();
    if (i.exec() != QDialog::Accepted
        || (replace->isChecked() && here > 0 && !Ui::confirm(parent, T("backup.import.title"), T("backup.replace.ask", here), T("backup.replace.button"), true))) {
        model->request("backup.close", {{"token", token}});
        return;
    }
    QJsonArray chosen;
    for (int k = 0; k < boxes.size(); k++)
        if (boxes[k]->isChecked()) chosen.append(files[k].toObject()["name"]);
    model->request("backup.import", {{"token", token}, {"replace", replace->isChecked()}, {"files", chosen}, {"source", QFileInfo(from).fileName()}},
                   [parent](const QJsonValue &v) { Ui::warning(parent, T("backup.import.title"), v.toObject()["message"].toString()); },
                   [parent](const QString &why) { Ui::warning(parent, T("backup.import.title"), why); });
}

// ── Updates ──

namespace {
enum class Answer { Install, Skip, Later };

/** The offer: what is new, and install it, skip this version or decide later. Install only if nothing blocks it. */
Answer ask(Model *model, QWidget *parent, const QJsonObject &r, const QJsonValue &blocker) {
    FramedDialog d(parent, T("update.title", r["tag"].toString()));
    d.body()->addWidget(new QLabel(T("update.current", model->version())));
    d.body()->addWidget(new QLabel(T("update.whatsNew")));
    auto *notes = new QPlainTextEdit(readable(r["notes"].toString()));
    notes->setReadOnly(true);
    notes->setMinimumSize(560, 280);
    d.body()->addWidget(notes);
    // Updated by a package manager: said as it is; any other reason comes with what to do by hand.
    QString reason = blocker.toString();
    if (blocker.isString()) d.body()->addWidget(note(reason == T("update.blocker.packageManager") ? reason : T("update.manual", reason)));
    QPushButton *page = d.addButton(T("update.page"), true);
    QObject::connect(page, &QPushButton::clicked, &d, [r] { QDesktopServices::openUrl(QUrl(r["url"].toString())); });
    QPushButton *skip = d.addButton(T("update.skip"));
    Answer answer = Answer::Later;
    QObject::connect(skip, &QPushButton::clicked, &d, [&] {
        answer = Answer::Skip;
        d.reject();
    });
    QPushButton *later = d.addButton(T("update.later"));
    QObject::connect(later, &QPushButton::clicked, &d, &QDialog::reject);
    QPushButton *update = d.addButton(T("update.install"));
    update->setProperty("kind", "primary");
    update->setEnabled(!blocker.isString());
    QObject::connect(update, &QPushButton::clicked, &d, &QDialog::accept);
    return d.exec() == QDialog::Accepted ? Answer::Install : answer;
}

/** The top of the install window: what happens now, a bar, and the four steps one under the other with their marks. */
struct Progress {
    QLabel *now = nullptr;
    QProgressBar *bar = nullptr;
    QList<UpdateStep *> steps;

    void colour(const char *c) const {
        Theme::style(bar, QString("QProgressBar { background: @control; border: none; border-radius: 3px; }"
                                  "QProgressBar::chunk { background: @%1; border-radius: 3px; }").arg(c));
    }
    bool has(int i) const { return i >= 0 && i < steps.size(); }
    void started(int i, const QString &step, const QString &detail) const {
        steps[i]->set(UpdateStep::Now, step, detail);
        now->setText(step);
        bar->setValue(2 * i + 1);
    }
    void finished(int i, const QString &detail) const {
        steps[i]->set(UpdateStep::Done, {}, detail);
        bar->setValue(2 * (i + 1));
    }
};

Progress progress(FramedDialog *w, const QString &version) {
    Progress p;
    p.now = new QLabel(T("update.wait"));
    p.now->setWordWrap(true);
    Theme::style(p.now, "font-size: 15px; font-weight: bold;");
    w->body()->addWidget(p.now);
    p.bar = new QProgressBar;
    p.bar->setRange(0, 4 * 2);
    p.bar->setValue(0);
    p.bar->setTextVisible(false);
    p.bar->setFixedHeight(6);
    p.colour("accent");
    w->body()->addWidget(p.bar);
    auto *list = new QVBoxLayout;
    list->setSpacing(10);
    for (const QString &label : {T("update.step.download", "lemuri " + version), T("update.step.verify"),
                                 T("update.step.install"), T("update.step.ready")}) {
        auto *row = new UpdateStep(label);
        p.steps.append(row);
        list->addWidget(row);
    }
    w->body()->addLayout(list);
    return p;
}

/** The details, as in Synaptic: the lines of the download, the signature and apt in a terminal of their own. */
struct Details {
    QToolButton *more = nullptr;
    QPlainTextEdit *log = nullptr;

    void line(const QString &text, const QColor &colour = QColor()) const {
        QTextCharFormat f;
        if (colour.isValid()) f.setForeground(colour);
        QTextCursor c(log->document());
        c.movePosition(QTextCursor::End);
        if (!log->document()->isEmpty()) c.insertBlock();
        c.insertText(text, f);
        log->verticalScrollBar()->setValue(log->verticalScrollBar()->maximum());
    }
};

Details details(FramedDialog *w) {
    Details d;
    d.more = new QToolButton;
    d.more->setText(T("update.details"));
    d.more->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    d.more->setArrowType(Qt::DownArrow);
    d.more->setCheckable(true);
    d.more->setChecked(true);
    d.more->setAutoRaise(true);
    Theme::style(d.more, "QToolButton { color: @topFaint; border: none; padding: 2px 0; }");
    w->body()->addWidget(d.more, 0, Qt::AlignLeft);
    d.log = new QPlainTextEdit;
    d.log->setReadOnly(true);
    d.log->setMaximumBlockCount(5000);
    d.log->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    d.log->setMinimumHeight(200);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPointSizeF(std::max(8.0, QFont().pointSizeF() - 1));
    d.log->setFont(mono);
    Theme::style(d.log, "QPlainTextEdit { background: @terminalBg; color: @terminalFg; border: 1px solid @border;"
                        " border-radius: 6px; padding: 6px; }");
    w->body()->addWidget(d.log, 1);
    QObject::connect(d.more, &QToolButton::toggled, w, [w, d](bool on) {
        d.more->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        d.log->setVisible(on);
        w->adjustSize();
    });
    return d;
}

/** The install window: follows the backend's steps and lines until update.install answers, then offers the restart. */
void install(Model *model, QWidget *parent, const QJsonObject &r) {
    QString tag = r["tag"].toString();
    auto *w = new FramedDialog(parent, T("update.installing", tag));
    w->setAttribute(Qt::WA_DeleteOnClose);
    w->setMinimumWidth(600);
    QPointer<FramedDialog> guard = w;
    auto refit = [guard] {
        QTimer::singleShot(0, guard, [guard] { if (guard) guard->fitTexts(); });
    };
    Progress p = progress(w, r["version"].toString());
    Details d = details(w);
    QLabel *wait = note(T("update.wait.note"));
    w->body()->addWidget(wait);
    QPushButton *close = w->addButton(T("common.close"));
    close->setEnabled(false);
    QObject::connect(close, &QPushButton::clicked, w, &QDialog::reject);

    auto current = std::make_shared<int>(-1);
    QMetaObject::Connection c = QObject::connect(model->backend(), &Backend::event, w,
                                                 [=](const QString &e, const QJsonObject &m) {
        if (!guard) return;
        int i = m["index"].toInt(-1);
        if (e == "updateStep" && p.has(i)) {
            *current = i;
            p.started(i, m["step"].toString(), m["detail"].toString());
            refit();
        } else if (e == "updateStepDone" && p.has(i)) {
            p.finished(i, m["detail"].toString());
            refit();
        } else if (e == "updateLog") {
            QString l = m["line"].toString();
            d.line(l, l.startsWith("$ ") ? Theme::infoText : l.startsWith("E: ") ? Theme::errorText : l.startsWith("W: ") ? Theme::warn : QColor());
        }
    });
    model->request("update.install", {}, [=](const QJsonValue &) {
        if (!guard) return;
        QObject::disconnect(c);
        p.steps.last()->set(UpdateStep::Done, {}, {});
        p.bar->setValue(p.bar->maximum());
        p.colour("ok");
        p.now->setText(T("update.done", tag));
        wait->hide();
        // The backend starts the new copy once this one has ended (the installed package: /usr/bin/lemuri).
        QPushButton *quit = guard->addButton(T("update.restart"));
        quit->setProperty("kind", "primary");
        QObject::connect(quit, &QPushButton::clicked, qApp, [model] {
            model->request("update.restart", {}, [](const QJsonValue &) { QApplication::quit(); },
                           [](const QString &) { QApplication::quit(); });
        });
        close->setEnabled(true);
        refit();
    }, [=](const QString &why) {
        if (!guard) return;
        QObject::disconnect(c);
        if (*current >= 0) p.steps[*current]->set(UpdateStep::Failed, {}, why);
        p.colour("failure");
        p.now->setText(T("update.failed"));
        wait->hide();
        d.line(why, Theme::errorText);
        d.more->setChecked(true);
        close->setEnabled(true);
        refit();
    });
    w->open();
}
}  // namespace

void UpdateDialogs::offer(Model *model, QWidget *parent, const QJsonObject &r) {
    model->request("update.blocker", {}, [=](const QJsonValue &blocker) {
        switch (ask(model, parent, r, blocker)) {
        case Answer::Install: install(model, parent, r); break;
        case Answer::Skip: model->request("update.skip", {{"version", r["version"]}}); break;
        case Answer::Later: model->request("update.later"); break;
        }
    });
}

// ── Settings ──

namespace {
/** A group with its title and the items indented below. */
QWidget *group(const QString &title, const QList<QWidget *> &items) {
    auto *g = new QWidget;
    auto *col = new QVBoxLayout(g);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(8);
    auto *t = new QLabel(title);
    Theme::style(t, "font-weight: bold; font-size: 13px;");
    col->addWidget(t);
    auto *inside = new QVBoxLayout;
    inside->setContentsMargins(14, 0, 0, 0);
    inside->setSpacing(8);
    for (QWidget *w : items) inside->addWidget(w);
    col->addLayout(inside);
    return g;
}

QWidget *line(const QList<QWidget *> &buttons) {
    auto *w = new QWidget;
    auto *r = new QHBoxLayout(w);
    r->setContentsMargins(0, 0, 0, 0);
    r->setSpacing(8);
    for (QWidget *b : buttons) r->addWidget(b);
    r->addStretch(1);
    return w;
}

/**
 * Labelled fields, one under the other: the labels in a column of their own, the fields lined up after them, the
 * same in every group of a page. An empty label: the field alone, still in the fields' column.
 */
QWidget *form(const QList<QPair<QString, QWidget *>> &rows) {
    constexpr int LABELS = 120;
    auto *w = new QWidget;
    auto *g = new QGridLayout(w);
    g->setContentsMargins(0, 0, 0, 0);
    g->setHorizontalSpacing(12);
    g->setVerticalSpacing(8);
    g->setColumnMinimumWidth(0, LABELS);
    g->setColumnStretch(2, 1);
    for (int r = 0; r < rows.size(); r++) {
        if (!rows[r].first.isEmpty()) g->addWidget(new QLabel(rows[r].first), r, 0, Qt::AlignLeft | Qt::AlignVCenter);
        g->addWidget(rows[r].second, r, 1, Qt::AlignLeft | Qt::AlignVCenter);
    }
    return w;
}

QWidget *page(const QList<QWidget *> &groups) {
    auto *p = new QWidget;
    auto *col = new QVBoxLayout(p);
    col->setContentsMargins(22, 4, 22, 16);
    col->setSpacing(22);
    for (QWidget *g : groups) col->addWidget(g);
    col->addStretch(1);
    return p;
}
}  // namespace

namespace {
/** The settings applied with OK or Apply (the vault, backup and update buttons act at once). */
struct Choices {
    QComboBox *language = nullptr, *probe = nullptr, *theme = nullptr, *commands = nullptr;
    QCheckBox *splash = nullptr, *types = nullptr, *alerts = nullptr, *updateAlerts = nullptr, *lan = nullptr, *carrierGrade = nullptr, *automatic = nullptr;
    /** Only on GNOME with the installed app (Dock::available). */
    QCheckBox *dock = nullptr;
    /** The terminal's look: its font and size, its background and text (invalid: the theme's). */
    QFontComboBox *font = nullptr;
    QSpinBox *size = nullptr, *scrollback = nullptr;
    QPushButton *bg = nullptr, *fg = nullptr;
    QCheckBox *currentLine = nullptr;
    std::shared_ptr<QColor> bgColour = std::make_shared<QColor>(), fgColour = std::make_shared<QColor>();
    static inline const QStringList CODES{"auto", "en", "it"};
    static inline const QList<int> PROBE_MINUTES{5, 15, 0};

    /** All of them in one string: Apply is on only if it differs from the one saved. */
    QString state() const {
        return QString("%1|%2|%3|%4|%5|%6|%7|%8").arg(theme->currentIndex()).arg(language->currentIndex()).arg(probe->currentIndex()).arg(types->isChecked())
                .arg(lan->isChecked()).arg(automatic->isChecked()).arg(splash->isChecked()).arg(carrierGrade->isChecked()) + (dock && dock->isChecked() ? "|dock" : "")
                + QString("|%1|%2|%3|%4|%5").arg(font->currentFont().family()).arg(size->value()).arg(scrollback->value()).arg(colourName(*bgColour)).arg(colourName(*fgColour))
                + (currentLine->isChecked() ? "|line" : "") + QString("|commands%1").arg(commands->currentIndex())
                + (alerts->isChecked() ? "|alerts" : "") + (updateAlerts->isChecked() ? "|updateAlerts" : "");
    }
    /** A colour as saved: #rrggbb, or empty for the theme's. */
    static QString colourName(const QColor &c) { return c.isValid() ? c.name() : QString(); }
    /** A colour button: a swatch and its #rrggbb; the theme's colour (`c` invalid) shown the same, "Theme" beside it in its tip. */
    static void showColour(QPushButton *b, const QColor &c, const QColor &theme) {
        b->setToolTip(c.isValid() ? QString() : T("settings.terminalThemeColour"));
        if (!c.isValid()) {
            showColour(b, theme, theme);
            b->setToolTip(T("settings.terminalThemeColour"));
            return;
        }
        QPixmap swatch(14, 14);
        swatch.fill(Qt::transparent);
        QPainter p(&swatch);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QColor(128, 128, 128));
        p.setBrush(c);
        p.drawRoundedRect(QRectF(0.5, 0.5, 13, 13), 3, 3);
        p.end();
        b->setIcon(QIcon(swatch));
        b->setText(c.name());
    }
};

struct Page {
    QString name, icon;
    QWidget *body;
};

/** The theme (at once), the language (at the next start) and the splash screen. */
QWidget *appearancePage(const QJsonObject &ui, Choices &c) {
    c.theme = new QComboBox;
    for (const Theme::Choice &t : Theme::choices()) c.theme->addItem(T(t.name), QString(t.id));
    c.theme->setCurrentIndex(std::max(0, c.theme->findData(Theme::current())));
    // Lists and buttons of one width, so the page reads as one column.
    constexpr int FIELD = 240;
    c.theme->setMinimumWidth(FIELD);
    c.language = new QComboBox;
    c.language->addItems({T("menu.language.auto"), "English", "Italiano"});
    c.language->setCurrentIndex(std::max(0, int(Choices::CODES.indexOf(ui["language"].toString("auto")))));
    c.language->setMinimumWidth(FIELD);
    c.splash = new QCheckBox(T("menu.splash"));
    c.splash->setChecked(ui["splash"].toString("true") != "false");
    QList<QWidget *> window{c.splash};
    if (Dock::available()) {
        c.dock = new QCheckBox(T("settings.dock"));
        c.dock->setChecked(Dock::pinned());
        window << c.dock << note(T("settings.dock.note"));
    }
    // The terminal: a fixed-width font, its size, and colours over the theme's.
    c.font = new QFontComboBox;
    c.font->setFontFilters(QFontComboBox::MonospacedFonts);
    c.font->setCurrentFont(QFont(ui["terminalFont"].toString("DejaVu Sans Mono")));
    c.font->setMinimumWidth(FIELD);
    c.size = new QSpinBox;
    c.size->setRange(8, 32);
    c.size->setSuffix(" px");
    c.size->setValue(ui["terminalFontSize"].toString().toInt() > 0 ? ui["terminalFontSize"].toString().toInt() : TerminalView::DEFAULT_PX);
    *c.bgColour = QColor(ui["terminalBg"].toString());
    *c.fgColour = QColor(ui["terminalFg"].toString());
    c.bg = new QPushButton;
    c.fg = new QPushButton;
    Choices::showColour(c.bg, *c.bgColour, Theme::themeTerminalBg());
    Choices::showColour(c.fg, *c.fgColour, Theme::themeTerminalFg());
    for (QPushButton *b : {c.bg, c.fg}) b->setMinimumWidth(120);
    QPushButton *themeColours = new QPushButton(T("settings.terminalThemeColours"));
    // Left to the theme: another theme, chosen above, shows its colours at once.
    Theme::follow(c.bg, [&c] {
        if (!c.bgColour->isValid()) Choices::showColour(c.bg, QColor(), Theme::themeTerminalBg());
        if (!c.fgColour->isValid()) Choices::showColour(c.fg, QColor(), Theme::themeTerminalFg());
    });
    // The lines kept above the screen, per terminal: lines without their blank end, so 100 000 stay reasonable.
    c.scrollback = new QSpinBox;
    c.scrollback->setRange(TerminalView::MIN_SCROLLBACK, TerminalView::MAX_SCROLLBACK);
    c.scrollback->setSingleStep(1000);
    c.scrollback->setGroupSeparatorShown(true);
    c.scrollback->setSuffix(" " + T("settings.terminalScrollback.lines"));
    c.scrollback->setValue(ui["terminalScrollback"].toString().toInt() > 0 ? ui["terminalScrollback"].toString().toInt() : TerminalView::DEFAULT_SCROLLBACK);
    // What that takes with every line full, 140 columns wide: said beside it, since each open terminal takes its own.
    auto *memory = Ui::faint(QString());
    auto estimate = [memory](int lines) {
        memory->setText(T("settings.terminalScrollback.memory", QString::number(std::max<qint64>(1, qint64(lines) * 140 * qint64(sizeof(VTermScreenCell)) / 1000000))));
    };
    estimate(c.scrollback->value());
    QObject::connect(c.scrollback, &QSpinBox::valueChanged, memory, estimate);
    c.currentLine = new QCheckBox(T("settings.terminalCurrentLine"));
    c.currentLine->setChecked(ui["terminalCurrentLine"].toString("true") != "false");
    // The picker starts from the colour in use: the chosen one, or the theme's.
    auto pick = [](QPushButton *b, std::shared_ptr<QColor> colour, const QColor &theme, const QString &title) {
        QObject::connect(b, &QPushButton::clicked, b, [=] {
            QColor chosen = QColorDialog::getColor(colour->isValid() ? *colour : theme, b->window(), title);
            if (!chosen.isValid()) return;
            *colour = chosen;
            Choices::showColour(b, chosen, chosen);
            emit b->toggled(false);  // tells the buttons row that something changed
        });
    };
    pick(c.bg, c.bgColour, Theme::terminalBg, T("settings.terminalBg"));
    pick(c.fg, c.fgColour, Theme::terminalFg, T("settings.terminalFg"));
    QObject::connect(themeColours, &QPushButton::clicked, themeColours, [=, &c] {
        *c.bgColour = QColor();
        *c.fgColour = QColor();
        Choices::showColour(c.bg, QColor(), Theme::themeTerminalBg());
        Choices::showColour(c.fg, QColor(), Theme::themeTerminalFg());
        emit c.bg->toggled(false);
    });
    QWidget *terminal = form({{T("settings.terminalFont"), c.font},
                              {T("settings.terminalSize"), c.size},
                              {T("settings.terminalBg"), c.bg},
                              {T("settings.terminalFg"), line({c.fg, themeColours})},
                              {T("settings.terminalScrollback"), line({c.scrollback, memory})},
                              {QString(), c.currentLine}});
    // The theme changes at once, the language at the next start: said beside it.
    // The commands: the column of icons on the left, or a menu bar at the top as most programs have.
    c.commands = new QComboBox;
    c.commands->addItems({T("settings.commands.side"), T("settings.commands.menu")});
    c.commands->setCurrentIndex(ui["menuBar"].toString() == "true" ? 1 : 0);
    c.commands->setMinimumWidth(FIELD);
    QWidget *look = form({{T("settings.theme"), c.theme},
                          {T("settings.language"), line({c.language, Ui::faint(T("settings.afterRestart"))})},
                          {T("settings.commands"), c.commands}});
    return page({group(T("settings.interface"), {look}),
                 group(T("settings.terminalLook"), {terminal, note(T("settings.terminalLook.note"))}),
                 group(T("settings.window"), window)});
}

/** The vault's state, and its buttons, which act at once. */
QWidget *vaultPage(Model *model, Actions *actions, QDialog &d) {
    auto *vaultState = new QLabel;
    QPushButton *lockOrOpen = Ui::button("", "lock");
    QPushButton *change = Ui::button(T("menu.changeMaster"), "edit", [actions] { actions->changeVaultPassword(); });
    auto onVault = [=] {
        vaultState->setText(model->vaultOpen() ? T("status.vault.open") : T("status.vault.locked"));
        lockOrOpen->setText(model->vaultOpen() ? T("menu.vault.lock") : model->vaultExists() ? T("vault.unlock.title") : T("vault.create.title"));
        change->setEnabled(model->vaultExists());
    };
    QObject::connect(lockOrOpen, &QPushButton::clicked, &d, [actions] { actions->toggleVault(); });
    QObject::connect(model, &Model::vaultChanged, &d, onVault);
    onVault();
    return page({group(T("common.status"), {vaultState, note(T("settings.vault.note"))}), group(T("settings.actions"), {line({lockOrOpen, change})})});
}

QWidget *backupPage(Model *model, Actions *actions, QWidget *parent) {
    return page({group(T("settings.backup"), {note(T("settings.backup.note")),
        line({Ui::button(T("backup.export.menu"), "upload", [=] { BackupDialogs::exportAll(model, actions, parent); }),
              Ui::button(T("backup.import.menu"), "download", [=] { BackupDialogs::importFrom(model, actions, parent); })})})});
}

/** How often the probe runs; whether Lemuri may type commands into the terminal. */
QWidget *serversPage(const QJsonObject &ui, Choices &c) {
    c.probe = new QComboBox;
    c.probe->addItems({T("settings.probe.every5"), T("settings.probe.every15"), T("settings.probe.never")});
    // Every minute, a choice of older versions, is every 5 minutes now (Probe::MIN_MINUTES).
    int minutes = ui["probeMinutes"].toString("5").toInt();
    c.probe->setCurrentIndex(minutes == 0 ? 2 : minutes >= 15 ? 1 : 0);
    c.types = new QCheckBox(T("settings.typesCommands"));
    c.types->setChecked(ui["terminalCommands"].toString() == "true");
    c.alerts = new QCheckBox(T("settings.alerts"));
    c.alerts->setChecked(ui["alerts"].toString("true") != "false");
    c.updateAlerts = new QCheckBox(T("settings.updateAlerts"));
    c.updateAlerts->setChecked(ui["updateAlerts"].toString("true") != "false");
    return page({group(T("settings.probe"), {c.probe, note(T("settings.probe.note")), c.alerts, note(T("settings.alerts.note")),
                                             c.updateAlerts, note(T("settings.updateAlerts.note"))}),
                 group(T("settings.terminal"), {c.types, note(T("settings.typesCommands.note"))})});
}

QWidget *networkPage(Model *model, Choices &c) {
    c.lan = new QCheckBox(T("lan.enable"));
    c.lan->setChecked(model->lanOn());
    c.carrierGrade = new QCheckBox(T("settings.lan.carrierGrade"));
    c.carrierGrade->setChecked(model->lanCarrierGrade());
    return page({group(T("settings.lan"), {c.lan, note(T("settings.lan.note")), c.carrierGrade, note(T("settings.lan.carrierGrade.note"))})});
}

/** The last check, a check now, what is new; whether to check every day. */
QWidget *updatesPage(Model *model, QWidget *parent, const QJsonObject &up, Choices &c, QDialog &d) {
    auto *updateState = new QLabel;
    updateState->setWordWrap(true);
    QPushButton *show = Ui::primary(T("settings.updates.show"), "download", [=] {
        if (!model->updateAvailable().isEmpty()) UpdateDialogs::offer(model, parent, model->updateAvailable());
    });
    auto onUpdates = [=](qint64 last) {
        QJsonObject r = model->updateAvailable();
        updateState->setText(!r.isEmpty() ? T("settings.updates.available", r["tag"].toString())
                             : last == 0 ? T("settings.updates.never")
                             : T("settings.updates.latest", model->version(), Ui::dateTime(last)));
        show->setVisible(!r.isEmpty());
    };
    onUpdates(qint64(up["lastCheck"].toDouble()));
    QPushButton *check = Ui::button(T("settings.updates.check"), "refresh");
    QPointer<QLabel> stateGuard = updateState;
    QObject::connect(check, &QPushButton::clicked, &d, [=] {
        updateState->setText(T("settings.updates.checking"));
        check->setEnabled(false);
        model->request("update.check", {}, [=](const QJsonValue &r) {
            if (!stateGuard) return;
            check->setEnabled(true);
            model->setUpdateAvailable(r.toObject());
            onUpdates(QDateTime::currentMSecsSinceEpoch());
            // Asked by hand: what is new opens at once.
            if (r.isObject()) UpdateDialogs::offer(model, parent, r.toObject());
        }, [=](const QString &why) {
            if (!stateGuard) return;
            check->setEnabled(true);
            updateState->setText(T("settings.updates.error", why));
        });
    });
    c.automatic = new QCheckBox(T("settings.updates.automatic"));
    c.automatic->setChecked(up["automatic"].toBool(true));
    return page({group(T("common.status"), {updateState, line({check, show})}),
                 group(T("settings.updates.automaticGroup"), {c.automatic, note(T("settings.updates.note"))})});
}

QWidget *aboutPage(Model *model) {
    auto *about = new QWidget;
    auto *g = new QGridLayout(about);
    g->setContentsMargins(0, 0, 0, 0);
    g->setHorizontalSpacing(16);
    QString data = model->info()["data"].toString(QDir::homePath() + "/.lemuri");
    QList<QPair<QString, QString>> rows{{T("settings.version"), model->version()}, {T("settings.user"), model->info()["user"].toString()},
                                       {T("settings.data"), data}, {T("settings.logs"), data + "/logs"},
                                       {"Qt", qVersion()}};
    for (int i = 0; i < rows.size(); i++) {
        g->addWidget(Ui::faint(rows[i].first), i, 0);
        g->addWidget(i == 2 || i == 3 ? Ui::code(rows[i].second) : new QLabel(rows[i].second), i, 1);
    }
    g->setColumnStretch(1, 1);
    return page({group("Lemuri", {about})});
}

/** The list of sections with the search on the left, the page on the right; the search field in `search`. */
QWidget *sections(const QList<Page> &pages, QDialog &d, QLineEdit **search) {
    auto *body = new QWidget;
    auto *row = new QHBoxLayout(body);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    auto *left = new QWidget;
    left->setObjectName("settingsLeft");
    left->setAttribute(Qt::WA_StyledBackground);
    Theme::style(left, "#settingsLeft { background: @veil; border-right: 1px solid @edge; }"
                        "QListWidget { background: transparent; border: none; outline: none; }"
                        "QListWidget::item { padding: 5px 10px; border-top-left-radius: 4px; border-bottom-left-radius: 4px; }"
                        "QListWidget::item:hover { background: @controlHover; }"
                        "QListWidget::item:selected { background: @listSelected; color: @text; font-weight: bold; }");
    left->setFixedWidth(220);
    auto *lc = new QVBoxLayout(left);
    lc->setContentsMargins(10, 10, 0, 10);
    auto *field = new QLineEdit;
    field->setPlaceholderText(T("settings.search"));
    lc->addWidget(field);
    auto *list = new QListWidget;
    list->setIconSize(QSize(15, 15));
    for (const Page &p : pages) list->addItem(new QListWidgetItem(Icons::icon(p.icon, 15, Theme::text), p.name));
    lc->addWidget(list, 1);
    row->addWidget(left);
    auto *right = new QWidget;
    auto *rc = new QVBoxLayout(right);
    rc->setContentsMargins(0, 12, 0, 0);
    auto *title = new QLabel;
    Theme::style(title, "font-size: 17px; font-weight: 800; padding: 0 22px;");
    rc->addWidget(title);
    auto *stack = new QStackedWidget;
    for (const Page &p : pages) {
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidget(p.body);
        stack->addWidget(scroll);
    }
    auto *empty = new QLabel(T("settings.noResults"));
    Theme::style(empty, "color: @faint; padding: 22px;");
    empty->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    stack->addWidget(empty);
    rc->addWidget(stack, 1);
    row->addWidget(right, 1);
    QObject::connect(list, &QListWidget::currentRowChanged, &d, [=](int i) {
        if (i < 0) return;
        title->setText(pages[i].name);
        stack->setCurrentIndex(i);
    });
    // The search keeps the sections whose name or texts contain it.
    QObject::connect(field, &QLineEdit::textChanged, &d, [=](const QString &text) {
        QString q = text.trimmed().toLower();
        int first = -1;
        for (int i = 0; i < pages.size(); i++) {
            bool in = q.isEmpty() || pages[i].name.toLower().contains(q);
            for (QLabel *l : pages[i].body->findChildren<QLabel *>()) in = in || l->text().toLower().contains(q);
            for (QAbstractButton *b : pages[i].body->findChildren<QAbstractButton *>()) in = in || b->text().toLower().contains(q);
            list->item(i)->setHidden(!in);
            if (in && first < 0) first = i;
        }
        if (first < 0) {
            title->clear();
            stack->setCurrentWidget(empty);
        } else if (list->currentRow() < 0 || list->item(list->currentRow())->isHidden()) {
            list->setCurrentRow(first);
        }
    });
    list->setCurrentRow(0);
    *search = field;
    return body;
}

/** OK, Cancel and Apply: Apply is on only if something changed; OK applies what changed and closes. */
void buttons(FramedDialog &d, Model *model, const Choices &c) {
    auto saved = std::make_shared<QString>(c.state());
    QPushButton *ok = d.addButton("OK");
    ok->setProperty("kind", "primary");
    QPushButton *cancel = d.addButton(T("common.cancel"));
    QPushButton *apply = d.addButton(T("settings.apply"));
    auto compare = [=] { apply->setEnabled(c.state() != *saved); };
    QObject::connect(c.language, &QComboBox::currentIndexChanged, &d, compare);
    QObject::connect(c.theme, &QComboBox::currentIndexChanged, &d, compare);
    QObject::connect(c.commands, &QComboBox::currentIndexChanged, &d, compare);
    QObject::connect(c.probe, &QComboBox::currentIndexChanged, &d, compare);
    for (QCheckBox *box : {c.types, c.alerts, c.updateAlerts, c.lan, c.automatic, c.splash, c.carrierGrade, c.dock, c.currentLine})
        if (box) QObject::connect(box, &QCheckBox::toggled, &d, compare);
    QObject::connect(c.font, &QFontComboBox::currentFontChanged, &d, compare);
    QObject::connect(c.size, &QSpinBox::valueChanged, &d, compare);
    QObject::connect(c.scrollback, &QSpinBox::valueChanged, &d, compare);
    for (QPushButton *b : {c.bg, c.fg}) QObject::connect(b, &QPushButton::toggled, &d, compare);
    compare();
    auto save = [=] {
        model->request("prefs.put", {{"node", "ui"}, {"values", QJsonObject{{"language", Choices::CODES[c.language->currentIndex()]},
                                                                            {"terminalCommands", c.types->isChecked() ? "true" : "false"},
                                                                            {"splash", c.splash->isChecked() ? "true" : "false"},
                                                                            {"alerts", c.alerts->isChecked() ? "true" : "false"},
                                                                            {"updateAlerts", c.updateAlerts->isChecked() ? "true" : "false"},
                                                                            {"theme", c.theme->currentData().toString()},
                                                                            {"terminalFont", c.font->currentFont().family()},
                                                                            {"terminalFontSize", QString::number(c.size->value())},
                                                                            {"terminalBg", Choices::colourName(*c.bgColour)},
                                                                            {"terminalFg", Choices::colourName(*c.fgColour)},
                                                                            {"terminalCurrentLine", c.currentLine->isChecked() ? "true" : "false"},
                                                                            {"terminalScrollback", QString::number(c.scrollback->value())},
                                                                            {"menuBar", c.commands->currentIndex() == 1 ? "true" : "false"}}}});
        model->setMenuBar(c.commands->currentIndex() == 1);
        Splash::remember(c.splash->isChecked());
        Theme::remember(c.theme->currentData().toString());
        Theme::change(c.theme->currentData().toString());
        Theme::setTerminalColours(*c.bgColour, *c.fgColour);
        TerminalView::setLook(c.font->currentFont().family(), c.size->value());
        TerminalView::setCurrentLine(c.currentLine->isChecked());
        TerminalView::setScrollback(c.scrollback->value());
        model->setTypesCommands(c.types->isChecked());
        model->setAlerts(c.alerts->isChecked());
        model->request("monitor.probeMinutes", {{"minutes", Choices::PROBE_MINUTES[c.probe->currentIndex()]}});
        if (c.lan->isChecked() != model->lanOn()) model->request("lan.on", {{"on", c.lan->isChecked()}});
        if (c.carrierGrade->isChecked() != model->lanCarrierGrade())
            model->request("lan.carrierGrade", {{"on", c.carrierGrade->isChecked()}}, [model](const QJsonValue &) { model->refreshTeam(); });
        model->request("update.automatic", {{"on", c.automatic->isChecked()}});
        if (c.dock && c.dock->isChecked() != Dock::pinned()) {
            // Chosen here: the question of the first start is not asked any more.
            model->request("prefs.put", {{"node", "ui"}, {"values", QJsonObject{{"dockAsked", "true"}}}});
            if (!Dock::pin(c.dock->isChecked())) Ui::warning(QApplication::activeWindow(), T("settings.dock"), T("settings.dock.failed"));
        }
        *saved = c.state();
        compare();
    };
    QObject::connect(apply, &QPushButton::clicked, &d, save);
    QObject::connect(ok, &QPushButton::clicked, &d, [&d, save, apply] {
        if (apply->isEnabled()) save();
        d.accept();
    });
    QObject::connect(cancel, &QPushButton::clicked, &d, &QDialog::reject);
}
}  // namespace

void SettingsDialog::open(Model *model, Actions *actions, QWidget *parent) {
    // The settings and the update state first: the pages open with them.
    model->request("prefs.get", {{"node", "ui"}}, [=](const QJsonValue &pv) {
        QJsonObject ui = pv.toObject();
        model->request("update.state", {}, [=](const QJsonValue &uv) {
            FramedDialog d(parent, T("activity.settings"));
            d.body()->setContentsMargins(0, 0, 0, 0);
            Choices c;
            QList<Page> pages{{T("settings.appearance"), "moon", appearancePage(ui, c)},
                              {T("settings.vault"), "lock", vaultPage(model, actions, d)},
                              {T("settings.backup"), "save", backupPage(model, actions, parent)},
                              {T("settings.servers"), "shield", serversPage(ui, c)},
                              {T("settings.lan"), "network", networkPage(model, c)},
                              {T("settings.updates"), "download", updatesPage(model, parent, uv.toObject(), c, d)},
                              {T("settings.about"), "note", aboutPage(model)}};
            QLineEdit *search = nullptr;
            d.body()->addWidget(sections(pages, d, &search));
            d.resize(900, 640);
            buttons(d, model, c);
            search->setFocus();
            d.exec();
        });
    });
}
