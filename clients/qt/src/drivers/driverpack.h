// Driver packs: files of the Driver Pack Creator of DISMTools, and the catalogs of Dell, HP and Lenovo.
#pragma once

#include "core/json.h"

#include <atomic>
#include <functional>
#include <memory>

/// A computer model, and the driver group for it.
struct DriverTarget {
    DriverTarget(const QString &manufacturer, const QString &model);
    Json group(const QString &description) const;

    QString groupName;
    QStringList manufacturers;
    QStringList models;
};
using TargetPtr = std::shared_ptr<const DriverTarget>;

struct DriverPackItem {
    QString name;
    TargetPtr target; ///< null: the drivers get no group
    QStringList infFiles;
};

struct DriverPackContent {
    QString root;
    QString name;
    QList<DriverPackItem> items;
};

/// Drivers that go to the same groups.
struct DriverBatch {
    QList<TargetPtr> targets;
    QStringList infFiles;
};

struct CatalogPack {
    QString maker;
    QString model;
    QString system;
    QString ids;
    QString url;
    QString sha256;
    QString md5;
    qint64 size = 0;
    bool only32Bit = false;
};

/// A folder in the cache that is deleted with the object.
class TemporaryFolder
{
public:
    TemporaryFolder();
    ~TemporaryFolder();
    TemporaryFolder(const TemporaryFolder &) = delete;
    TemporaryFolder &operator=(const TemporaryFolder &) = delete;
    QString path() const { return m_path; }

private:
    QString m_path;
};

/// How work on another thread says how far it is and hears that it has to stop.
struct WorkControl {
    std::shared_ptr<std::atomic<bool>> cancelled = std::make_shared<std::atomic<bool>>(false);
    std::function<void(int)> progress;

    bool isCancelled() const { return cancelled->load(); }
};

/// All of these block, so they belong on a worker thread. They throw AppError and Cancelled.
namespace DriverPacks
{
void unpack(const QString &file, const QString &folder, const QString &maker, const WorkControl &control);
/// A pack of DISMTools.
DriverPackContent readPack(const QString &folder, const QString &fileName);
/// The unpacked drivers of a manufacturer.
DriverPackContent readFolder(const QString &folder, const CatalogPack &pack);
QList<DriverBatch> createBatches(const QList<DriverPackItem> &items);
void pack(const QString &root, const QStringList &infFiles, const QString &zipFile, const WorkControl &control);

QString catalogUrl(const QString &maker);
QList<CatalogPack> readCatalog(const QString &maker, const QString &file);
}
