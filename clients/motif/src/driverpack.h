// Driver packs: files of the Driver Pack Creator of DISMTools, and the catalogs of Dell, HP and Lenovo.
#pragma once
#include "api.h"
#include <memory>

// A computer model, and the driver group for it.
struct DriverTarget {
    std::string groupName;
    Strings manufacturers, models;
    DriverTarget(const std::string &manufacturer, const std::string &model);
    Json group(const std::string &description) const;
};
using TargetPtr = std::shared_ptr<DriverTarget>;

struct DriverPackItem {
    std::string name;
    TargetPtr target; // none: the drivers get no group
    Strings infFiles;
};
struct DriverBatch {
    std::vector<TargetPtr> targets;
    Strings infFiles;
};
struct CatalogPack {
    std::string maker, model, system, ids, url, sha256, md5;
    int64_t size = 0;
    bool only32Bit = false;
};
struct DriverPackContent {
    std::string root, name;
    std::vector<DriverPackItem> items;
};

// A folder that is deleted with the object.
class TemporaryFolder {
public:
    TemporaryFolder();
    ~TemporaryFolder();
    TemporaryFolder(const TemporaryFolder &) = delete;
    std::string path;
};

// All of these block.
void unpackDrivers(const std::string &file, const std::string &folder, const std::string &maker, Progress progress, CancelFlag cancel);
DriverPackContent readDriverPack(const std::string &folder, const std::string &fileName); // of DISMTools
DriverPackContent readDriverFolder(const std::string &folder, const CatalogPack &pack);
std::vector<DriverBatch> createBatches(const std::vector<DriverPackItem> &items);
void packDrivers(const std::string &root, const Strings &infFiles, const std::string &zipFile, Progress progress, CancelFlag cancel);
std::vector<CatalogPack> readCatalog(const std::string &maker, const std::string &file);
std::vector<CatalogPack> loadCatalog(const std::string &maker, Progress progress, CancelFlag cancel); // downloads it
