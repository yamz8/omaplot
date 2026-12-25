// omaplot — graphs math functions.

#include <QGuiApplication>

#include "app.h"
#include "cli.h"

int main(int argc, char *argv[]) {
    // Read here rather than from the application, which takes out the ones it
    // knows, and what it knows isn't what an expression may start with.
    QStringList arguments;
    for (int i = 0; i < argc; ++i)
        arguments << QString::fromLocal8Bit(argv[i]);
    argc = 1;

    const auto expressions = windowExpressions(arguments);
    if (!expressions) {
        // Commands draw no window, so they must not need a display, even where
        // the desktop exports QT_QPA_PLATFORM=wayland, nor load its platform
        // theme, which may want one.
        qputenv("QT_QPA_PLATFORM", "offscreen");
        qputenv("QT_QPA_PLATFORMTHEME", "generic");
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName("omaplot");
    app.setApplicationVersion("0.1.0");

    return expressions ? runWindow(app, *expressions) : runCli(arguments);
}
