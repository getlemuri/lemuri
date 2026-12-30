#pragma once

#include <QString>

/**
 * What the tests put in place of the real thing through the environment: GitHub, the release keys and apt for the
 * updater (LEMURI_UPDATE_API, _SIGNERS, _INSTALL), lower download limits (LEMURI_TRANSFER_ASK_FILES, _MAX_ENTRIES),
 * a shorter wait before the notification of the updates (LEMURI_ALERTS_GATHER_MS).
 * Only the tests' backend (lemuri-core-testing, built with LEMURI_TEST_HOOKS) reads them: lemuri-core, and so every
 * package, links the other TestHooks.cpp, where they are always empty, whatever the environment says.
 */
namespace TestHooks {
/** The variable's value in the tests' backend; empty otherwise. */
QString text(const char *name);
/** Its value as a positive number in the tests' backend, if it is one; `otherwise` in every other case. */
qint64 number(const char *name, qint64 otherwise);
}  // namespace TestHooks
