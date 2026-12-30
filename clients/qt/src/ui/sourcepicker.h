#pragma once

#include "core/task.h"
#include "net/api.h"

#include <QWidget>

class QLabel;
class QLineEdit;

/// Where an import reads from: a path on the server, or an upload. One of them is empty.
struct Source {
    QString sourcePath;
    QString uploadId;
};

/// Asks for a path on the server or for a file on this computer, which is uploaded.
class SourcePicker : public QWidget
{
    Q_OBJECT
public:
    SourcePicker(Api &api, const QString &filter, const QString &serverPlaceholder, QWidget *parent = nullptr);

    void setServerCaption(const QString &text);
    void setLocalCaption(const QString &text);
    void setServerPathAllowed(bool allowed);
    QString localFile() const;
    void setLocalFile(const QString &file);
    QString serverPath() const;
    /// Uploads the local file unless it has been uploaded before.
    Task<Source> resolve();

Q_SIGNALS:
    void changed();

private:
    Api &m_api;
    QString m_filter;
    QLabel *m_serverLabel;
    QLabel *m_localLabel;
    QLineEdit *m_serverPath;
    QLineEdit *m_localFile;
    QLabel *m_status;
    QString m_uploadedFile;
    QString m_uploadId;
};
