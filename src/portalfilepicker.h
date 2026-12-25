// From Omacut (https://github.com/omacom/omacut, src/portalfilepicker.h),
// Copyright (c) 2026 David Heinemeier Hansson, MIT License (see LICENSE).
// Changed for Omaplot: one image export dialog.
#pragma once

#include <QVariantMap>

#include "filepicker.h"

class QDBusPendingCallWatcher;

class PortalFilePicker : public FilePicker {
    Q_OBJECT

public:
    explicit PortalFilePicker(QObject *parent = nullptr);
    ~PortalFilePicker() override;

    void exportImage(const QUrl &suggestedUrl) override;

private slots:
    void handleResponse(uint response, const QVariantMap &results);

private:
    enum class Action {
        None,
        Export
    };

    void requestFile(const QString &method, const QString &title,
                     QVariantMap options, Action action);
    bool connectToRequestPath(const QString &path);
    void clearPending();
    // The file to write for the dialog's answer, or empty if that is a file
    // the dialog never asked about overwriting.
    QString exportPath(const QString &chosen, const QString &filterSuffix) const;
    // Best-effort Close of the pending portal request, if there is one.
    void closePendingRequest();

    QString m_pendingPath;
    Action m_pendingAction = Action::None;
    // The format the dialog opened with: "png" or "svg".
    QString m_suggestedSuffix;
    // Bumped per request, so a late reply for a replaced request is ignored.
    int m_pendingGeneration = 0;
    QDBusPendingCallWatcher *m_pendingWatcher = nullptr;
};
