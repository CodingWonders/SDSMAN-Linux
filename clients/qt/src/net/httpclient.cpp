#include "httpclient.h"

#include "core/localizer.h"

#include <QCryptographicHash>
#include <QSslConfiguration>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("SdsRestClient");
constexpr qint64 ChunkSize = 256 * 1024;
constexpr qsizetype MaxHeaderSize = 256 * 1024;
}

QString CertificateTrust::thumbprint(const QSslCertificate &certificate)
{
    return QString::fromLatin1(certificate.digest(QCryptographicHash::Sha256).toHex()).toUpper();
}

bool CertificateTrust::isTrusted(const QSslCertificate &certificate) const
{
    return !certificate.isNull() && m_thumbprints.contains(thumbprint(certificate));
}

QByteArray HttpResponse::header(const QByteArray &name) const
{
    for (const auto &[key, value] : headers) {
        if (key == name)
            return value;
    }
    return {};
}

HttpConnection::HttpConnection(const Endpoint &endpoint, std::shared_ptr<CertificateTrust> trust)
    : m_endpoint(endpoint)
    , m_trust(std::move(trust))
{
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        failWith(std::make_exception_ptr(ApiError(0, loc.f("ServerDidNotAnswerTime.Message", m_endpoint.host))));
    });
    connect(&m_socket, &QSslSocket::sslErrors, this, &HttpConnection::checkCertificate);
    connect(&m_socket, &QSslSocket::readyRead, this, &HttpConnection::read);
    connect(&m_socket, &QSslSocket::bytesWritten, this, &HttpConnection::pumpUpload);
    connect(&m_socket, &QSslSocket::encryptedBytesWritten, this, &HttpConnection::pumpUpload);
    if (m_endpoint.https)
        connect(&m_socket, &QSslSocket::encrypted, this, &HttpConnection::writeRequest);
    else
        connect(&m_socket, &QSslSocket::connected, this, &HttpConnection::writeRequest);
    connect(&m_socket, &QSslSocket::errorOccurred, this, [this] {
        if (m_state == State::Idle)
            return;
        const QString reason = m_socket.errorString();
        read();
        if (m_state == State::UntilClose)
            finish();
        else if (m_state != State::Idle)
            fail(reason);
    });
}

HttpConnection::~HttpConnection()
{
    cancel();
    m_completion.fail(std::make_exception_ptr(Cancelled()));
}

void HttpConnection::cancel()
{
    m_state = State::Idle;
    m_keepAlive = false;
    m_timeout.stop();
    m_request = {};
    m_socket.abort();
}

bool HttpConnection::isReusable() const
{
    return m_state == State::Idle && m_keepAlive && m_socket.state() == QAbstractSocket::ConnectedState;
}

void HttpConnection::checkCertificate(const QList<QSslError> &errors)
{
    const QSslCertificate certificate = m_socket.peerCertificate();
    if (m_trust->isTrusted(certificate)) {
        // The user has accepted exactly this certificate, so these errors are known. Nothing else is
        // ignored: any other certificate comes back here and fails.
        m_socket.ignoreSslErrors(errors);
        return;
    }
    failWith(std::make_exception_ptr(UntrustedCertificateError(Loc("SdsUntrustedCertificateException")("ServersCertificateNotTrustedComputer.Message"), certificate, errors)));
}

Completion<HttpResponse> HttpConnection::send(const HttpRequest &request)
{
    m_request = request;
    m_response = {};
    m_completion = Completion<HttpResponse>();
    m_completion.onAbandoned([self = QPointer(this)] {
        if (self)
            self->cancel();
    });
    m_state = State::Headers;
    m_received = 0;
    m_uploaded = 0;
    m_uploadSize = m_request.upload ? m_request.upload->size() : 0;
    m_percent = -1;
    m_gotData = false;
    m_stale = false;
    if (m_request.timeout > 0)
        m_timeout.start(m_request.timeout);
    start();
    return m_completion;
}

void HttpConnection::start()
{
    if (m_socket.state() == QAbstractSocket::ConnectedState) {
        writeRequest();
        return;
    }
    m_used = false;
    if (m_endpoint.https)
        m_socket.connectToHostEncrypted(m_endpoint.host, m_endpoint.port);
    else
        m_socket.connectToHost(m_endpoint.host, m_endpoint.port);
}

void HttpConnection::writeRequest()
{
    if (m_state == State::Idle)
        return;
    QByteArray head = m_request.method + " /" + m_request.path.toLatin1() + " HTTP/1.1\r\n";
    head += "Host: " + m_endpoint.urlHost().toLatin1() + ':' + QByteArray::number(m_endpoint.port) + "\r\n";
    head += "User-Agent: SdsManager/" APP_VERSION "\r\n";
    head += "Accept: application/json, application/problem+json, */*\r\n";
    head += "X-SDS-Request: 1\r\n";
    for (const auto &[name, value] : std::as_const(m_request.headers))
        head += name + ": " + value + "\r\n";
    const qint64 length = m_request.upload ? m_uploadSize : m_request.body.size();
    if (!m_request.contentType.isEmpty())
        head += "Content-Type: " + m_request.contentType + "\r\n";
    if (length > 0 || m_request.method != "GET")
        head += "Content-Length: " + QByteArray::number(length) + "\r\n";
    head += "\r\n";
    m_socket.write(head + (m_request.upload ? QByteArray() : m_request.body));
    pumpUpload();
}

void HttpConnection::pumpUpload()
{
    if (m_state == State::Idle || !m_request.upload)
        return;
    while (m_uploaded < m_uploadSize && m_socket.bytesToWrite() + m_socket.encryptedBytesToWrite() < 2 * ChunkSize) {
        const QByteArray chunk = m_request.upload->read(std::min(ChunkSize, m_uploadSize - m_uploaded));
        if (chunk.isEmpty()) {
            failWith(std::make_exception_ptr(AppError(m_request.upload->errorString())));
            return;
        }
        m_uploaded += chunk.size();
        m_socket.write(chunk);
    }
    reportProgress(m_uploaded - m_socket.bytesToWrite(), m_uploadSize);
}

void HttpConnection::reportProgress(qint64 done, qint64 total)
{
    if (!m_request.progress || total <= 0)
        return;
    const int percent = int(std::clamp<qint64>(done * 100 / total, 0, 100));
    if (percent != std::exchange(m_percent, percent))
        m_request.progress(percent);
}

void HttpConnection::read()
{
    for (;;) {
        switch (m_state) {
        case State::Idle:
            // Bytes nobody asked for: this connection cannot be trusted to be in step any more.
            if (m_socket.bytesAvailable() > 0) {
                m_keepAlive = false;
                m_socket.abort();
            }
            return;
        case State::Headers:
            if (!m_socket.canReadLine()) {
                if (m_socket.bytesAvailable() > MaxHeaderSize)
                    fail(u"HTTP"_s);
                return;
            }
            if (!readHeaders())
                return;
            break;
        case State::Length:
        case State::ChunkData: {
            const QByteArray data = m_socket.read(std::min<qint64>(m_remaining, ChunkSize));
            if (data.isEmpty())
                return;
            m_remaining -= data.size();
            deliver(data);
            if (m_state == State::Idle)
                return;
            if (m_remaining == 0) {
                if (m_state == State::Length) {
                    finish();
                    return;
                }
                m_state = State::ChunkEnd;
            }
            break;
        }
        case State::ChunkEnd:
            if (!m_socket.canReadLine())
                return;
            m_socket.readLine();
            m_state = State::ChunkSize;
            break;
        case State::ChunkSize: {
            if (!m_socket.canReadLine())
                return;
            bool valid = false;
            m_remaining = m_socket.readLine().split(';').first().trimmed().toLongLong(&valid, 16);
            if (!valid || m_remaining < 0) {
                fail(u"HTTP"_s);
                return;
            }
            m_state = m_remaining == 0 ? State::Trailers : State::ChunkData;
            break;
        }
        case State::Trailers:
            if (!m_socket.canReadLine())
                return;
            if (m_socket.readLine().trimmed().isEmpty()) {
                finish();
                return;
            }
            break;
        case State::UntilClose: {
            const QByteArray data = m_socket.readAll();
            if (data.isEmpty())
                return;
            deliver(data);
            break;
        }
        }
    }
}

/// Reads one line of the head; false when the request has ended.
bool HttpConnection::readHeaders()
{
    const QByteArray line = m_socket.readLine().trimmed();
    m_gotData = true;
    if (m_response.status == 0) {
        const QList<QByteArray> parts = line.split(' ');
        m_response.status = parts.value(1).toInt();
        if (!line.startsWith("HTTP/1.") || m_response.status < 100) {
            fail(u"HTTP"_s);
            return false;
        }
        m_response.reason = parts.mid(2).join(' ');
        m_keepAlive = line.startsWith("HTTP/1.1");
        return true;
    }
    if (!line.isEmpty()) {
        const qsizetype colon = line.indexOf(':');
        if (colon > 0)
            m_response.headers.append({line.first(colon).trimmed().toLower(), line.sliced(colon + 1).trimmed()});
        return true;
    }

    if (m_response.status < 200) {
        m_response = {};
        return true;
    }
    if (m_response.header("connection").toLower().contains("close"))
        m_keepAlive = false;
    if (m_response.status == 204 || m_response.status == 304) {
        finish();
        return false;
    }
    if (m_response.header("transfer-encoding").toLower().contains("chunked")) {
        m_total = 0;
        m_state = State::ChunkSize;
        return true;
    }
    const QByteArray length = m_response.header("content-length");
    if (length.isEmpty()) {
        m_keepAlive = false;
        m_total = 0;
        m_state = State::UntilClose;
        return true;
    }
    m_total = m_remaining = length.toLongLong();
    if (m_remaining <= 0) {
        finish();
        return false;
    }
    m_state = State::Length;
    return true;
}

void HttpConnection::deliver(const QByteArray &data)
{
    m_received += data.size();
    if (!m_request.download || !m_response.isSuccess()) {
        m_response.body += data;
        return;
    }
    if (m_request.download->write(data) != data.size()) {
        failWith(std::make_exception_ptr(AppError(m_request.download->errorString())));
        return;
    }
    reportProgress(m_received, m_total);
}

void HttpConnection::finish()
{
    // The server may answer before it has read the whole upload; the rest must not follow.
    if (m_request.upload && m_uploaded < m_uploadSize)
        m_keepAlive = false;
    m_state = State::Idle;
    m_used = true;
    m_timeout.stop();
    m_idle.start();
    m_request = {};
    if (!m_keepAlive)
        m_socket.disconnectFromHost();
    m_completion.complete(std::exchange(m_response, {}));
}

void HttpConnection::fail(const QString &reason)
{
    m_stale = m_used && !m_gotData;
    failWith(std::make_exception_ptr(ApiError(0, loc.f("CouldNotConnect.Label", m_endpoint.url(), reason))));
}

void HttpConnection::failWith(const std::exception_ptr &error)
{
    m_state = State::Idle;
    m_keepAlive = false;
    m_timeout.stop();
    m_request = {};
    m_completion.fail(error);
    m_socket.abort();
}
