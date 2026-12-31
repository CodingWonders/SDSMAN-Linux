// SPDX-License-Identifier: GPL-3.0-or-later
// The main window: signing in, the sidebar with its pages, the lock screen, and what the
// connection to the server is doing.
#pragma once
#include "dialogs.hpp"
#include "page.hpp"
#include "prefs.hpp"
#include "watcher.hpp"
#include <map>

namespace sds {

class Window : public Part {
public:
    explicit Window(GtkApplication *app);
    ~Window() override;

private:
    AdwApplicationWindow *window_;
    GtkWidget *stack_;
    void build(); // every screen, in the current language
    void show_screen(const char *name);
    GAction *action(const char *name, const GVariantType *type, std::function<void(GVariant *)> f);
    void state_action(const char *name, const std::string &value, std::function<void(std::string)> f);
    GMenuModel *main_menu();
    void failed(const std::exception &e) override;

    // Signing in
    Entry server_, port_, user_, password_;
    Switch https_, remember_;
    Combo method_;
    GtkWidget *sign_in_form_, *sign_in_button_, *sign_in_status_, *sign_in_spinner_;
    bool busy_ = false, saved_ = false;
    std::string saved_for_;
    GtkWidget *build_sign_in();
    void show_sign_in();
    void update_sign_in();
    void set_status(const std::string &text);
    void look_for_saved();
    std::optional<Endpoint> typed_endpoint() const;
    Task<> sign_in_pressed();
    Task<SessionPtr> connect(Endpoint e, AuthMode mode, std::optional<Credential> c); // asks about the certificate, once
    Task<bool> ask_trust(Endpoint e, UntrustedCertificate problem);
    Task<> remember(Endpoint e, std::string user, std::string password);

    // The session
    SessionPtr session_;
    ContextPtr context_;
    std::string unlock_user_, how_;
    void signed_in(SessionPtr s);
    Task<> sign_out_now();
    Task<bool> may_leave(); // asks about edits that are not saved
    Task<> look_for_wds();
    Task<> migrate();
    Task<> close_window();
    bool closing_ = false;

    // The sidebar
    struct Entry_ { std::string key, text, tip; GtkWidget *row; };
    std::vector<Entry_> entries_;
    GtkWidget *split_, *list_, *content_, *server_title_, *account_button_, *avatar_, *big_avatar_, *account_name_, *account_role_, *account_server_, *remove_picture_, *banner_;
    std::string drop_key_;
    bool drop_copy_ = false, filling_ = false;
    GtkWidget *build_main();
    GtkWidget *build_account_menu();
    GtkWidget *nav_row(const std::string &key, const std::string &text, const char *icon, const std::string &section, bool child);
    void set_groups(const std::string &parent, const std::string &prefix, const char *icon, std::vector<std::pair<std::string, std::string>> groups);
    void set_image_groups(const Json::Array &groups);
    void set_driver_groups(const Json::Array &groups);
    Task<> load_groups();
    void navigate(const std::string &key);
    void accept_drags();
    void show_picture();
    Task<> choose_picture(std::string file);

    // The pages
    std::map<std::string, PagePtr> pages_;
    std::string current_;
    Page *page() const;
    void show_page(const std::string &key);
    void close_page(const std::string &key);
    void close_pages();

    // What changes on the server
    enum class Connection { Fine, Lost, Restored, Ended } connection_ = Connection::Fine;
    std::shared_ptr<Watcher> watcher_;
    bool page_stale_ = false, tree_stale_ = false, refreshing_ = false;
    gint64 refresh_after_ = 0;
    guint refresh_timer_ = 0, banner_timer_ = 0;
    void start_watching();
    void stop_watching();
    void changed(const std::vector<std::string> &topics, bool all);
    void refresh_when_possible();
    Task<> refresh_now();
    void show_connection(Connection c);
    void check_connection();
    bool idle_screen() const; // no dialog, nothing in progress

    // The lock
    bool locked_ = false;
    gint64 last_input_ = 0;
    guint idle_timer_ = 0;
    double pointer_x_ = -1, pointer_y_ = -1;
    Entry lock_password_;
    GtkWidget *lock_avatar_, *lock_account_, *lock_status_, *lock_button_, *lock_sign_out_;
    GtkWidget *build_lock();
    void watch_input();
    void lock();
    void unlocked();
    void update_lock();
    Task<> unlock();
    Task<SessionPtr> sign_in_again();
};

} // namespace sds
