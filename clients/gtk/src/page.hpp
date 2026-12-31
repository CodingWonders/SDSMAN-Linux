// SPDX-License-Identifier: GPL-3.0-or-later
// What every page of the console shares: header bar, actions, search, loading and errors.
#pragma once
#include "grid.hpp"

namespace sds {

// Items dragged from a page to a group of the sidebar.
struct Drag {
    std::function<bool(const std::string &key)> accepts;
    std::function<void(const std::string &key, bool copy)> drop;
};

struct Context {
    SessionPtr session;
    bool admin = false;
    std::function<void(const std::string &key)> navigate;
    std::function<void(const Json::Array &)> image_groups_changed, driver_groups_changed;
    std::function<void()> connection_failed;
    std::optional<Drag> drag;
    ClientPtr api() const { return session->client; }
    const std::string &host() const { return session->client->endpoint.host; }
};
using ContextPtr = std::shared_ptr<Context>;

inline const std::string ImageGroupKey = "ImageGroup:", DriverGroupKey = "DriverGroup:";

enum class Need { Nothing, Any, One }; // of the selection

struct Action {
    std::string id, text;
    const char *icon;
    Need need;
    bool admin;
    std::string accel;
    std::function<Task<>()> run;
    bool primary = false, danger = false;
};

class Page : public Part {
public:
    Page(ContextPtr ctx, const std::string &title);
    ~Page() override;

    virtual std::vector<std::string> topics() const { return {}; }
    virtual int poll_seconds() const { return 15; }
    virtual bool always_poll() const { return false; }
    virtual bool can_refresh() const { return waiting_ == 0; }
    void reload();       // with a spinner, and errors shown
    Task<> refresh();    // by itself: quiet
    virtual bool unsaved() const { return false; } // edits that closing the page would lose
    void focus_list();
    void activated();    // shown by the shell
    bool closed = false; // taken out of the shell
    GtkWidget *slot;     // under the header bar, for the banner of the shell

protected:
    ContextPtr ctx;
    std::vector<std::unique_ptr<Grid>> grids;
    ClientPtr api() const { return ctx->api(); }
    bool admin() const { return ctx->admin; }

    virtual Task<> load() { co_return; }
    virtual Task<> load_live() { return load(); }
    virtual void selection_changed() {}

    // Building, in this order: actions, then content.
    void add_action(Action a) { actions_.push_back(std::move(a)); }
    // noun: of [Items] <noun>.Selected; label for one action bar per page.
    void finish(GtkWidget *content, Grid *main = nullptr, const std::string &noun = "");
    void add_search(const std::string &placeholder, std::function<void(const std::string &)> changed);
    void add_bar(GtkWidget *w); // under the header bar
    void set_subtitle(const std::string &text);
    void set_title(const std::string &text);
    Grid *add_grid(std::unique_ptr<Grid> g) { grids.push_back(std::move(g)); return grids.back().get(); }
    void enable(const std::string &id, bool on);
    void relabel(const std::string &id, const std::string &text, const char *icon);
    void update_actions();
    void run(std::function<Task<>()> work); // an action: busy, with its errors shown
    GtkWidget *action_button(const std::string &id, const char *css = nullptr);

    void notify(const std::string &text) { toast(toasts_, text); }
    void failed(const std::exception &e) override;
    // Does something to each item, one after the other, then loads again and says what happened.
    Task<> batch(std::vector<Json> items, std::function<std::string(const Json &)> name, std::function<Task<>(const Json &)> work, std::string done);
    Task<Json> track(Json job, std::string title); // null: goes on in the background
    Task<std::vector<Json>> track_all(std::vector<Json> jobs, std::string title);
    Task<> download_job(Json job, std::string name);

    // Shared flows.
    Task<> add_images(std::string group, std::string file = "");
    Task<> add_computer();
    Task<> add_drivers(std::string file = "");
    Task<> add_driver_pack(std::string file = "");
    Task<> new_transmission();
    void drag_packages(Grid *grid, const std::string &except);

    GtkWidget *header;
    AdwToolbarView *view;

private:
    std::vector<Action> actions_;
    GtkWidget *toasts_, *title_, *spinner_, *error_, *error_label_, *menu_button_, *bar_ = nullptr, *bar_label_ = nullptr, *bar_box_ = nullptr, *bar_more_ = nullptr;
    GtkWidget *search_bar_ = nullptr, *search_entry_ = nullptr;
    GSimpleActionGroup *group_;
    GMenu *context_menu_, *page_menu_;
    Grid *main_ = nullptr;
    std::string noun_;
    int waiting_ = 0;
    guint spinner_delay_ = 0;
    bool stale_error_ = false;
    void begin_wait();
    void end_wait();
    void build_menus();
    void show_error(const std::string &text);
    Task<> attempt(std::function<Task<>()> work, bool loading);
};

// The question for a list of things: "Delete these 3 images?" and their names.
std::string ask_about(const std::string &question, const std::vector<std::string> &names, const std::string &note = "");
Json job_result(const Json &job); // resultJson, read
const char *job_css(const Json &job);
Task<> stop_if_failed(std::vector<std::string> failures, size_t total);

// Columns that show one member of the row.
Column text_column(const std::string &title, const std::string &member, bool mono = false, bool expand = false);
Column date_column(const std::string &title, const std::string &member);
Column number_column(const std::string &title, const std::string &member);
std::vector<std::string> names_in(const std::vector<Json> &items, const std::string &member);

using PagePtr = Held<Page>;
PagePtr make_page(const std::string &key, ContextPtr ctx);
Page *image_groups_page(ContextPtr),
    *images_page(ContextPtr, const std::string &), *drivers_page(ContextPtr), *driver_groups_page(ContextPtr), *driver_group_page(ContextPtr, const std::string &),
    *computers_page(ContextPtr), *pending_page(ContextPtr), *client_logs_page(ContextPtr);

} // namespace sds
