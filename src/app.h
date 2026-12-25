#pragma once

#include <QStringList>

class QGuiApplication;

// Opens the window and runs until it closes. `expressions` are functions to
// start with, as given on the command line. Kept out of main.cpp so that file
// only decides between the window and the commands that need no display.
int runWindow(QGuiApplication &app, const QStringList &expressions = {});
