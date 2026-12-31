// SPDX-License-Identifier: GPL-3.0-or-later
// Driver packs: those of the Driver Pack Creator of DISMTools (.dtdrvpak), and those in the
// catalogs of Dell, HP and Lenovo. No UI.
#pragma once
#include "api.hpp"
#include <filesystem>
#include <memory>

namespace sds::packs {

enum class Maker { Dell, HP, Lenovo };
const char *maker_name(Maker m);

struct CatalogPack {
    Maker maker;
    std::string model, system, ids, url, sha256, md5;
    int64_t size = 0;
    bool only_x86 = false;
};

// Which computers a group is for: its name, and the filters that match them.
struct Target {
    Target(const std::string &manufacturer, const std::string &model);
    std::string group;
    std::vector<std::string> manufacturers, models;
    Json request(const std::string &description) const; // to create the driver group
};
using TargetPtr = std::shared_ptr<Target>;

struct Item {
    std::string name;
    TargetPtr target; // none: drivers that are for no computer of the pack
    std::vector<std::filesystem::path> infs;
};
struct Content {
    std::filesystem::path root;
    std::string name;
    std::vector<Item> items;
};
struct Batch {
    std::vector<TargetPtr> targets;
    std::vector<std::filesystem::path> infs;
};

std::filesystem::path make_folder();                 // a new private one, in the cache folder
void delete_folder(const std::filesystem::path &f);  // on a thread; only one that make_folder gave

Task<> fetch(std::string url, std::filesystem::path file, std::string sha256, std::string md5, Progress progress, Cancel cancel);
Task<std::shared_ptr<std::vector<CatalogPack>>> catalog(Maker m, Progress progress, Cancel cancel); // read once
Task<> unpack(std::filesystem::path archive, std::filesystem::path folder, bool inno, Progress progress, Cancel cancel);
// Zips the drivers with the files next to them, but not the other INF files there.
Task<> pack(std::filesystem::path root, std::vector<std::filesystem::path> infs, std::filesystem::path zip, Progress progress, Cancel cancel);

Content read_pack(const std::filesystem::path &folder, const std::string &file_name); // slow: on a thread
Content read_folder(const std::filesystem::path &folder, const CatalogPack &pack);    // slow: on a thread
std::vector<Batch> batches(const std::vector<Item> &items); // drivers with the same groups go together

} // namespace sds::packs
