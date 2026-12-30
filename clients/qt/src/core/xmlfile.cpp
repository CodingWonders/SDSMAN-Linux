#include "xmlfile.h"

#include "error.h"
#include "localizer.h"

#include <QFile>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QXmlStreamReader>

using namespace Qt::StringLiterals;

QString decodeXml(const QByteArray &content)
{
    auto encoding = QStringConverter::encodingForData(content, '<');
    if (!encoding) {
        static const QRegularExpression declaration(u"^\\s*<\\?xml[^>]*encoding\\s*=\\s*[\"']([^\"']+)"_s);
        const QRegularExpressionMatch match = declaration.match(QString::fromLatin1(content.left(200)));
        if (match.hasMatch()) {
            QStringDecoder named(match.captured(1).toLatin1().constData());
            // UTF-16 without its marks cannot have been readable up to here.
            if (named.isValid() && !match.captured(1).startsWith("utf-16"_L1, Qt::CaseInsensitive))
                return named(content);
        }
    }
    QStringDecoder decoder(encoding.value_or(QStringConverter::Utf8));
    return decoder(content);
}

QString readXmlFile(const QString &fileName)
{
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly))
        throw AppError(fileName + ": "_L1 + file.errorString());
    const QString xml = decodeXml(file.readAll()).trimmed();
    QXmlStreamReader reader(xml);
    while (!reader.atEnd()) {
        // A DTD can make a small file grow without limit, and unattend files have none.
        if (reader.readNext() == QXmlStreamReader::DTD)
            reader.raiseError(u"DTD"_s);
    }
    if (reader.hasError())
        throw AppError(Loc("ImageAddWizard").f("UnattendNotValidXML.Message", u"%1 (%2:%3)"_s.arg(reader.errorString()).arg(reader.lineNumber()).arg(reader.columnNumber())));
    return xml;
}
