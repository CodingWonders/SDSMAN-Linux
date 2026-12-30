// Pages of the main window.
#pragma once
#include "dialogs.h"

struct Context {
    ClientPtr api;
    bool admin = false;
    std::function<void(std::string key)> navigate;
    std::function<void(Json groups)> imageGroupsChanged, driverGroupsChanged;
    std::function<void()> connectionFailed;
};
using ContextPtr = std::shared_ptr<Context>;

class Page : public std::enable_shared_from_this<Page> {
public:
    virtual ~Page() = default;
    Widget form = nullptr;
    void create(Widget parent);      // makes the widgets and loads the data
    void destroy();
    virtual Strings topics() { return {}; }
    virtual int pollSeconds() { return 15; }
    virtual bool alwaysPoll() { return false; }
    bool canRefresh() const { return waiting_ == 0; }
    virtual bool hasEdits() { return false; } // that would be lost
    virtual Task<> saveEdits() { co_return; }
    Task<> refresh();                // live update
    void reload() { run([this] { return load(); }); }

    explicit Page(ContextPtr c) : context(std::move(c)), api(context->api) {}

protected:
    enum Need { Anytime = 0, Selection = 1, Single = 2, Admin = 4 };
    using Work = std::function<Task<>()>;

    virtual void build(ui::Box &content) = 0;
    virtual Task<> load() = 0;
    virtual Task<> loadLive() { return load(); }
    virtual void selectionChanged() {}
    void heading(const std::string &text);
    void selectionHeading(const std::string &noun);
    Widget action(const std::string &text, Work work, int need = Anytime);
    void widget(const std::function<Widget(Widget)> &create); // in the side bar
    void useTable(ui::Table &table);                          // its selection decides which actions can be used
    void updateActions();
    void run(Work work);
    void status(const std::string &text, ui::Tone tone = ui::Tone::Good);
    // Waits for work of the server; leaves the coroutine when the page was closed meanwhile.
    template <class T> Task<T> wait(Task<T> task) {
        T value = co_await std::move(task);
        if (!form) throw Cancelled();
        co_return value;
    }
    Task<> wait(Task<> task);
    Task<> batch(std::vector<Json> items, std::function<std::string(const Json &)> name, std::function<Task<>(Json)> work, std::string done);
    Task<std::vector<Json>> trackJobs(std::vector<Json> jobs, std::string title);
    Task<> addImages(std::string group);
    Task<> addComputer();
    Task<> addDrivers(bool pack);
    Task<> createTransmission();
    Task<> downloadJobFile(Json job, std::string name);

    ContextPtr context;
    ClientPtr api;
    ui::Table *table = nullptr;

private:
    struct Button { Widget widget; int need; };
    ui::Box side_;
    Widget status_ = nullptr, selection_ = nullptr;
    Widget content_ = nullptr;
    int sideWidth_ = 150, statusHeight_ = 24;
    void layout();
    std::string noun_;
    std::vector<Button> buttons_;
    int waiting_ = 0, statusCount_ = 0;
    bool passingError_ = false;
};
using PagePtr = std::shared_ptr<Page>;
PagePtr createPage(const std::string &key, ContextPtr context);
std::string itemText(size_t count, const std::string &what, const std::string &detail = {});
std::string askAbout(const std::string &question, const Strings &names, const std::string &note = {});
