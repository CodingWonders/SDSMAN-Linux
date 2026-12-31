// SPDX-License-Identifier: GPL-3.0-or-later
#include "watcher.hpp"

namespace sds {

static const int WaitSeconds = 15, GraceSeconds = 8;

void Watcher::start() {
    network_ = g_signal_connect(g_network_monitor_get_default(), "network-changed",
                                G_CALLBACK(+[](GNetworkMonitor *, gboolean, gpointer p) { static_cast<Watcher *>(p)->check_now(); }), this);
    spawn([self = shared_from_this()] { return self->run(); });
}

void Watcher::stop() {
    if (stopped_) return;
    stopped_ = true;
    if (network_) g_signal_handler_disconnect(g_network_monitor_get_default(), network_);
    changed = nullptr;
    polled = lost = restored = ended = nullptr;
    wake();
}

void Watcher::set_polling(int seconds, bool always) {
    bool sooner = has_changes_ ? always && !always_ : seconds < poll_;
    poll_ = seconds;
    always_ = always;
    if (sooner && !lost_) wake();
}

void Watcher::check_now() {
    check_now_ = true;
    wake();
}

Task<bool> Watcher::wait(int seconds) {
    wake_ = new_cancel();
    auto w = wake_;
    Deferred<bool> d;
    guint timer = g_timeout_add_seconds_full(G_PRIORITY_DEFAULT, guint(seconds), [](gpointer p) -> gboolean {
        static_cast<Deferred<bool> *>(p)->set(true);
        return G_SOURCE_CONTINUE; // removed below
    }, new Deferred<bool>(d), [](gpointer p) { delete static_cast<Deferred<bool> *>(p); });
    gulong id = g_cancellable_connect(w.get(), G_CALLBACK(+[](GCancellable *, gpointer p) { static_cast<Deferred<bool> *>(p)->set(false); }),
                                      new Deferred<bool>(d), [](gpointer p) { delete static_cast<Deferred<bool> *>(p); });
    bool slept = co_await d;
    g_source_remove(timer);
    g_cancellable_disconnect(w.get(), id);
    co_return slept;
}

Task<> Watcher::run() {
    static const int retry[] = {2, 3, 5, 10, 15};
    int failures = 0;
    while (!stopped_) {
        bool quick = check_now_ || failures > 0;
        check_now_ = false;
        if (!has_changes_ && !quick && !co_await wait(poll_)) continue;
        Json answer;
        int failure = -1;
        wake_ = new_cancel();
        auto w = wake_;
        try {
            if (has_changes_) {
                int seconds = quick ? 0 : always_ ? poll_ : WaitSeconds;
                answer = co_await client_->changes("api/changes" + query("since", token_, "wait", std::to_string(seconds)), w, guint(seconds + GraceSeconds));
            } else {
                co_await client_->send("GET", "api/auth/me", {}, w);
            }
        } catch (const Cancelled &) {
        } catch (const ApiError &e) {
            failure = e.status;
        } catch (const std::exception &) {
            failure = 0;
        }
        if (stopped_) break;
        if (g_cancellable_is_cancelled(w.get())) continue;
        if (failure >= 0) {
            if (failure == 404 && has_changes_) { has_changes_ = false; continue; } // an older server
            failures++;
            // One failure can be chance; the second one, a moment later, is not.
            if (failures >= 2) {
                if (failure == 401 || failure == 403) {
                    if (auto f = ended) f();
                    break;
                }
                lost_ = true;
                if (auto f = lost) f();
            }
            co_await wait(failures < 2 ? 1 : retry[std::min(failures - 2, 4)]);
            continue;
        }
        failures = 0;
        if (lost_) {
            lost_ = false;
            has_changes_ = true; // the server may have been updated meanwhile
            if (auto f = restored) f();
        }
        if (!has_changes_ || answer.null()) {
            if (!quick && polled) { auto f = polled; f(); }
            continue;
        }
        bool first = !has_token_;
        has_token_ = true;
        token_ = answer["token"].str();
        if (first) continue;
        auto topics = answer["changed"].strings();
        if (answer["all"].b() || !topics.empty()) {
            if (auto f = changed) f(topics, answer["all"].b());
        } else if (always_ && !quick && polled) { auto f = polled; f(); }
    }
}

} // namespace sds
