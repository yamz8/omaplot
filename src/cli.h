#pragma once

#include <QStringList>

#include <optional>

// The command line: omaplot check, eval, render, and so on, for scripts and
// agents. Everything it prints is English whatever the desktop's language, as
// Hype's is. `arguments` start with the program's name throughout.

// The functions to open the window with, or nothing when the arguments are for
// runCli(). Needs no application object, which is the point: QGuiApplication
// aborts without a display, so this has to be known before there is one.
std::optional<QStringList> windowExpressions(const QStringList &arguments);

// Runs a command and returns its exit code. Needs a QGuiApplication, on the
// offscreen platform if there may be no display.
int runCli(const QStringList &arguments);
