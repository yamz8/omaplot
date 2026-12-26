#pragma once

#include <QJsonObject>
#include <QString>

// What the app remembers between launches: one JSON file, whose contents are the
// window's business apart from a version number. The window decides when to save.
//
// Call load() before the first save(): it is what notices a file this build can't
// read and keeps it from being overwritten.
class Session {
public:
    static constexpr int kVersion = 1;

    explicit Session(const QString &path = defaultPath());

    // $XDG_STATE_HOME/omaplot/session.json, under ~/.local/state by default.
    static QString defaultPath();

    QString path() const { return m_path; }
    // Where load() puts a file it can't use.
    QString setAsidePath() const { return m_path + ".bad"; }

    // What was last saved, or an empty object when there is nothing usable.
    QJsonObject load();
    // For when what load() gave turns out to be damaged after all: keeps the file
    // beside the next one as well.
    void reject() { m_inTheWay = !setAside(); }
    // Replaces the file whole or, on failure, leaves it as it was and says why in
    // error, in the system's words rather than the app's language.
    bool save(const QJsonObject &state, QString *error = nullptr);

private:
    bool setAside(QString *error = nullptr);

    QString m_path;
    // The file at m_path is one we couldn't read and couldn't move either.
    bool m_inTheWay = false;
};
