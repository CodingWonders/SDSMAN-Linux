// SPDX-License-Identifier: GPL-3.0-or-later
// Follows what changes on the server (GET api/changes) and whether it can be reached. With a
// server that has no change feed, it asks for a refresh now and then.
#pragma once
#include "api.hpp"

namespace sds {

class Watcher : public std::enable_shared_from_this<Watcher> {
public:
    explicit Watcher(ClientPtr client) : client_(std::move(client)) {}
    std::function<void(const std::vector<std::string> &topics, bool all)> changed;
    std::function<void()> polled, lost, restored, ended;

    void start();
    void stop(); // no callback comes after this
    void set_polling(int seconds, bool always);
    void check_now();
    bool is_lost() const { return lost_; }

private:
    ClientPtr client_;
    std::string token_;
    bool has_token_ = false, has_changes_ = true, check_now_ = false, lost_ = false, always_ = false, stopped_ = false;
    int poll_ = 15;
    Cancel wake_;
    gulong network_ = 0;
    Task<> run();
    Task<bool> wait(int seconds); // false: woken
    void wake() { if (wake_) g_cancellable_cancel(wake_.get()); }
};

} // namespace sds
