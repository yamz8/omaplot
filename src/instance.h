#pragma once

#include <QLocalServer>
#include <QStringList>

#include <functional>

class QLocalSocket;

// One window per session. A session is saved by the window that has it open, so
// two windows on one session file would overwrite each other's functions. The
// first process to claim a session owns it until it ends; the ones after it hand
// what they were asked to open to the owner, and draw nothing.
//
// Owning is a kernel lock on a file beside the session, which protects the file
// whoever opens it and is gone with the process however that ends. What is handed
// over goes through a socket in the runtime folder, named after the session.
class Instance {
public:
    // What a launch asks of the window that is already open.
    struct Request {
        QStringList expressions;
        // The launcher's leave to take the focus, or empty.
        QString activationToken;
    };

    enum Claim {
        Owner,       // The session is ours: open the window.
        HandedOver,  // The open window has taken the request.
        Unreachable, // Another process has the session, but can't be asked or replaced.
    };

    explicit Instance(const QString &sessionPath);
    // Gives the session up, so it must outlive whatever saves it.
    ~Instance();
    Instance(const Instance &) = delete;
    Instance &operator=(const Instance &) = delete;

    // Blocks until one or the other is settled, which takes milliseconds unless
    // the owner has stopped answering. That one is then ended and replaced.
    Claim claim(const Request &request);

    // As the owner, answers requests from the event loop, starting with those that
    // arrived since claim(). `handle` returns false to turn one away, because the
    // window is closing; whoever sent it then waits for the session instead.
    void serve(const std::function<bool(const Request &)> &handle);

    // How long an owner may be silent before it counts as hung.
    void setPatience(int milliseconds) { m_patience = milliseconds; }

    QString lockPath() const { return m_sessionPath + ".lock"; }
    QString socketPath() const;

private:
    enum Answer { Taken, NoAnswer, Hung };

    bool lock(bool *possible);
    void listen();
    Answer send(const QByteArray &message) const;
    void receive(QLocalSocket *socket);

    QString m_sessionPath;
    int m_patience = 10000;
    int m_lock = -1;
    QLocalServer m_server;
    std::function<bool(const Request &)> m_handle;
};
