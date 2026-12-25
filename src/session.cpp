#include "session.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>

#include <filesystem>
#include <system_error>

Session::Session(const QString &path) : m_path(path) {}

QString Session::defaultPath() {
    // The generic location with the name spelled out, because StateLocation
    // follows the application's name, which is something else in the tests.
    return QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + "/omaplot/session.json";
}

QJsonObject Session::load() {
    m_inTheWay = false;
    if (!QFileInfo::exists(m_path))
        return {};

    QFile file(m_path);
    if (file.open(QIODevice::ReadOnly)) {
        QJsonObject state = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        // Every file we write has a version, so one without is damaged or not
        // ours, the same as one that doesn't parse.
        const int version = state.take("version").toInt();
        if (version >= 1 && version <= kVersion)
            return state;
    }

    // The app saves on its own, so starting empty over this file would destroy it
    // within moments, without a question. It may be a list of functions one typo
    // away from readable, or the work of a newer Omaplot that this build would
    // only garble, so it is kept beside the new one for the user to recover.
    m_inTheWay = !setAside();
    return {};
}

bool Session::save(const QJsonObject &state, QString *error) {
    if (m_inTheWay && !setAside(error))
        return false;
    m_inTheWay = false;

    // Should this fail, so does opening the file, with a reason to report.
    QDir().mkpath(QFileInfo(m_path).path());

    QJsonObject stamped = state;
    stamped["version"] = kVersion;
    const QByteArray bytes = QJsonDocument(stamped).toJson();

    QSaveFile file(m_path);
    // Without a temporary file to write to, fail rather than truncate the old
    // session and hope the new one fits.
    file.setDirectWriteFallback(false);
    if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit())
        return true;
    if (error)
        *error = file.errorString();
    return false;
}

bool Session::setAside(QString *error) {
    // QFile::rename() won't replace an older .bad, and deleting that first could
    // lose both. This replaces it in one step.
    std::error_code code;
    std::filesystem::rename(QFile::encodeName(m_path).toStdString(), QFile::encodeName(setAsidePath()).toStdString(), code);
    // Someone else having moved the file is as good as having done it.
    if (!code || code == std::errc::no_such_file_or_directory)
        return true;
    if (error)
        *error = QString::fromStdString(code.message());
    return false;
}
