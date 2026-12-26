#include "instance.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QThread>

#include <cerrno>
#include <csignal>

#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/pidfd.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

// A request is one line of JSON, which has no line breaks of its own, and this
// is the reply to one that was taken.
const QByteArray kTaken = "ok\n";

// Ends the process at the other end of a socket. The kernel names it, by a handle
// rather than a number, so this can't reach a process that has since been given
// the same number.
bool endPeer(const QLocalSocket &socket) {
#ifdef SO_PEERPIDFD
    int process = -1;
    socklen_t size = sizeof process;
    if (getsockopt(int(socket.socketDescriptor()), SOL_SOCKET, SO_PEERPIDFD, &process, &size) != 0)
        return false;
    // Not SIGTERM, which a stopped process doesn't get until it continues.
    const bool ended = pidfd_send_signal(process, SIGKILL, nullptr, 0) == 0;
    if (ended) {
        pollfd exit{process, POLLIN, 0};
        poll(&exit, 1, 2000);
    }
    close(process);
    return ended;
#else
    Q_UNUSED(socket);
    return false;
#endif
}

} // namespace

Instance::Instance(const QString &sessionPath) : m_sessionPath(sessionPath) {
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
}

Instance::~Instance() {
    // In this order: closing the server deletes its socket, which after the lock
    // is gone could be the next owner's.
    m_server.close();
    if (m_lock >= 0)
        close(m_lock);
}

QString Instance::socketPath() const {
    // The folder's real path, so that a session reached through a link is the same
    // one here as it is to the lock. Hashed because a socket's path is limited to
    // about a hundred characters.
    const QFileInfo session(m_sessionPath);
    const QString folder = QFileInfo(session.absolutePath()).canonicalFilePath();
    const QByteArray name = ((folder.isEmpty() ? session.absolutePath() : folder) + '/' + session.fileName()).toUtf8();
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/omaplot-"
        + QCryptographicHash::hash(name, QCryptographicHash::Sha256).toHex().left(16) + ".sock";
}

Instance::Claim Instance::claim(const Request &request) {
    QDir().mkpath(QFileInfo(m_sessionPath).path());
    const QByteArray message = QJsonDocument(QJsonObject{
        {"expressions", QJsonArray::fromStringList(request.expressions)},
        {"activationToken", request.activationToken},
    }).toJson(QJsonDocument::Compact) + '\n';

    // The owner may be between taking the lock and listening, or between closing
    // its window and letting go, so neither being locked out nor being unheard is
    // final. Three times the patience leaves room for a hung owner and for the
    // launch that replaces it.
    const QDeadlineTimer giveUp(3 * m_patience);
    while (true) {
        bool possible = true;
        if (lock(&possible)) {
            listen();
            return Owner;
        }
        const Answer answer = send(message);
        if (answer == Taken)
            return HandedOver;
        // Where there can be no lock, the folder can't be written or its file
        // system has no locks. The first loses nothing, since no window can save
        // there and each says so; the second is no reason to refuse to open.
        if (!possible)
            return Owner;
        // Having ended a hung owner, however long that took, its place is free.
        if (answer != Hung && giveUp.hasExpired())
            return Unreachable;
        if (answer == NoAnswer)
            QThread::msleep(20);
    }
}

// The file stays when the lock is let go. Deleting it would let one process lock
// the deleted file while another locks a new one in its place.
bool Instance::lock(bool *possible) {
    if (m_lock < 0)
        // Closed on exec, or a program we start would keep the session after us.
        m_lock = open(QFile::encodeName(lockPath()).constData(), O_RDONLY | O_CREAT | O_CLOEXEC, 0600);
    if (m_lock >= 0 && flock(m_lock, LOCK_EX | LOCK_NB) == 0)
        return true;
    *possible = m_lock >= 0 && (errno == EWOULDBLOCK || errno == EINTR);
    return false;
}

void Instance::listen() {
    // Only the owner gets here, so a socket already there is a crashed one's.
    QLocalServer::removeServer(socketPath());
    if (!m_server.listen(socketPath()))
        qWarning("Can't listen for other launches: %s", qPrintable(m_server.errorString()));
}

Instance::Answer Instance::send(const QByteArray &message) const {
    const QDeadlineTimer patience(m_patience);
    QLocalSocket socket;
    socket.connectToServer(socketPath());
    if (!socket.waitForConnected(m_patience))
        return NoAnswer;
    socket.write(message);
    while (!socket.canReadLine()) {
        if (patience.hasExpired())
            // It took the connection only in the sense that the kernel did. What it
            // had to save it saved within half a second of the last change, so
            // ending it costs the user a frozen window. Leaving it would cost them
            // the app, or a second window over the same session.
            return endPeer(socket) ? Hung : NoAnswer;
        // Sends what is left of the message as well.
        if (!socket.waitForReadyRead(int(patience.remainingTime())) && socket.state() != QLocalSocket::ConnectedState)
            return NoAnswer;
    }
    return socket.readLine() == kTaken ? Taken : NoAnswer;
}

void Instance::serve(const std::function<bool(const Request &)> &handle) {
    m_handle = handle;
    const auto accept = [this] {
        while (QLocalSocket *socket = m_server.nextPendingConnection()) {
            QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QLocalSocket::readyRead, &m_server, [this, socket] { receive(socket); });
            receive(socket);
        }
    };
    QObject::connect(&m_server, &QLocalServer::newConnection, &m_server, accept);
    accept();
}

void Instance::receive(QLocalSocket *socket) {
    if (!socket->canReadLine())
        return;
    const QJsonObject message = QJsonDocument::fromJson(socket->readLine()).object();
    Request request;
    for (const QJsonValue &expression : message["expressions"].toArray())
        request.expressions << expression.toString();
    request.activationToken = message["activationToken"].toString();
    if (m_handle(request))
        socket->write(kTaken);
    socket->disconnectFromServer();
}
