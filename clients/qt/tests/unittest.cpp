// Checks what needs no server: NTLM, addresses, texts of all languages, driver packs and catalogs.
#include "core/error.h"
#include "core/format.h"
#include "core/localizer.h"
#include "drivers/driverpack.h"
#include "net/endpoint.h"
#include "net/ntlm.h"

#include <QCoreApplication>
#include <QDir>
#include <QProcess>
#include <QTemporaryDir>

using namespace Qt::StringLiterals;

static int failures = 0;

static void check(bool good, const char *what)
{
    if (!good) {
        ++failures;
        qWarning("FAILED: %s", what);
    }
}
#define CHECK(condition) check(condition, #condition)

static void write(const QString &path, const QByteArray &content)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size())
        qFatal("%s cannot be written", qUtf8Printable(path));
}

/// A ZIP archive with one file that has no data but says it is deflated, as the old Driver Pack Creator wrote them.
static void addBrokenEmptyFile(const QString &zip, const QByteArray &name)
{
    QProcess python;
    python.start(u"python3"_s, {u"-I"_s, u"-c"_s, QStringLiteral(R"(
import struct, sys
path, name = sys.argv[1], sys.argv[2].encode()
data = open(path, "rb").read()
end = data.rindex(b"PK\5\6")
count, size, start = struct.unpack_from("<HII", data, end + 10)
local = struct.pack("<4sHHHHHIIIHH", b"PK\3\4", 20, 0x800, 8, 0, 33, 0, 0, 0, len(name), 0) + name
central = struct.pack("<4sHHHHHHIIIHHHHHII", b"PK\1\2", 20, 20, 0x800, 8, 0, 33, 0, 0, 0, len(name), 0, 0, 0, 0, 0, start) + name
directory = data[start:start + size] + central
open(path, "wb").write(data[:start] + local + directory + struct.pack("<4sHHHHIIH", b"PK\5\6", 0, 0, count + 1, count + 1, len(directory), start + len(local), 0))
)"), zip, QString::fromUtf8(name)});
    python.waitForFinished();
    if (python.exitCode() != 0)
        qFatal("%s", python.readAllStandardError().constData());
}

static void testDriverPack(const QString &folder)
{
    const QString source = folder + "/source"_L1;
    write(source + "/PAKDAT"_L1, "Driver Pack File");
    write(source + "/DRV_METADATA.XML"_L1, R"(<?xml version="1.0"?><pack><name>Office</name><drivers>
        <driver ID="DRV_1"><mainFile>net.inf</mainFile></driver><driver ID="2"><mainFile>SUB\audio.inf</mainFile></driver><driver ID="3"><mainFile>x.inf</mainFile></driver></drivers>
        <computers><computer><compinfo><manufacturer>Dell Inc.</manufacturer><model>OptiPlex 7020 Micro</model></compinfo><drivers><driver>DRV_1</driver><driver>2</driver></drivers></computer>
        <computer><compinfo><manufacturer>HP</manufacturer><model>EliteBook 840</model></compinfo><drivers><driver>DRV_1</driver></drivers></computer></computers></pack>)");
    write(source + "/DRIVERS/DRV_0000000001/Net.INF"_L1, "[Version]");
    write(source + "/DRIVERS/DRV_0000000001/net.sys"_L1, "x");
    write(source + "/DRIVERS/DRV_0000000002/sub/audio.inf"_L1, "[Version]");
    write(source + "/DRIVERS/DRV_0000000003/x.inf"_L1, "[Version]");
    const QString zip = folder + "/office.dtdrvpak"_L1;
    QProcess::execute(u"7z"_s, {u"a"_s, u"-tzip"_s, u"-snl"_s, u"-bso0"_s, u"-bsp0"_s, zip, source + "/*"_L1});
    // A link that leads out of the folder, with a file behind it.
    const QString outside = folder + "/outside"_L1;
    QDir().mkpath(outside);
    QDir().mkpath(folder + "/links/DRIVERS"_L1);
    QFile::link(outside, folder + "/links/DRIVERS/link"_L1);
    QProcess::execute(u"7z"_s, {u"a"_s, u"-tzip"_s, u"-snl"_s, u"-bso0"_s, u"-bsp0"_s, zip, folder + "/links/DRIVERS"_L1});
    addBrokenEmptyFile(zip, "DRIVERS/DRV_0000000001/empty \u00fc.txt");
    addBrokenEmptyFile(zip, "DRIVERS/link/escaped.txt");

    const QString target = folder + "/unpacked"_L1;
    int last = -1;
    WorkControl control;
    control.progress = [&last](int percent) { last = percent; };
    DriverPacks::unpack(zip, target, {}, control);
    CHECK(QFile::exists(target + QString::fromUtf8("/DRIVERS/DRV_0000000001/empty \u00fc.txt")));
    CHECK(!QFileInfo(target + "/DRIVERS/link"_L1).isSymLink());
    CHECK(QFile::exists(target + "/DRIVERS/link/escaped.txt"_L1));
    CHECK(QDir(outside).isEmpty());

    const DriverPackContent content = DriverPacks::readPack(target, u"office.dtdrvpak"_s);
    CHECK(content.name == "Office"_L1);
    CHECK(content.items.size() == 3);
    CHECK(content.items.at(0).name == "Dell OptiPlex 7020 Micro"_L1);
    CHECK(content.items.at(0).infFiles.size() == 2);
    CHECK(content.items.at(0).target->models.contains(u"OptiPlex Micro 7020"_s));
    CHECK(content.items.at(1).name == "HP EliteBook 840"_L1);
    CHECK(!content.items.at(2).target);
    const QList<DriverBatch> batches = DriverPacks::createBatches(content.items);
    CHECK(batches.size() == 3); // for both computers, for Dell, and for nobody
    CHECK(batches.first().targets.size() == 2);

    const QString packed = folder + "/part.zip"_L1;
    DriverPacks::pack(target, batches.first().infFiles, packed, {});
    QProcess list;
    list.start(u"7z"_s, {u"l"_s, u"-ba"_s, packed});
    list.waitForFinished();
    const QByteArray names = list.readAllStandardOutput();
    CHECK(names.contains("Net.INF") && names.contains("net.sys") && names.contains("empty") && !names.contains("audio.inf"));

    bool refused = false;
    try {
        QProcess::execute(u"7z"_s, {u"a"_s, u"-tzip"_s, u"-bso0"_s, u"-bsp0"_s, folder + "/other.zip"_L1, source + "/DRIVERS"_L1});
        DriverPacks::unpack(folder + "/other.zip"_L1, folder + "/other"_L1, {}, {});
        DriverPacks::readPack(folder + "/other"_L1, u"other.zip"_s);
    } catch (const AppError &) {
        refused = true;
    }
    CHECK(refused);
}

static void testCatalogs(const QString &folder)
{
    write(folder + "/dell.xml"_L1, R"(<?xml version="1.0" encoding="utf-16"?>)");
    write(folder + "/dell.xml"_L1, R"(<DriverPackManifest xmlns="openmanifest" baseLocation="downloads.dell.com"><DriverPackage type="win" path="/F1/pack.exe" size="1000" hashMD5="abc">
        <Cryptography><Hash algorithm="SHA256">def</Hash></Cryptography><SupportedSystems><Brand><Model name="Latitude 7440" systemID="0C0F"/></Brand></SupportedSystems>
        <SupportedOperatingSystems><OperatingSystem osArch="x64"><Display lang="en"><![CDATA[Windows 11 x64]]></Display></OperatingSystem></SupportedOperatingSystems></DriverPackage></DriverPackManifest>)");
    const auto dell = DriverPacks::readCatalog(u"Dell"_s, folder + "/dell.xml"_L1);
    CHECK(dell.size() == 1 && dell.first().url == "https://downloads.dell.com/F1/pack.exe"_L1 && dell.first().sha256 == "def"_L1 && dell.first().system == "Windows 11 x64"_L1 && !dell.first().only32Bit);
    write(folder + "/hp.xml"_L1, R"(<NewDataSet><HPClientDriverPackCatalog><SoftPaqList><SoftPaq><Id>sp1</Id><Url>http://ftp.hp.com/sp1.exe</Url><Size>5</Size></SoftPaq></SoftPaqList>
        <ProductOSDriverPackList><ProductOSDriverPack><Architecture>64-bit</Architecture><SystemId>8AB1, 8AB2</SystemId><SystemName>HP EliteBook 840</SystemName><OSName>Windows 11</OSName><SoftPaqId>SP1</SoftPaqId></ProductOSDriverPack></ProductOSDriverPackList></HPClientDriverPackCatalog></NewDataSet>)");
    const auto hp = DriverPacks::readCatalog(u"HP"_s, folder + "/hp.xml"_L1);
    CHECK(hp.size() == 1 && hp.first().url == "https://ftp.hp.com/sp1.exe"_L1);
    write(folder + "/lenovo.xml"_L1, R"(<ModelList><Model name="ThinkPad T14"><Types><Type>20UD</Type><Type>20UE</Type></Types><SCCM os="win11" version="23H2" crc="aa">https://download.lenovo.com/a.exe</SCCM></Model></ModelList>)");
    const auto lenovo = DriverPacks::readCatalog(u"Lenovo"_s, folder + "/lenovo.xml"_L1);
    CHECK(lenovo.size() == 1 && lenovo.first().system == "Windows 11 23H2"_L1 && lenovo.first().ids == "20UD, 20UE"_L1);
}

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(u"sdsman-qt-unittest"_s);
    Localizer::setLanguage(u"en-US"_s);

    // The example of [MS-NLMP] 4.2.4.1.1.
    CHECK(NtlmClient::responseKey(u"User"_s, u"Domain"_s, u"Password"_s).toHex() == "0c868a403bfd7a93a3001ef22ef02e3f");
    CHECK(Endpoint::parse(u"server"_s, true).url(u"api/x"_s) == "https://server:8352/api/x"_L1);
    CHECK(Endpoint::parse(u"[fe80::1]:99"_s, false).url() == Endpoint::parse(u"http://[fe80::1]:99/"_s, false).url());
    CHECK(normalizeMac(u"00:15-5d.0A0b0c"_s) == "00155D0A0B0C"_L1);
    CHECK(Localizer::format(u"{0} {1:N0} {2}"_s, {u"a{1}"_s, 5}) == "a{1} 5 {2}"_L1);
    CHECK(Localizer::languages().size() == 9);

    QTemporaryDir folder;
    try {
        testDriverPack(folder.path());
        testCatalogs(folder.path());
    } catch (const std::exception &e) {
        check(false, e.what());
    }
    if (failures == 0)
        qInfo("All checks passed");
    return failures == 0 ? 0 : 1;
}
