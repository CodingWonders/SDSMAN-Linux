// Pieces that several dialogs use.
#pragma once
#include "iris.h"
#include "dialogs.h"

// A file of this computer, which is uploaded, or a path on the server.
class SourcePicker {
public:
    SourcePicker(Widget parent, ClientPtr api, std::string pattern, const std::string &localCaption, const std::string &serverCaption = {});
    ~SourcePicker();
    Widget form() const { return box_.form; }
    struct Source { std::string path, uploadId; };
    Task<Source> resolve();       // uploads the file when it was not yet
    void keep() { uploads_.clear(); } // the server took the upload
    std::string localFile() const { return trim(ui::textOf(local_)); }
    std::string shown() const;
private:
    ui::Box box_;
    ClientPtr api_;
    Widget local_, server_ = nullptr;
    std::string uploadedFile_;
    Strings uploads_; // deleted from the server when nothing used them
};

class Wizard {
public:
    explicit Wizard(const std::string &title);
    ui::Dialog dialog;
    enum { Stay = -1, Finish = -2 };
    ui::Box &page(const std::string &title, const std::string &subtitle = {}); // fill it and call done()
    std::function<Task<int>(int page)> next; // the page to show, Stay or Finish
    std::function<void(int page)> shown;
    std::function<std::string(int page)> nextText; // "" is the usual text
    int runPage = -1, donePage = -1; // the ones without a way back
    void go(int page);
    int current() const { return page_; }
    Task<bool> run();
    // Follows a job on the run page and then shows the last page.
    void follow(ClientPtr api, Json *job, std::function<void()> finished);
    void showJob(const Json &job);
    void runPageWidgets(ui::Box &box, const std::string &note);
    void setProgress(const std::string &text, int percent);
    void setNote(const std::string &note); // the text under the progress
private:
    struct Page { ui::Box box; std::string title, subtitle; };
    std::vector<std::unique_ptr<Page>> pages_;
    Widget title_, subtitle_, back_, stack_, stage_ = nullptr, note_ = nullptr;
    std::unique_ptr<ui::ProgressBar> bar_;
    int page_ = 0;
};

// Explicit and inherited permissions
class AclPanel {
public:
    AclPanel(Widget parent, bool editable);
    Widget form() const { return box_.form; }
    void set(const Json &acl);
    Json get() const;
    bool dirty = false;
private:
    void show();
    ui::Box box_;
    std::vector<Json> entries_;
    std::unique_ptr<ui::Table> table_;
    Widget identity_ = nullptr, inherit_, inherited_;
    ui::Combo access_, type_;
    int serial_ = 0;
};

// Filters of an image or a driver group
class FilterPanel {
public:
    FilterPanel(Widget parent, const Strings &types, bool editable);
    Widget form() const { return box_.form; }
    void set(const Json &filters);
    Json get() const { return Json(filters_); }
    bool dirty = false;
private:
    void show();
    Task<> edit(int index);
    ui::Box box_;
    Strings types_;
    bool editable_;
    Json::Array filters_;
    std::unique_ptr<ui::Table> table_;
};
Task<Json> filterDialog(Json filter, Strings types, bool editable);

// A choice of an unattend file: keeps what the server has, a new file or none.
class UnattendField {
public:
    UnattendField(Widget parent, bool editable, std::function<Task<std::optional<std::string>>()> current = {});
    Widget form() const { return box_.form; }
    bool dirty = false;
    std::string xml;      // of the file that was chosen
    bool has = false;
    void show(bool present, const std::string &name = {});
private:
    ui::Box box_;
    Widget text_, remove_ = nullptr, view_;
    std::shared_ptr<ui::Pocket> pocket_;
    std::function<Task<std::optional<std::string>>()> current_;
};
std::string readXmlFile(const std::string &path); // throws when it is not XML
std::string prettyXml(const std::string &xml);
bool badFileName(const std::string &name); // for Windows
// Runs work on every item; throws the failures, and keeps in items those that failed.
Task<> runAll(std::vector<Json> &items, bool &changed, std::string nameField, std::function<Task<>(Json)> work);
Widget fill(Widget child); // attached to all sides of its form
void jsonPage(ui::Tabs &tabs, const Json &value);
void attachPage(Widget form); // a column at the top of its tab page
// A dialog with OK, Apply and Cancel. save returns after everything was stored.
void applyButtons(ui::Dialog &dialog, bool admin, std::shared_ptr<bool> saved, std::function<Task<>()> save);
