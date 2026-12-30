#pragma once

#include <QByteArray>
#include <QString>

/// Text of an XML document in the encoding that its mark or its declaration names.
QString decodeXml(const QByteArray &content);

/// Reads an unattend file. Throws AppError when it cannot be read or is not XML.
QString readXmlFile(const QString &fileName);
