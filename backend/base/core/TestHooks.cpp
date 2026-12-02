#include "base/core/TestHooks.h"

// Compiled twice: into lemuri-backend (the app's and the packages' backend) without LEMURI_TEST_HOOKS, into
// lemuri-backend-testing with it (CMakeLists.txt). The rest of the backend is the same in both.

QString TestHooks::text(const char *name) {
#if defined(LEMURI_TEST_HOOKS)
    return qEnvironmentVariable(name);
#else
    Q_UNUSED(name);
    return QString();
#endif
}

qint64 TestHooks::number(const char *name, qint64 otherwise) {
    bool ok = false;
    qint64 n = text(name).toLongLong(&ok);
    return ok && n > 0 ? n : otherwise;
}
