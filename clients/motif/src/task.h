// Coroutine tasks that always run on the Xt thread. Blocking work goes to background().
#pragma once
#include <atomic>
#include <coroutine>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <thread>
#include <utility>

// Runs fn on the Xt thread; can be called from any thread.
void postToMain(std::function<void()> fn);
// Runs fn on the Xt thread after a delay; only from the Xt thread.
void runLater(unsigned long ms, std::function<void()> fn);

struct Cancelled : std::exception {
    const char *what() const noexcept override { return "Cancelled"; }
};
using CancelFlag = std::shared_ptr<std::atomic<bool>>;
inline CancelFlag newCancel() { return std::make_shared<std::atomic<bool>>(false); }

namespace detail {
struct FinalAwaiter {
    bool await_ready() noexcept { return false; }
    template <class P> std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) noexcept {
        auto next = h.promise().next;
        return next ? next : std::noop_coroutine();
    }
    void await_resume() noexcept {}
};
struct PromiseBase {
    std::coroutine_handle<> next;
    std::exception_ptr error;
    std::suspend_always initial_suspend() noexcept { return {}; }
    FinalAwaiter final_suspend() noexcept { return {}; }
    void unhandled_exception() { error = std::current_exception(); }
};
template <class T> struct Promise : PromiseBase {
    std::optional<T> value;
    std::coroutine_handle<Promise> get_return_object() { return std::coroutine_handle<Promise>::from_promise(*this); }
    template <class U> void return_value(U &&v) { value.emplace(std::forward<U>(v)); }
    T take() { if (error) std::rethrow_exception(error); return std::move(*value); }
};
template <> struct Promise<void> : PromiseBase {
    std::coroutine_handle<Promise> get_return_object() { return std::coroutine_handle<Promise>::from_promise(*this); }
    void return_void() {}
    void take() { if (error) std::rethrow_exception(error); }
};
} // namespace detail

template <class T = void> class [[nodiscard]] Task {
public:
    using promise_type = detail::Promise<T>;
    Task(std::coroutine_handle<promise_type> h) : h_(h) {}
    Task(Task &&o) noexcept : h_(std::exchange(o.h_, nullptr)) {}
    Task(const Task &) = delete;
    Task &operator=(const Task &) = delete;
    ~Task() { if (h_) h_.destroy(); }
    bool await_ready() const noexcept { return false; }
    std::coroutine_handle<> await_suspend(std::coroutine_handle<> next) { h_.promise().next = next; return h_; }
    T await_resume() { return h_.promise().take(); }
private:
    std::coroutine_handle<promise_type> h_;
};

struct Detached {
    struct promise_type {
        Detached get_return_object() { return {}; }
        std::suspend_never initial_suspend() noexcept { return {}; }
        std::suspend_never final_suspend() noexcept { return {}; }
        void return_void() {}
        void unhandled_exception();
    };
};
// Starts a coroutine lambda. The lambda, with its captures, lives as long as the coroutine.
template <class F> Detached spawn(F f) { co_await f(); }

namespace detail {
template <class F, class R> struct Background {
    F fn;
    std::optional<R> result;
    std::exception_ptr error;
    explicit Background(F f) : fn(std::move(f)) {}
    bool await_ready() { return false; }
    void await_suspend(std::coroutine_handle<> h) {
        std::thread([this, h] {
            try { result.emplace(fn()); } catch (...) { error = std::current_exception(); }
            postToMain([h] { h.resume(); });
        }).detach();
    }
    R await_resume() { if (error) std::rethrow_exception(error); return std::move(*result); }
};
struct Delay {
    unsigned long ms;
    bool await_ready() { return false; }
    void await_suspend(std::coroutine_handle<> h) { runLater(ms, [h] { h.resume(); }); }
    void await_resume() {}
};
} // namespace detail

// Runs a blocking function (that returns a value) on its own thread.
template <class F> auto background(F f) -> Task<decltype(f())> {
    detail::Background<F, decltype(f())> work(std::move(f));
    co_return co_await work;
}
inline detail::Delay delay(unsigned long ms) { return {ms}; }

// A value that a coroutine waits for, such as the answer of a dialog.
template <class T> struct Answer {
    std::optional<T> value;
    std::coroutine_handle<> waiting;
    void set(T v) {
        if (value) return;
        value.emplace(std::move(v));
        if (auto h = std::exchange(waiting, nullptr)) runLater(0, [h] { h.resume(); });
    }
    bool await_ready() { return value.has_value(); }
    void await_suspend(std::coroutine_handle<> h) { waiting = h; }
    T await_resume() { return *value; }
};
