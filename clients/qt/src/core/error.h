#pragma once

#include "json.h"

#include <QSslCertificate>
#include <QSslError>

#include <exception>

/// An error with a message for the user.
class AppError : public std::exception
{
public:
    explicit AppError(const QString &message)
        : m_message(message)
        , m_utf8(message.toUtf8())
    {
    }
    const char *what() const noexcept override { return m_utf8.constData(); }
    QString message() const { return m_message; }

private:
    QString m_message;
    QByteArray m_utf8;
};

/// A call of the SDS API that failed. Status 0: there was no answer at all.
class ApiError : public AppError
{
public:
    ApiError(int status, const QString &message, const Json &problem = {})
        : AppError(message)
        , m_status(status)
        , m_problem(problem)
    {
    }
    int status() const { return m_status; }
    Json problem() const { return m_problem; }
    bool isConnectionFailure() const { return m_status == 0; }

private:
    int m_status;
    Json m_problem;
};

/// The server has a certificate that this computer does not trust and the user has not accepted.
class UntrustedCertificateError : public ApiError
{
public:
    UntrustedCertificateError(const QString &message, const QSslCertificate &certificate, const QList<QSslError> &errors)
        : ApiError(0, message)
        , m_certificate(certificate)
        , m_errors(errors)
    {
    }
    QSslCertificate certificate() const { return m_certificate; }
    QList<QSslError> errors() const { return m_errors; }

private:
    QSslCertificate m_certificate;
    QList<QSslError> m_errors;
};

/// What to tell the user about a caught error, with the messages per field of a rejected request.
QString describeError(const std::exception &error);
