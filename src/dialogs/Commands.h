#pragma once

#include "app/core/Model.h"

#include <QStringList>

class QWidget;

/**
 * The saved commands: a name and one line of shell, with {{variables}} asked each time. Chosen, a command is written at
 * the prompt of the terminal and never run: Enter is the user's.
 */
namespace CommandsDialog {
/** The variables of a command, each once, in order. "{{name}}", since {a,b}, ${HOME} and {print} are the shell's. */
QStringList variables(const QString &text);
/** The command with its variables replaced; one without a value stays as written. */
QString filled(const QString &text, const QHash<QString, QString> &values);
/** A command made (index -1) or changed. */
void edit(Model *model, QWidget *parent, int index);
/**
 * Writes it at the prompt of `s`, or of every part of its tab when they are synced. With variables, or more than one
 * terminal, a dialog comes first: the values, the command as it will be written, and where.
 */
void write(Model *model, QWidget *parent, Session *s, const SavedCommand &command);
}  // namespace CommandsDialog
