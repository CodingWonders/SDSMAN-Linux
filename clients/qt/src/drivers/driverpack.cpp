#include "driverpack.h"

#include "core/error.h"
#include "core/localizer.h"
#include "core/task.h"

#include <QDir>
#include <QDirIterator>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtEndian>

#include <algorithm>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("DriverPackFiles");

// ---------------------------------------------------------------- XML

struct XmlNode {
    QString name;
    QXmlStreamAttributes attributes;
    QString text;
    QList<XmlNode> children;

    QList<const XmlNode *> path(std::initializer_list<QLatin1StringView> names) const
    {
        QList<const XmlNode *> now{this};
        for (const QLatin1StringView wanted : names) {
            QList<const XmlNode *> next;
            for (const XmlNode *node : std::as_const(now)) {
                for (const XmlNode &child : node->children) {
                    if (child.name == wanted)
                        next << &child;
                }
            }
            now = next;
        }
        return now;
    }
    void descendants(QLatin1StringView wanted, QList<const XmlNode *> &found) const
    {
        for (const XmlNode &child : children) {
            if (child.name == wanted)
                found << &child;
            child.descendants(wanted, found);
        }
    }
    QString child(QLatin1StringView wanted) const
    {
        const auto found = path({wanted});
        return found.isEmpty() ? QString() : found.first()->text;
    }
    QString attribute(QLatin1StringView wanted) const { return attributes.value(wanted).trimmed().toString(); }
};

XmlNode readElement(QXmlStreamReader &xml, int depth)
{
    XmlNode node{xml.name().toString(), xml.attributes(), {}, {}};
    if (depth > 100)
        xml.raiseError(u"Too deep"_s);
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement())
            node.children << readElement(xml, depth + 1);
        else if (xml.isCharacters())
            node.text += xml.text();
        else if (xml.isEndElement())
            break;
    }
    node.text = node.text.trimmed();
    return node;
}

XmlNode readXml(const QString &path)
{
    QFile file(path);
    XmlNode root;
    bool good = file.open(QIODevice::ReadOnly);
    if (good) {
        QXmlStreamReader xml(&file);
        while (!xml.atEnd()) {
            xml.readNext();
            if (xml.isDTD())
                xml.raiseError(u"DTD"_s); // it could name other files
            else if (xml.isStartElement())
                root = readElement(xml, 0);
        }
        good = !xml.hasError();
    }
    if (!good)
        throw AppError(Loc("SettingsPage").f("NotValidXMLFile.Message", QFileInfo(path).fileName(), u"XML"_s));
    return root;
}

bool startsWith(const QString &text, QLatin1StringView start)
{
    return text.startsWith(start, Qt::CaseInsensitive);
}

QString secureUrl(const QString &url)
{
    return startsWith(url, "http://"_L1) ? "https://"_L1 + url.sliced(7) : url;
}

void addOnce(QStringList &list, const QString &value)
{
    if (!value.isEmpty() && !list.contains(value))
        list << value;
}

// ---------------------------------------------------------------- Programs

struct ProgramResult {
    int status = -1;
    QString errors;
};

ProgramResult runProgram(const QString &program, const QStringList &arguments, const WorkControl &control)
{
    static const QRegularExpression percent(u"(\\d+)%"_s);
    QProcess process;
    process.setStandardInputFile(QProcess::nullDevice());
    process.start(program, arguments);
    if (!process.waitForStarted())
        return {-1, process.errorString()};
    QByteArray errors;
    while (process.state() != QProcess::NotRunning) {
        process.waitForReadyRead(200);
        if (control.isCancelled()) {
            process.kill();
            process.waitForFinished();
            throw Cancelled();
        }
        const QString output = QString::fromUtf8(process.readAllStandardOutput());
        errors += process.readAllStandardError();
        QRegularExpressionMatch last;
        for (auto it = percent.globalMatch(output); it.hasNext();)
            last = it.next();
        if (last.hasMatch() && control.progress)
            control.progress(last.captured(1).toInt());
    }
    errors += process.readAllStandardError();
    const int status = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
    return {status, QString::fromUtf8(errors).trimmed()};
}

QString sevenZip()
{
    for (const QString &name : {u"7z"_s, u"7zz"_s, u"7za"_s}) {
        if (const QString program = QStandardPaths::findExecutable(name); !program.isEmpty())
            return program;
    }
    throw AppError(loc("NoSevenZip.Message"));
}

void check(const ProgramResult &result, const QString &file, int good)
{
    if (result.status < 0 || result.status > good)
        throw AppError(loc.f("UnpackFailed.Message", QFileInfo(file).fileName(), result.errors.isEmpty() ? QString::number(result.status) : result.errors));
}

// ---------------------------------------------------------------- Files

constexpr QDir::Filters Everything = QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;
constexpr QDir::Filters OnlyFiles = QDir::Files | QDir::Hidden | QDir::NoSymLinks;

/// The names of the files without data in a ZIP archive; none for other formats, and for a damaged
/// archive. The Driver Pack Creator used to write them as compressed files, and 7-Zip fails with a
/// data error on those.
QStringList findEmptyFiles(const QString &archive)
{
    QFile file(archive);
    if (!file.open(QIODevice::ReadOnly) || file.size() < 22)
        return {};
    const auto read = [&file](qint64 from, qint64 size) { return file.seek(from) ? file.read(size) : QByteArray(); };
    const auto number = [](const QByteArray &bytes, qsizetype at, int size) {
        quint64 value = 0;
        while (size--)
            value = value << 8 | quint8(bytes.at(at + size));
        return value;
    };
    // The archive ends with a record of 22 bytes and a comment of up to 65535.
    const qint64 length = file.size();
    const qint64 start = std::max<qint64>(0, length - 22 - 65535);
    const QByteArray tail = read(start, length - start);
    if (tail.size() < 22)
        return {};
    const qsizetype at = tail.lastIndexOf("PK\5\6", tail.size() - 22);
    if (at < 0)
        return {};
    quint64 end = quint64(start + at);
    quint64 size = number(tail, at + 12, 4);
    if (at >= 20 && tail.sliced(at - 20, 4) == "PK\6\7") { // ZIP64 has a longer record before it
        end = number(tail, at - 12, 8);
        if (end > quint64(length))
            return {};
        const QByteArray record = read(qint64(end), 56);
        if (record.size() < 56 || !record.startsWith("PK\6\6"))
            return {};
        size = number(record, 40, 8);
    }
    if (size > end || size > (quint64(256) << 20))
        return {};
    const QByteArray directory = read(qint64(end - size), qint64(size));
    QStringList names;
    for (qsizetype i = 0; i < directory.size();) {
        if (i + 46 > directory.size() || directory.sliced(i, 4) != "PK\1\2")
            return {};
        const quint64 flags = number(directory, i + 8, 2);
        const bool isEmpty = number(directory, i + 20, 4) == 0 && number(directory, i + 24, 4) == 0;
        const qsizetype nameSize = qsizetype(number(directory, i + 28, 2));
        const QByteArray raw = directory.mid(i + 46, nameSize);
        i += 46 + nameSize + qsizetype(number(directory, i + 30, 2) + number(directory, i + 32, 2));
        if (!isEmpty || raw.isEmpty() || raw.endsWith('/'))
            continue; // that is a folder
        // Left to 7-Zip: names that lead out of the folder, and ones that would not match in the list for it.
        bool isPlain = !(flags & 1) && raw.front() != '"' && raw.front() != ' ' && raw.back() != ' ';
        for (const char c : raw) {
            const auto byte = quint8(c);
            isPlain = isPlain && byte >= 32 && (byte <= 126 || (flags & 0x800));
        }
        const QString name = QString::fromUtf8(raw);
        const QStringList parts = name.split(u'/');
        for (const QString &part : parts)
            isPlain = isPlain && !part.isEmpty() && part != "."_L1 && part != ".."_L1;
        if (isPlain)
            names << name;
    }
    return names;
}

bool isInf(const QFileInfo &file)
{
    return sameText(file.suffix(), u"inf"_s) && !sameText(file.fileName(), u"autorun.inf"_s);
}

QStringList infFilesIn(const QString &folder)
{
    QStringList found;
    const QFileInfoList files = QDir(folder).entryInfoList(OnlyFiles, QDir::Name);
    for (const QFileInfo &file : files) {
        if (isInf(file))
            found << file.filePath();
    }
    return found;
}

QStringList infFilesBelow(const QString &folder)
{
    QStringList found;
    QDirIterator files(folder, OnlyFiles, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const QFileInfo file = files.nextFileInfo();
        if (isInf(file))
            found << file.filePath();
    }
    found.sort();
    return found;
}

QStringList foldersIn(const QString &folder)
{
    QStringList found;
    const QFileInfoList folders = QDir(folder).entryInfoList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo &inner : folders)
        found << inner.filePath();
    return found;
}

/// Finds a file named by Windows: any case, either slash. Nothing outside the folder.
QString findInside(QString folder, QString name)
{
    const QStringList parts = name.replace(u'\\', u'/').split(u'/', Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        if (part == "."_L1)
            continue;
        if (part == ".."_L1)
            return {};
        QString next;
        const QFileInfoList entries = QDir(folder).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks);
        for (const QFileInfo &entry : entries) {
            if (sameText(entry.fileName(), part))
                next = entry.filePath();
        }
        if (next.isEmpty())
            return {};
        folder = next;
    }
    return folder;
}

void checkNotEmpty(const DriverPackContent &content)
{
    if (std::all_of(content.items.begin(), content.items.end(), [](const DriverPackItem &item) { return item.infFiles.isEmpty(); }))
        throw AppError(loc("NoDrivers.Message"));
}
}

// ---------------------------------------------------------------- Targets

DriverTarget::DriverTarget(const QString &manufacturer, const QString &model)
{
    const QString maker = manufacturer.trimmed();
    QString shortMaker = maker;
    QString name = model.simplified();
    if (startsWith(maker, "dell"_L1)) {
        shortMaker = u"Dell"_s;
        manufacturers = {u"Dell Inc."_s};
        if (!name.isEmpty()) {
            addOnce(models, name);
            addOnce(models, QString(name).replace(u'-', u' '));
            // Newer models name themselves the other way round.
            static const QRegularExpression desktop(u"^(OptiPlex) (\\d{4}) (.+)$"_s, QRegularExpression::CaseInsensitiveOption);
            if (const auto match = desktop.match(name); match.hasMatch())
                addOnce(models, u"%1 %2 %3"_s.arg(match.captured(1), match.captured(3), match.captured(2)));
        }
    } else if (sameText(maker, u"HP"_s) || startsWith(maker, "hp "_L1) || startsWith(maker, "hewlett"_L1)) {
        shortMaker = u"HP"_s;
        manufacturers = {u"HP"_s, u"Hewlett-Packard"_s};
        if (!name.isEmpty())
            models = {name, startsWith(name, "hp "_L1) ? name.sliced(3) : "HP "_L1 + name};
    } else if (startsWith(maker, "lenovo"_L1)) {
        // Lenovo computers report a machine type instead of the name of the model.
        shortMaker = u"Lenovo"_s;
        manufacturers = {u"LENOVO"_s};
        static const QRegularExpression machineType(u"^\\d[0-9A-Z]{3}([0-9A-Z]{6})?$"_s, QRegularExpression::CaseInsensitiveOption);
        if (machineType.match(name).hasMatch())
            models << name;
    } else {
        addOnce(manufacturers, maker);
        addOnce(models, name);
    }
    if (!shortMaker.isEmpty() && !name.startsWith(shortMaker, Qt::CaseInsensitive))
        name = (shortMaker + u' ' + name).trimmed();
    groupName = name.left(128).trimmed();
}

Json DriverTarget::group(const QString &description) const
{
    QJsonArray filters;
    const auto add = [&filters](const QString &type, const QStringList &values) {
        if (!values.isEmpty())
            filters << Json{{u"type"_s, type}, {u"policy"_s, u"Include"_s}, {u"values"_s, QJsonArray::fromStringList(values)}};
    };
    add(u"Manufacturer"_s, manufacturers);
    add(u"Model"_s, models);
    return {{u"name"_s, groupName}, {u"description"_s, description}, {u"enabled"_s, true}, {u"applicability"_s, u"Matching"_s}, {u"filters"_s, filters}};
}

// ---------------------------------------------------------------- Folder

TemporaryFolder::TemporaryFolder()
{
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    QDir().mkpath(cache);
    QTemporaryDir folder(cache + "/drivers-XXXXXX"_L1);
    if (!folder.isValid())
        throw AppError(folder.errorString());
    folder.setAutoRemove(false);
    m_path = folder.path();
}

TemporaryFolder::~TemporaryFolder()
{
    // There can be thousands of files. The program waits for its threads when it ends.
    QThreadPool::globalInstance()->start([path = m_path] {
        // An archive can have folders that may not be written to.
        QDirIterator folders(path, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (folders.hasNext())
            QFile::setPermissions(folders.next(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        QDir(path).removeRecursively();
    });
}

// ---------------------------------------------------------------- Packs

void DriverPacks::unpack(const QString &file, const QString &folder, const QString &maker, const WorkControl &control)
{
    QDir().mkpath(folder);
    QStringList emptyFiles;
    if (maker == "Lenovo"_L1) { // an Inno Setup program
        const QString program = QStandardPaths::findExecutable(u"innoextract"_s);
        if (program.isEmpty())
            throw AppError(Loc("LinuxDrivers")("NoInnoextract.Message"));
        check(runProgram(program, {u"--silent"_s, u"--output-dir"_s, folder, file}, control), file, 0);
    } else {
        QStringList arguments{u"x"_s, file, "-o"_L1 + folder, u"-y"_s, u"-bso0"_s, u"-bsp1"_s};
        const TemporaryFolder lists;
        emptyFiles = findEmptyFiles(file);
        if (!emptyFiles.isEmpty()) {
            QFile names(lists.path() + "/empty.txt"_L1);
            if (!names.open(QIODevice::WriteOnly) || names.write(emptyFiles.join(u'\n').toUtf8()) < 0 || !names.flush())
                throw AppError(names.errorString());
            arguments << u"-spd"_s << u"-scsUTF-8"_s << "-x@"_L1 + names.fileName(); // -spd: the names are not patterns
        }
        check(runProgram(sevenZip(), arguments, control), file, 1);
    }
    // Links in an archive could lead out of the folder.
    QStringList links;
    QDirIterator entries(folder, Everything, QDirIterator::Subdirectories);
    while (entries.hasNext()) {
        const QFileInfo entry = entries.nextFileInfo();
        if (entry.isSymLink())
            links << entry.filePath();
    }
    for (const QString &link : std::as_const(links)) {
        if (!QFile::remove(link))
            throw AppError(loc.f("UnpackFailed.Message", QFileInfo(file).fileName(), link));
    }
    // So these are created now that the links are gone.
    for (const QString &name : std::as_const(emptyFiles)) {
        QFile empty(folder + u'/' + name);
        QDir().mkpath(QFileInfo(empty).path());
        if (!empty.open(QIODevice::Append))
            throw AppError(loc.f("UnpackFailed.Message", QFileInfo(file).fileName(), empty.errorString()));
    }
}

DriverPackContent DriverPacks::readPack(const QString &folder, const QString &fileName)
{
    const QString metadata = findInside(folder, u"DRV_METADATA.XML"_s);
    QFile mark(findInside(folder, u"PAKDAT"_s));
    if (metadata.isEmpty() || mark.fileName().isEmpty() || !mark.open(QIODevice::ReadOnly) || !mark.readAll().contains("Driver Pack File"))
        throw AppError(loc.f("NotADriverPack.Message", fileName));
    const XmlNode root = readXml(metadata);
    DriverPackContent content{folder, root.child("name"_L1), {}};
    if (content.name.isEmpty())
        content.name = fileName;

    QStringList order;
    QHash<QString, QStringList> drivers;
    const auto entries = root.path({"drivers"_L1, "driver"_L1});
    for (const XmlNode *driver : entries) {
        const QString id = driver->attribute("ID"_L1);
        if (id.isEmpty() || drivers.contains(id))
            continue;
        QString digits;
        for (const QChar c : id) {
            if (c >= u'0' && c <= u'9')
                digits += c;
        }
        const QString home = findInside(folder, "DRIVERS/DRV_"_L1 + digits.rightJustified(10, u'0'));
        QStringList names{driver->child("mainFile"_L1)};
        const auto others = driver->path({"subDrivers"_L1, "subDriver"_L1});
        for (const XmlNode *other : others)
            names << other->text;
        QStringList files;
        for (const QString &name : std::as_const(names)) {
            const QString file = home.isEmpty() || name.isEmpty() ? QString() : findInside(home, name);
            if (QFileInfo(file).isFile())
                addOnce(files, file);
        }
        if (files.isEmpty() && !home.isEmpty())
            files = infFilesBelow(home);
        drivers.insert(id, files);
        order << id;
    }

    QSet<QString> used;
    const auto computers = root.path({"computers"_L1, "computer"_L1});
    for (const XmlNode *computer : computers) {
        const auto info = computer->path({"compinfo"_L1});
        if (info.isEmpty())
            continue;
        const auto target = std::make_shared<const DriverTarget>(info.first()->child("manufacturer"_L1), info.first()->child("model"_L1));
        if (target->groupName.isEmpty())
            continue;
        QStringList files;
        bool any = false;
        const auto references = computer->path({"drivers"_L1, "driver"_L1});
        for (const XmlNode *reference : references) {
            const auto found = drivers.constFind(reference->text);
            if (found == drivers.constEnd())
                continue;
            any = true;
            used.insert(found.key());
            for (const QString &file : *found)
                addOnce(files, file);
        }
        if (!any)
            continue;
        const auto same = std::find_if(content.items.begin(), content.items.end(), [&target](const DriverPackItem &item) { return sameText(item.name, target->groupName); });
        if (same == content.items.end()) {
            content.items.append({target->groupName, target, files});
        } else {
            for (const QString &file : std::as_const(files))
                addOnce(same->infFiles, file);
        }
    }
    QStringList others;
    for (const QString &id : std::as_const(order)) {
        if (!used.contains(id))
            others << drivers.value(id);
    }
    if (!others.isEmpty())
        content.items.append({loc("NoComputer.Label"), nullptr, others});
    checkNotEmpty(content);
    return content;
}

DriverPackContent DriverPacks::readFolder(const QString &folder, const CatalogPack &pack)
{
    DriverPackContent content{folder, pack.model, {}};
    const auto target = std::make_shared<const DriverTarget>(pack.maker, pack.model);
    // Goes down to the folder that has one folder for each category.
    QString top = folder;
    while (infFilesIn(top).isEmpty()) {
        QStringList inner;
        QString wide;
        const QStringList folders = foldersIn(top);
        for (const QString &one : folders) {
            if (infFilesBelow(one).isEmpty())
                continue;
            inner << one;
            const QString name = QFileInfo(one).fileName().toLower();
            if (name == "x64"_L1 || name == "amd64"_L1)
                wide = one;
        }
        if (wide.isEmpty() && inner.size() != 1)
            break;
        const QString next = wide.isEmpty() ? inner.first() : wide;
        if (wide.isEmpty() && !infFilesIn(next).isEmpty())
            break;
        top = next;
    }
    if (const QStringList loose = infFilesIn(top); !loose.isEmpty())
        content.items.append({pack.model, target, loose});
    const QStringList categories = foldersIn(top);
    for (const QString &category : categories) {
        if (const QStringList files = infFilesBelow(category); !files.isEmpty())
            content.items.append({QFileInfo(category).fileName(), target, files});
    }
    checkNotEmpty(content);
    return content;
}

QList<DriverBatch> DriverPacks::createBatches(const QList<DriverPackItem> &items)
{
    QStringList order;
    QHash<QString, QList<TargetPtr>> owners;
    for (const DriverPackItem &item : items) {
        for (const QString &file : item.infFiles) {
            if (!owners.contains(file))
                order << file;
            QList<TargetPtr> &targets = owners[file];
            if (item.target && !targets.contains(item.target))
                targets << item.target;
        }
    }
    QList<DriverBatch> batches;
    for (const QString &file : std::as_const(order)) {
        const QList<TargetPtr> targets = owners.value(file);
        const auto same = std::find_if(batches.begin(), batches.end(), [&targets](const DriverBatch &batch) { return batch.targets == targets; });
        if (same == batches.end())
            batches.append({targets, {file}});
        else
            same->infFiles << file;
    }
    return batches;
}

void DriverPacks::pack(const QString &root, const QStringList &infFiles, const QString &zipFile, const WorkControl &control)
{
    const QSet<QString> chosen(infFiles.begin(), infFiles.end());
    QSet<QString> folders;
    for (const QString &file : infFiles)
        folders.insert(QFileInfo(file).path());
    // 7-Zip gets a folder with links to the chosen files, so that the archive has nothing else.
    const QString staging = zipFile + ".files"_L1;
    const QDir top(root);
    for (const QString &folder : std::as_const(folders)) {
        QDirIterator files(folder, OnlyFiles, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            if (control.isCancelled())
                throw Cancelled();
            const QFileInfo file = files.nextFileInfo();
            if (sameText(file.suffix(), u"inf"_s) && !chosen.contains(file.filePath()))
                continue;
            const QString target = staging + u'/' + top.relativeFilePath(file.filePath());
            if (QFileInfo::exists(target))
                continue;
            QDir().mkpath(QFileInfo(target).path());
            if (link(QFile::encodeName(file.filePath()).constData(), QFile::encodeName(target).constData()) != 0 && !QFile::copy(file.filePath(), target))
                throw AppError(target);
        }
    }
    const ProgramResult result = runProgram(sevenZip(), {u"a"_s, u"-tzip"_s, u"-mx=1"_s, u"-bso0"_s, u"-bsp1"_s, zipFile, staging + "/*"_L1}, control);
    if (result.status != 0)
        throw AppError("7-Zip: "_L1 + (result.errors.isEmpty() ? QString::number(result.status) : result.errors));
    QDir(staging).removeRecursively();
}

// ---------------------------------------------------------------- Catalogs

QString DriverPacks::catalogUrl(const QString &maker)
{
    if (maker == "Dell"_L1)
        return u"https://downloads.dell.com/catalog/DriverPackCatalog.cab"_s;
    if (maker == "HP"_L1)
        return u"https://ftp.hp.com/pub/caps-softpaq/cmit/HPClientDriverPackCatalog.cab"_s;
    return u"https://download.lenovo.com/cdrt/td/catalogv2.xml"_s;
}

QList<CatalogPack> DriverPacks::readCatalog(const QString &maker, const QString &file)
{
    QString xmlFile = file;
    if (sameText(QFileInfo(file).suffix(), u"cab"_s)) {
        const QString folder = QFileInfo(file).path();
        const QString cabextract = QStandardPaths::findExecutable(u"cabextract"_s);
        check(cabextract.isEmpty() ? runProgram(sevenZip(), {u"x"_s, file, "-o"_L1 + folder, u"-y"_s, u"-bso0"_s, u"-bsp0"_s}, {})
                                   : runProgram(cabextract, {u"-q"_s, u"-d"_s, folder, file}, {}),
              file, 0);
        xmlFile = findInside(folder, QFileInfo(file).completeBaseName() + ".xml"_L1);
        if (xmlFile.isEmpty())
            throw AppError(loc("EmptyCatalog.Message"));
    }
    const XmlNode root = readXml(xmlFile);
    QList<CatalogPack> packs;
    if (maker == "Dell"_L1) {
        QString site = root.attribute("baseLocation"_L1);
        if (site.isEmpty())
            site = u"downloads.dell.com"_s;
        if (!site.contains("://"_L1))
            site.prepend("https://"_L1);
        while (site.endsWith(u'/'))
            site.chop(1);
        const auto entries = root.path({"DriverPackage"_L1});
        for (const XmlNode *entry : entries) {
            QString path = entry->attribute("path"_L1);
            if (!sameText(entry->attribute("type"_L1), u"win"_s) || path.isEmpty())
                continue;
            while (path.startsWith(u'/'))
                path.remove(0, 1);
            CatalogPack pack;
            pack.maker = maker;
            pack.url = secureUrl(site + u'/' + path);
            pack.size = entry->attribute("size"_L1).toLongLong();
            pack.md5 = entry->attribute("hashMD5"_L1);
            const auto hashes = entry->path({"Cryptography"_L1, "Hash"_L1});
            for (const XmlNode *hash : hashes) {
                if (sameText(hash->attribute("algorithm"_L1), u"SHA256"_s))
                    pack.sha256 = hash->text;
            }
            QList<const XmlNode *> systems;
            entry->descendants("OperatingSystem"_L1, systems);
            QStringList names;
            pack.only32Bit = !systems.isEmpty();
            for (const XmlNode *system : std::as_const(systems)) {
                addOnce(names, system->child("Display"_L1));
                pack.only32Bit = pack.only32Bit && sameText(system->attribute("osArch"_L1), u"x86"_s);
            }
            pack.system = names.join(", "_L1);
            QList<const XmlNode *> models;
            entry->descendants("Model"_L1, models);
            QStringList order;
            QHash<QString, QPair<QString, QStringList>> grouped;
            for (const XmlNode *model : std::as_const(models)) {
                const QString name = model->attribute("name"_L1);
                auto &group = grouped[name.toLower()];
                if (group.first.isNull()) {
                    group.first = name;
                    order << name.toLower();
                }
                addOnce(group.second, model->attribute("systemID"_L1));
            }
            for (const QString &key : std::as_const(order)) {
                pack.model = grouped.value(key).first;
                pack.ids = grouped.value(key).second.join(", "_L1);
                packs << pack;
            }
        }
    } else if (maker == "HP"_L1) {
        QHash<QString, const XmlNode *> softPaqs;
        const auto files = root.path({"HPClientDriverPackCatalog"_L1, "SoftPaqList"_L1, "SoftPaq"_L1});
        for (const XmlNode *one : files)
            softPaqs.insert(one->child("Id"_L1).toLower(), one);
        const auto entries = root.path({"HPClientDriverPackCatalog"_L1, "ProductOSDriverPackList"_L1, "ProductOSDriverPack"_L1});
        for (const XmlNode *entry : entries) {
            const XmlNode *softPaq = softPaqs.value(entry->child("SoftPaqId"_L1).toLower());
            if (!softPaq)
                continue;
            packs << CatalogPack{maker, entry->child("SystemName"_L1), entry->child("OSName"_L1), entry->child("SystemId"_L1).split(u',').join(", "_L1),
                                 secureUrl(softPaq->child("Url"_L1)), softPaq->child("SHA256"_L1), softPaq->child("MD5"_L1), softPaq->child("Size"_L1).toLongLong(),
                                 entry->child("Architecture"_L1).startsWith("32"_L1)};
        }
    } else {
        const auto models = root.path({"Model"_L1});
        for (const XmlNode *model : models) {
            QStringList types;
            const auto entries = model->path({"Types"_L1, "Type"_L1});
            for (const XmlNode *type : entries)
                types << type->text;
            const auto files = model->path({"SCCM"_L1});
            for (const XmlNode *one : files) {
                QString system = one->attribute("os"_L1);
                const QString release = one->attribute("version"_L1);
                if (startsWith(system, "win"_L1) && !startsWith(system, "windows"_L1))
                    system = "Windows "_L1 + system.sliced(3);
                if (!release.isEmpty() && release != "*"_L1)
                    system += u' ' + release;
                // What the catalog calls "crc" is a SHA-256 digest.
                packs << CatalogPack{maker, model->attribute("name"_L1), system, types.join(", "_L1), secureUrl(one->text), one->attribute("crc"_L1), one->attribute("md5"_L1), 0, false};
            }
        }
    }
    packs.removeIf([](const CatalogPack &pack) { return pack.model.isEmpty() || pack.url.isEmpty(); });
    std::stable_sort(packs.begin(), packs.end(), [](const CatalogPack &a, const CatalogPack &b) {
        const int order = a.model.compare(b.model, Qt::CaseInsensitive);
        return order != 0 ? order < 0 : a.system.compare(b.system, Qt::CaseInsensitive) > 0;
    });
    if (packs.isEmpty())
        throw AppError(loc("EmptyCatalog.Message"));
    return packs;
}
