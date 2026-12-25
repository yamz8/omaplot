// omaplot — graphs math functions.

#include <QGuiApplication>

#include "app.h"

int main(int argc, char *argv[]) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("omaplot");
    app.setApplicationVersion("0.1.0");

    return runWindow(app);
}
