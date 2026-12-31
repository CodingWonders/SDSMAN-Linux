// SPDX-License-Identifier: GPL-3.0-or-later
// The dialogs and wizards that the pages open.
#pragma once
#include "ui.hpp"

namespace sds {

// ---- Common ----
Task<Json> track_job(GtkWidget *parent, ClientPtr api, Json job, std::string title); // the finished job, or null: in the background
void show_jobs(GtkWidget *parent, ClientPtr api, std::vector<Json> jobs);
Task<bool> edit_acl(GtkWidget *parent, std::string title, Json acl, std::function<Task<>(Json)> save);
// Runs work on each item and takes out those that are done; throws the failures together.
Task<> each(std::vector<Json> &items, std::string name_field, std::function<Task<>(const Json &)> work, bool *changed = nullptr);

// A file for the server: on this computer, or a path that the server reads.
class Source {
public:
    enum Mode { Local, Server, Both };
    // section: with srcSource.LocalCaption, srcSource.ServerCaption and srcSource.FileFilter
    Source(ClientPtr api, const std::string &section, Mode mode);
    std::vector<GtkWidget *> rows;
    void set_file(const std::string &path);
    std::string file() const { return *file_; }
    std::string server_path() const { return path_.row ? path_.trimmed() : ""; }
    void show(bool local, bool server);
    std::function<void()> changed;
    struct Choice { std::string path, upload; };
    // Uploads the file, with progress; the same file is not sent again.
    Task<Choice> resolve(GtkWidget *parent);
    void accept_drops(GtkWidget *w);
    void keep_upload() { last_.clear(); } // it belongs to a job now
    void discard();                       // deletes an upload that nothing used

private:
    ClientPtr api_;
    GtkWidget *file_row_ = nullptr;
    Entry path_;
    std::shared_ptr<std::string> file_ = std::make_shared<std::string>();
    std::vector<std::string> suffixes_;
    std::string last_, last_file_;
    void show_file();
};

// An unattend file that is chosen and checked: a row with buttons.
class UnattendRow {
public:
    UnattendRow(const std::string &title, const std::string &empty, const std::string &choose_title, const std::string &section, bool editable = true);
    GtkWidget *row;
    std::string xml, shown;
    std::function<void()> changed;
    std::function<void(const std::string &)> problem;
    void load(const std::string &path);
    void clear();
    void show(const std::string &text);

private:
    GtkWidget *remove_;
    std::string empty_, section_;
};

// ---- Images ----
Task<bool> edit_image_group(GtkWidget *parent, ClientPtr api, Json group); // null: a new one
struct Outcome { bool done = false, changed = false; std::string message; std::vector<Json> jobs; };
Task<Outcome> delete_image_groups(GtkWidget *parent, ClientPtr api, std::vector<Json> groups);
Task<Outcome> copy_images(GtkWidget *parent, ClientPtr api, std::vector<Json> images, bool move, std::vector<std::string> targets, std::string target);
Task<Json> export_image(GtkWidget *parent, ClientPtr api, Json image);  // the job, or null
Task<Json> replace_image(GtkWidget *parent, ClientPtr api, Json image); // the job, or null
Task<bool> image_properties(GtkWidget *parent, ClientPtr api, Json image, bool editable);
struct WizardResult { bool done = false; std::vector<Json> jobs; bool group_created = false; };
Task<WizardResult> image_add_wizard(GtkWidget *parent, ClientPtr api, std::string group, std::string file);

// ---- Drivers ----
Task<bool> driver_properties(GtkWidget *parent, ClientPtr api, Json package, bool editable);
Task<bool> add_to_driver_group(GtkWidget *parent, ClientPtr api, std::vector<Json> packages, std::vector<std::string> groups);
Task<bool> new_driver_group(GtkWidget *parent, ClientPtr api);
Task<std::string> driver_group_properties(GtkWidget *parent, ClientPtr api, Json group, bool editable); // its name, or empty: nothing saved
Task<bool> add_packages(GtkWidget *parent, ClientPtr api, std::string group, std::vector<Json> packages);
std::string describe_filters(const Json &filters);
Task<WizardResult> driver_add_wizard(GtkWidget *parent, ClientPtr api, std::string file);
Task<WizardResult> driver_pack_wizard(GtkWidget *parent, ClientPtr api, std::string file);

// ---- Computers and the rest ----
Task<bool> computer_add_wizard(GtkWidget *parent, ClientPtr api);
Task<bool> computer_properties(GtkWidget *parent, ClientPtr api, Json computer, bool editable, bool unattend);
Task<Outcome> delete_computers(GtkWidget *parent, ClientPtr api, std::vector<Json> computers);
Task<Outcome> approve_devices(GtkWidget *parent, ClientPtr api, std::optional<std::vector<Json>> devices); // none: all of them
Task<Outcome> reject_devices(GtkWidget *parent, ClientPtr api, std::vector<Json> devices);
void show_device(GtkWidget *parent, Json device);
Task<bool> new_multicast(GtkWidget *parent, ClientPtr api, std::vector<Json> images);
Task<bool> wds_migration_wizard(GtkWidget *parent, ClientPtr api, bool admin);
Task<std::string> crop_picture(GtkWidget *parent, std::string file, std::string account); // error text, or empty
void show_about(GtkWidget *parent);

} // namespace sds
