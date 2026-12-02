#pragma once

/**
 * "lemuri --ssh NAME": the shell of a server of the list in the terminal it is typed in (Terminator, GNOME Terminal...),
 * without the window. Its own backend signs in as the app does: the key, the jump hosts, the password in the vault,
 * ~/.ssh/known_hosts; the questions (a new host key, a password, the master password) are asked on the terminal.
 * "lemuri --ssh" with no name lists the servers.
 */
namespace Cli {
/** Whether the arguments ask for it. */
bool wanted(int argc, char *argv[]);
/** Runs it to the end of the session: the exit code (0 when the shell ends, 1 if it never connected). */
int ssh(int argc, char *argv[]);
}  // namespace Cli
