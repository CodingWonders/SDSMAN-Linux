#include "api.h"

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QUrl>

using namespace Qt::StringLiterals;

QString Api::seg(const QString &value)
{
    return QString::fromLatin1(QUrl::toPercentEncoding(value));
}

QString Api::query(std::initializer_list<QPair<const char *, QString>> pairs)
{
    QStringList parts;
    for (const auto &[name, value] : pairs) {
        if (!value.isEmpty())
            parts << QLatin1String(name) + u'=' + seg(value);
    }
    return parts.isEmpty() ? QString() : u'?' + parts.join(u'&');
}

Task<Json> Api::getObject(QString path)
{
    const QJsonValue value = co_await m_client->get(path);
    co_return value.toObject();
}

Task<JsonList> Api::getList(QString path)
{
    const QJsonValue value = co_await m_client->get(path);
    co_return toList(value);
}

Task<Json> Api::post(QString path, Json body)
{
    const QJsonValue content = body.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(body);
    const QJsonValue value = co_await m_client->post(path, content);
    co_return value.toObject();
}

Task<Json> Api::put(QString path, Json body)
{
    const QJsonValue value = co_await m_client->put(path, body);
    co_return value.toObject();
}

Task<QJsonValue> Api::putArray(QString path, QJsonArray body)
{
    return m_client->put(path, body);
}

Task<Json> Api::patch(QString path, Json body)
{
    const QJsonValue value = co_await m_client->patch(path, body);
    co_return value.toObject();
}

Task<Json> Api::remove(QString path)
{
    const QJsonValue value = co_await m_client->remove(path);
    co_return value.toObject();
}

Task<QString> Api::getXml(QString path)
{
    try {
        const QJsonValue value = co_await m_client->get(path);
        co_return value.toString();
    } catch (const ApiError &e) {
        if (e.status() != 404)
            throw;
    }
    co_return QString();
}

Task<> Api::setXml(QString path, QString xml)
{
    if (!xml.trimmed().isEmpty()) {
        co_await m_client->put(path, xml.trimmed());
        co_return;
    }
    try {
        co_await m_client->remove(path);
    } catch (const ApiError &e) {
        if (e.status() != 404)
            throw;
    }
}

Task<Json> Api::upload(QString localFile, std::function<void(int)> progress, CancelToken token)
{
    QFile file(localFile);
    if (!file.open(QIODevice::ReadOnly))
        throw AppError(localFile + ": "_L1 + file.errorString());
    // An expired session or a missing role must not show up only after gigabytes have been sent.
    co_await m_client->get(u"api/auth/me"_s);

    HttpRequest request;
    request.method = "POST";
    request.path = u"api/uploads"_s + query({{"fileName", QFileInfo(localFile).fileName()}});
    request.contentType = "application/octet-stream";
    request.upload = &file;
    request.timeout = 0;
    request.progress = std::move(progress);
    request.token = std::move(token);
    const HttpResponse response = co_await m_client->send(std::move(request));
    co_return QJsonDocument::fromJson(response.body).object();
}

Task<> Api::deleteUpload(QString uploadId)
{
    try {
        co_await m_client->remove("api/uploads/"_L1 + seg(uploadId));
    } catch (const ApiError &e) {
        if (e.status() != 404)
            throw;
    }
}

Task<> Api::downloadJobFile(QString jobId, QString target, std::function<void(int)> progress, CancelToken token)
{
    // Only a complete download replaces the file.
    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly))
        throw AppError(target + ": "_L1 + file.errorString());
    HttpRequest request;
    request.path = "api/jobs/"_L1 + seg(jobId) + "/file"_L1;
    request.download = &file;
    request.timeout = 0;
    request.progress = std::move(progress);
    request.token = std::move(token);
    co_await m_client->send(std::move(request));
    if (!file.commit())
        throw AppError(target + ": "_L1 + file.errorString());
}

Task<Json> Api::wdsStatus()
{
    try {
        co_return co_await getObject(u"api/server/wds"_s);
    } catch (const ApiError &e) {
        if (e.status() != 404)
            throw;
    }
    co_return Json();
}

Task<Json> Api::slowRequest(QByteArray method, QString path)
{
    const QJsonValue value = co_await m_client->request(method, path, QJsonValue::Undefined, 5 * 60000, {});
    co_return value.toObject();
}
