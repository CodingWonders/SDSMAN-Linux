// HTTP/1.1 client for the SDS server.
//
// QNetworkAccessManager cannot do what the server needs: NTLM signs in the connection and not the
// request, so the program has to know which connection a request goes over, and NTLM inside
// "Negotiate" with a given account is something Qt only does on Windows. The transport is QSslSocket,
// so TLS is verified by Qt as usual.
#pragma once

#include "core/error.h"
#include "core/task.h"
#include "endpoint.h"

#include <QElapsedTimer>
#include <QHash>
#include <QIODevice>
#include <QSet>
#include <QSslSocket>

/// Certificates the user has accepted, by the SHA-256 digest of the exact certificate.
class CertificateTrust
{
public:
    explicit CertificateTrust(const QStringList &thumbprints = {})
        : m_thumbprints(thumbprints.begin(), thumbprints.end())
    {
    }
    static QString thumbprint(const QSslCertificate &certificate);
    bool isTrusted(const QSslCertificate &certificate) const;
    void trust(const QSslCertificate &certificate) { m_thumbprints.insert(thumbprint(certificate)); }
    QStringList toList() const { return m_thumbprints.values(); }

private:
    QSet<QString> m_thumbprints;
};

struct HttpRequest {
    QByteArray method = "GET";
    QString path; ///< encoded, without the first slash
    QByteArray body;
    QByteArray contentType;
    QIODevice *upload = nullptr; ///< body instead of `body`
    QIODevice *download = nullptr; ///< where the body of a successful answer goes
    int timeout = 30000; ///< milliseconds for the whole request; 0 for no limit
    std::function<void(int)> progress; ///< percent of the upload or download
    CancelToken token;
    QList<QPair<QByteArray, QByteArray>> headers;
};

struct HttpResponse {
    int status = 0;
    QByteArray reason;
    QList<QPair<QByteArray, QByteArray>> headers; ///< names in lower case
    QByteArray body;

    QByteArray header(const QByteArray &name) const;
    bool isSuccess() const { return status >= 200 && status < 300; }
};

/// One connection to the server; handles one request at a time.
class HttpConnection : public QObject
{
    Q_OBJECT
public:
    HttpConnection(const Endpoint &endpoint, std::shared_ptr<CertificateTrust> trust);
    ~HttpConnection() override;

    /// Drops the request and the connection; the devices of the request are not used any more.
    void cancel();

    /// The connection can take another request.
    bool isReusable() const;
    bool wasUsed() const { return m_used; }
    qint64 idleMilliseconds() const { return m_idle.isValid() ? m_idle.elapsed() : 0; }

    /// NTLM has signed this connection in.
    bool isAuthenticated = false;

    Completion<HttpResponse> send(const HttpRequest &request);

    /// The last request failed because the server had already closed this kept connection.
    bool wasStale() const { return m_stale; }

private:
    enum class State { Idle, Headers, Length, ChunkSize, ChunkData, ChunkEnd, Trailers, UntilClose };

    void start();
    void writeRequest();
    void pumpUpload();
    void read();
    bool readHeaders();
    void deliver(const QByteArray &data);
    void finish();
    void fail(const QString &reason);
    void failWith(const std::exception_ptr &error);
    void checkCertificate(const QList<QSslError> &errors);
    void reportProgress(qint64 done, qint64 total);

    Endpoint m_endpoint;
    std::shared_ptr<CertificateTrust> m_trust;
    QSslSocket m_socket;
    QTimer m_timeout;
    QElapsedTimer m_idle;
    HttpRequest m_request;
    HttpResponse m_response;
    Completion<HttpResponse> m_completion;
    State m_state = State::Idle;
    qint64 m_remaining = 0;
    qint64 m_received = 0;
    qint64 m_total = 0;
    qint64 m_uploadSize = 0;
    qint64 m_uploaded = 0;
    int m_percent = -1;
    bool m_used = false;
    bool m_gotData = false;
    bool m_stale = false;
    bool m_keepAlive = true;
};
