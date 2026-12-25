// From Omacut (https://github.com/omacom/omacut, src/filepicker.h),
// Copyright (c) 2026 David Heinemeier Hansson, MIT License (see LICENSE).
// Changed for Omaplot: one image export dialog, and a canceled signal.
#pragma once

#include <QObject>
#include <QUrl>

class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    virtual ~FilePicker() = default;

    // Asks where to save an image, as a .png or a .svg. suggestedUrl is the
    // local file to suggest: its suffix picks the format offered first, and its
    // folder is where the dialog opens (Pictures if it names none, or one that
    // is gone). A call is answered by one of the signals below, or by none
    // if a newer call replaces it or the portal dies, so never block on one.
    virtual void exportImage(const QUrl &suggestedUrl) = 0;

signals:
    // A local file whose name ends in .png or .svg, which says the format.
    void exportSelected(const QUrl &url);
    void canceled();
    void failed(const QString &message);
};
