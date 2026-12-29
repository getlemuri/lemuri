#include "dialogs/Commands.h"

#include "app/tools/Texts.h"
#include "terminal/TerminalView.h"
#include "widgets/look/Theme.h"
#include "widgets/parts/Ui.h"

#include <QFormLayout>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

namespace {
const QRegularExpression &variable() {
    static const QRegularExpression r(R"(\{\{\s*([\p{L}_][\p{L}\p{N}_ -]*?)\s*\}\})", QRegularExpression::UseUnicodePropertiesOption);
    return r;
}

/** The values last given, by variable: offered again. Only in memory, they may be anything. */
QHash<QString, QString> &lastValues() {
    static QHash<QString, QString> values;
    return values;
}

QLabel *wrapped(QLabel *l) {
    l->setWordWrap(true);
    return l;
}
}  // namespace

QStringList CommandsDialog::variables(const QString &text) {
    QStringList names;
    for (auto it = variable().globalMatch(text); it.hasNext();) names << it.next().captured(1);
    names.removeDuplicates();
    return names;
}

QString CommandsDialog::filled(const QString &text, const QHash<QString, QString> &values) {
    // In one pass: a value that holds {{something}} itself is not looked into.
    QString out;
    qsizetype from = 0;
    for (auto it = variable().globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        const QString value = values.value(m.captured(1));
        out += text.mid(from, m.capturedStart() - from) + (value.isEmpty() ? m.captured() : value);
        from = m.capturedEnd();
    }
    return out + text.mid(from);
}

void CommandsDialog::edit(Model *model, QWidget *parent, int index) {
    QList<SavedCommand> commands = model->savedCommands();
    if (index >= commands.size()) return;
    const SavedCommand c = index < 0 ? SavedCommand{} : commands[index];
    FramedDialog d(parent, T(index < 0 ? "command.dialog.new" : "command.dialog.edit"));
    d.body()->addWidget(new QLabel(T("command.name")));
    auto *name = new QLineEdit(c.name);
    name->setMinimumWidth(520);
    d.body()->addWidget(name);
    d.body()->addWidget(new QLabel(T("command.text")));
    // One line: a new line would be an Enter.
    auto *text = new QLineEdit(c.text);
    text->setFont(QFont("monospace"));
    text->setPlaceholderText("journalctl -fu {{service}}");
    d.body()->addWidget(text);
    d.body()->addWidget(wrapped(Ui::faint(T("command.note", "{{service}}"))));
    QPushButton *ok = d.buttons(T("command.save"));
    auto refresh = [=] { ok->setEnabled(!name->text().trimmed().isEmpty() && !text->text().trimmed().isEmpty()); };
    QObject::connect(name, &QLineEdit::textChanged, &d, refresh);
    QObject::connect(text, &QLineEdit::textChanged, &d, refresh);
    refresh();
    name->setFocus();
    if (d.exec() != QDialog::Accepted) return;
    const SavedCommand made{name->text().trimmed(), text->text().trimmed()};
    if (index < 0) commands << made;
    else commands[index] = made;
    model->setSavedCommands(commands);
}

void CommandsDialog::write(Model *model, QWidget *parent, Session *s, const SavedCommand &command) {
    if (!model->sessions().contains(s) || !s->view) return;
    const QStringList names = variables(command.text);
    QStringList where;
    if (s->tab()->synced)
        for (Session *p : s->tab()->panes()) where << p->title;
    QString line = command.text;
    if (!names.isEmpty() || where.size() > 1) {
        FramedDialog d(parent, command.name);
        QHash<QString, QLineEdit *> fields;
        QFormLayout *form = nullptr;
        if (!names.isEmpty()) d.body()->addLayout(form = new QFormLayout);
        for (const QString &n : names) {
            auto *f = new QLineEdit(lastValues().value(n));
            f->setMinimumWidth(360);
            f->selectAll();
            form->addRow(n, f);
            fields.insert(n, f);
        }
        d.body()->addWidget(Ui::faint(T("command.preview")));
        QLabel *preview = wrapped(Ui::code(QString()));
        preview->setTextFormat(Qt::PlainText);
        preview->setMinimumWidth(420);
        d.body()->addWidget(preview);
        if (where.size() > 1) {
            auto *into = new QLabel(T("command.where", QString::number(where.size()), where.join(", ")));
            into->setTextFormat(Qt::PlainText);
            Theme::style(into, "color: @warn;");
            d.body()->addWidget(wrapped(into));
        }
        QPushButton *ok = d.buttons(T("command.write"));
        auto refresh = [&] {
            QHash<QString, QString> values;
            bool all = true;
            for (auto it = fields.begin(); it != fields.end(); ++it) {
                values.insert(it.key(), it.value()->text());
                all = all && !it.value()->text().isEmpty();
            }
            line = filled(command.text, values);
            preview->setText(line);
            ok->setEnabled(all);
            d.fitTexts();
        };
        for (QLineEdit *f : fields) QObject::connect(f, &QLineEdit::textChanged, &d, refresh);
        refresh();
        if (!names.isEmpty()) fields[names.first()]->setFocus();
        if (d.exec() != QDialog::Accepted) return;
        for (auto it = fields.begin(); it != fields.end(); ++it) lastValues().insert(it.key(), it.value()->text());
        // The terminal may have been closed, or its tab synced, while the dialog was open.
        if (!model->sessions().contains(s) || !s->view) return;
        QStringList now;
        if (s->tab()->synced)
            for (Session *p : s->tab()->panes()) now << p->title;
        if (now != where) return;
    }
    s->view->insertLine(line);
    s->view->setFocus();
}
