#include "download.h"

#include "core/error.h"
#include "core/localizer.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>

using namespace Qt::StringLiterals;

namespace
{
constexpr int SilenceTimeout = 60000;

struct ReplyGuard {
    QNetworkReply *reply;
    ~ReplyGuard()
    {
        reply->disconnect();
        reply->abort();
        reply->deleteLater();
    }
};
}

Task<> downloadPublic(QString url, QString target, QString sha256, QString md5, std::function<void(int)> progress, CancelToken token)
{
    static constexpr Loc loc("DriverPackFiles");
    static constexpr Loc wizard("DriverPackWizard");
    static auto *network = new QNetworkAccessManager(QCoreApplication::instance());
    token.throwIfCancelled();
    const QUrl address(url);
    if (address.scheme() != "https"_L1)
        throw AppError(wizard.f("DownloadFailed.Message", url));
    QFile file(target);
    if (!file.open(QIODevice::WriteOnly))
        throw AppError(wizard.f("DownloadFailed.Message", file.errorString()));

    QNetworkRequest request(address);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(SilenceTimeout);
    // The size and the digest are those of the file as it is, so it must not come compressed.
    request.setRawHeader("Accept-Encoding", "identity");
    const ReplyGuard guard{network->get(request)};
    QNetworkReply *reply = guard.reply;

    QCryptographicHash sha256Hash(QCryptographicHash::Sha256);
    QCryptographicHash md5Hash(QCryptographicHash::Md5);
    qint64 received = 0;
    bool writeFailed = false;
    Completion<> finished;
    const auto read = [&] {
        const QByteArray data = reply->readAll();
        received += data.size();
        sha256Hash.addData(data);
        md5Hash.addData(data);
        if (!writeFailed && file.write(data) != data.size()) {
            writeFailed = true;
            reply->abort();
        }
    };
    QObject::connect(reply, &QNetworkReply::readyRead, reply, read);
    QObject::connect(reply, &QNetworkReply::downloadProgress, reply, [&progress](qint64 done, qint64 total) {
        if (total > 0 && progress)
            progress(int(done * 100 / total));
    });
    QObject::connect(reply, &QNetworkReply::finished, reply, [finished] { finished.complete(); });
    const auto registration = token.onCancel([reply] { reply->abort(); });
    co_await finished;

    token.throwIfCancelled();
    if (!writeFailed && reply->error() == QNetworkReply::NoError)
        read();
    file.close();
    QString problem;
    const QVariant expected = reply->header(QNetworkRequest::ContentLengthHeader);
    if (writeFailed || file.error() != QFileDevice::NoError)
        problem = wizard.f("DownloadFailed.Message", file.errorString());
    else if (reply->error() == QNetworkReply::OperationCanceledError || reply->error() == QNetworkReply::TimeoutError)
        problem = loc("NoAnswer.Message");
    else if (reply->error() != QNetworkReply::NoError)
        problem = wizard.f("DownloadFailed.Message", reply->errorString());
    else if (expected.isValid() && expected.toLongLong() != received)
        problem = loc("Incomplete.Message");
    else if ((!sha256.isEmpty() && !sameText(sha256, QString::fromLatin1(sha256Hash.result().toHex())))
             || (!md5.isEmpty() && !sameText(md5, QString::fromLatin1(md5Hash.result().toHex()))))
        problem = loc.f("WrongHash.Message", QFileInfo(target).fileName());
    if (!problem.isEmpty()) {
        file.remove();
        throw AppError(problem);
    }
}
