#pragma once

#include <QStringList>

class Backend;
class QGuiApplication;
class QQmlEngine;
class Theme;
class Translator;

// Opens the window and runs until it closes. `expressions` are functions to
// start with, as given on the command line. Kept out of main.cpp so that file
// only decides between the window and the commands that need no display.
//
// Where a window already has the session open, hands it the expressions and
// returns at once instead.
int runWindow(QGuiApplication &app, const QStringList &expressions = {});

// Registers the app's own QML types and hands Main.qml what it works with. The
// window tests load the window through it too, so both get the same one.
void prepareEngine(QQmlEngine &engine, Translator &translator, Theme &theme, Backend &backend);
