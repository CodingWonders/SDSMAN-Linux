// SPDX-License-Identifier: GPL-3.0-or-later
// Coroutines on the GLib main loop. Everything resumes on the main thread; work that would block
// goes through in_thread().
#pragma once
#include <coroutine>
#include <exception>
#include <functional>
#include <gio/gio.h>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace sds {

// A strong reference to a GObject.
template <class T> class Ref {
    T *p_ = nullptr;

public:
    Ref() = default;
    static Ref take(T *p) { Ref r; r.p_ = p; return r; }
    static Ref keep(T *p) { Ref r; r.p_ = p ? static_cast<T *>(g_object_ref(p)) : nullptr; return r; }
    static Ref sink(T *p) { Ref r; r.p_ = p ? static_cast<T *>(g_object_ref_sink(p)) : nullptr; return r; }
    Ref(const Ref &o) : p_(o.p_ ? static_cast<T *>(g_object_ref(o.p_)) : nullptr) {}
    Ref(Ref &&o) noexcept : p_(std::exchange(o.p_, nullptr)) {}
    Ref &operator=(Ref o) noexcept { std::swap(p_, o.p_); return *this; }
    ~Ref() { if (p_) g_object_unref(p_); }
    T *get() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
};

struct Cancelled : std::runtime_error {
    Cancelled() : std::runtime_error("Cancelled") {}
};

template <class T> class Task;

namespace detail {
struct PromiseBase {
    std::coroutine_handle<> next = std::noop_coroutine();
    std::exception_ptr error;
    struct Final {
        bool await_ready() noexcept { return false; }
        template <class P> std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) noexcept { return h.promise().next; }
        void await_resume() noexcept {}
    };
    std::suspend_always initial_suspend() noexcept { return {}; }
    Final final_suspend() noexcept { return {}; }
    void unhandled_exception() { error = std::current_exception(); }
};
template <class T> struct Promise : PromiseBase {
    std::optional<T> value;
    Task<T> get_return_object();
    template <class U> void return_value(U &&v) { value.emplace(std::forward<U>(v)); }
    T result() { if (error) std::rethrow_exception(error); return std::move(*value); }
};
template <> struct Promise<void> : PromiseBase {
    Task<void> get_return_object();
    void return_void() {}
    void result() { if (error) std::rethrow_exception(error); }
};
} // namespace detail

// A lazy coroutine: runs when awaited, resumes its awaiter when done.
template <class T = void> class [[nodiscard]] Task {
public:
    using promise_type = detail::Promise<T>;
    using Handle = std::coroutine_handle<promise_type>;
    explicit Task(Handle h) : h_(h) {}
    Task(Task &&o) noexcept : h_(std::exchange(o.h_, {})) {}
    Task(const Task &) = delete;
    Task &operator=(Task &&o) noexcept { std::swap(h_, o.h_); return *this; }
    ~Task() { if (h_) h_.destroy(); }
    bool await_ready() const noexcept { return false; }
    std::coroutine_handle<> await_suspend(std::coroutine_handle<> next) noexcept { h_.promise().next = next; return h_; }
    T await_resume() { return h_.promise().result(); }

private:
    Handle h_;
};
template <class T> Task<T> detail::Promise<T>::get_return_object() { return Task<T>(std::coroutine_handle<Promise<T>>::from_promise(*this)); }
inline Task<void> detail::Promise<void>::get_return_object() { return Task<void>(std::coroutine_handle<Promise<void>>::from_promise(*this)); }

struct Detached {
    struct promise_type {
        Detached get_return_object() { return {}; }
        std::suspend_never initial_suspend() noexcept { return {}; }
        std::suspend_never final_suspend() noexcept { return {}; }
        void return_void() {}
        void unhandled_exception() {
            try { throw; }
            catch (const Cancelled &) {}
            catch (const std::exception &e) { g_warning("unhandled: %s", e.what()); }
        }
    };
};

// Starts a coroutine function and lets it run on its own. The function object (and what it
// captured) lives as long as the coroutine.
template <class F> Detached spawn(F f) { co_await f(); }

// A result that arrives later, once. The waiter resumes from the main loop, never from inside set().
template <class T> class Deferred {
    struct State {
        std::optional<T> value;
        std::exception_ptr error;
        std::coroutine_handle<> waiter;
        bool done = false;
    };
    std::shared_ptr<State> s_ = std::make_shared<State>();
    void finish() const {
        s_->done = true;
        if (!s_->waiter) return;
        g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer d) -> gboolean {
            auto s = *static_cast<std::shared_ptr<State> *>(d);
            std::exchange(s->waiter, {}).resume();
            return G_SOURCE_REMOVE;
        }, new std::shared_ptr<State>(s_), [](gpointer d) { delete static_cast<std::shared_ptr<State> *>(d); });
    }

public:
    bool done() const { return s_->done; }
    void set(T v) const { if (!s_->done) { s_->value.emplace(std::move(v)); finish(); } }
    void fail(std::exception_ptr e) const { if (!s_->done) { s_->error = std::move(e); finish(); } }
    auto operator co_await() const {
        struct Awaiter {
            std::shared_ptr<State> s;
            bool await_ready() const { return s->done; }
            void await_suspend(std::coroutine_handle<> h) const { s->waiter = h; }
            T await_resume() const { if (s->error) std::rethrow_exception(s->error); return std::move(*s->value); }
        };
        return Awaiter{s_};
    }
};

inline Task<> sleep_ms(guint ms) {
    Deferred<bool> d;
    g_timeout_add_full(G_PRIORITY_DEFAULT, ms, [](gpointer p) -> gboolean {
        static_cast<Deferred<bool> *>(p)->set(true);
        return G_SOURCE_REMOVE;
    }, new Deferred<bool>(d), [](gpointer p) { delete static_cast<Deferred<bool> *>(p); });
    co_await d;
}

// Awaits any GIO style async call: start(callback, user_data) starts it, the result comes back.
template <class Start> Task<Ref<GAsyncResult>> gio(Start start) {
    Deferred<Ref<GAsyncResult>> d;
    auto *copy = new Deferred<Ref<GAsyncResult>>(d);
    start(+[](GObject *, GAsyncResult *res, gpointer p) {
        std::unique_ptr<Deferred<Ref<GAsyncResult>>> own(static_cast<Deferred<Ref<GAsyncResult>> *>(p));
        own->set(Ref<GAsyncResult>::keep(res));
    }, static_cast<gpointer>(copy));
    co_return co_await d;
}

// Runs a function on a worker thread and resumes with its result.
template <class F, class R = std::invoke_result_t<F>> Task<R> in_thread(F f) {
    using V = std::conditional_t<std::is_void_v<R>, bool, R>;
    struct Job { F f; std::optional<V> value; std::exception_ptr error; };
    auto job = std::make_shared<Job>(Job{std::move(f), {}, {}});
    auto res = co_await gio([&](GAsyncReadyCallback cb, gpointer data) {
        GTask *t = g_task_new(nullptr, nullptr, cb, data);
        g_task_set_task_data(t, new std::shared_ptr<Job>(job), [](gpointer p) { delete static_cast<std::shared_ptr<Job> *>(p); });
        g_task_run_in_thread(t, [](GTask *t, gpointer, gpointer p, GCancellable *) {
            auto &j = **static_cast<std::shared_ptr<Job> *>(p);
            try {
                if constexpr (std::is_void_v<R>) { j.f(); j.value = true; }
                else j.value.emplace(j.f());
            } catch (...) { j.error = std::current_exception(); }
            g_task_return_boolean(t, TRUE);
        });
        g_object_unref(t);
    });
    if (job->error) std::rethrow_exception(job->error);
    if constexpr (!std::is_void_v<R>) co_return std::move(*job->value);
}

// Runs f on the main loop, from any thread.
inline void on_main(std::function<void()> f) {
    g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer p) -> gboolean {
        (*static_cast<std::function<void()> *>(p))();
        return G_SOURCE_REMOVE;
    }, new std::function<void()>(std::move(f)), [](gpointer p) { delete static_cast<std::function<void()> *>(p); });
}

// Takes the message out of a GError and frees it.
inline std::string take_error(GError *&e) {
    std::string s = e ? e->message : "";
    g_clear_error(&e);
    return s;
}

} // namespace sds
