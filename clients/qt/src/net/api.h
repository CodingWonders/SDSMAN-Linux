// The REST API of an SDS server. Rows stay the JSON objects the server sent; see core/json.h.
#pragma once

#include "restclient.h"

/// Calls for the server that is not old enough or new enough to know them give null instead of 404.
class Api : public QObject
{
    Q_OBJECT
public:
    explicit Api(RestClient *client, QObject *parent = nullptr)
        : QObject(parent)
        , m_client(client)
    {
    }
    RestClient &client() const { return *m_client; }

    /// Encodes one segment of a path.
    static QString seg(const QString &value);
    /// "?a=b&c=d" of the pairs that have a value.
    static QString query(std::initializer_list<QPair<const char *, QString>> pairs);

    Task<Json> getObject(QString path);
    Task<JsonList> getList(QString path);
    Task<Json> post(QString path, Json body = {});
    Task<Json> put(QString path, Json body);
    Task<QJsonValue> putArray(QString path, QJsonArray body);
    Task<Json> patch(QString path, Json body);
    Task<Json> remove(QString path);

    /// XML documents, such as the unattend files; empty when there is none.
    Task<QString> getXml(QString path);
    /// Saves an XML document, or removes it when the text is empty.
    Task<> setXml(QString path, QString xml);

    Task<Json> job(QString id) { return getObject("api/jobs/" + seg(id)); }
    Task<Json> upload(QString localFile, std::function<void(int)> progress, CancelToken token);
    Task<> deleteUpload(QString uploadId);
    Task<> downloadJobFile(QString jobId, QString target, std::function<void(int)> progress, CancelToken token);

    /// Null when the server is too old for the WDS migration.
    Task<Json> wdsStatus();
    /// Calls that make the server read all of WDS.
    Task<Json> slowRequest(QByteArray method, QString path);

private:
    RestClient *m_client;
};
