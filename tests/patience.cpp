// Compiled into every test. Waiting for something ends as soon as it happens, so
// the limit only says how long a failure takes. Qt's five seconds can pass on a
// busy machine before a window or another process has even started.

#include <QTest>

#include <chrono>

#if QT_VERSION >= QT_VERSION_CHECK(6, 11, 0)
namespace {
[[maybe_unused]] const bool patient = [] {
    QTest::defaultTryTimeout = std::chrono::seconds(30);
    return true;
}();
} // namespace
#endif
