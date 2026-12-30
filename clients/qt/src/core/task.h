// A small coroutine type for the asynchronous code of the program.
//
// Task<T> is lazy and is awaited by exactly one other coroutine; spawn() starts one from ordinary
// code. A member coroutine of a QObject remembers that object: when the object is gone by the time
// the coroutine would go on, the whole chain is destroyed instead of resumed, so a page or a dialog
// can be deleted while a request is on its way. All of this runs on the GUI thread; only the work
// given to runInThread() does not.
#pragma once

#include <QCoreApplication>
#include <QObject>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>

#include <concepts>
#include <coroutine>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

/// Thrown out of an awaited call that the user cancelled.
class Cancelled : public std::exception
{
public:
    const char *what() const noexcept override { return "cancelled"; }
};

namespace task_detail
{
struct PromiseBase {
    PromiseBase() = default;
    PromiseBase(const PromiseBase &) = delete;
    PromiseBase &operator=(const PromiseBase &) = delete;

    std::coroutine_handle<> self;
    PromiseBase *parent = nullptr;
    QPointer<const QObject> context;
    bool hasContext = false;
    std::exception_ptr error;

    bool isOrphan() const
    {
        for (const PromiseBase *p = this; p; p = p->parent) {
            if (p->hasContext && !p->context)
                return true;
        }
        return false;
    }

    void destroyChain()
    {
        PromiseBase *root = this;
        while (root->parent)
            root = root->parent;
        root->self.destroy();
    }

    void bind(const QObject *object)
    {
        context = object;
        hasContext = true;
    }
};

struct FinalAwaiter {
    bool await_ready() const noexcept { return false; }
    template<class P>
    std::coroutine_handle<> await_suspend(std::coroutine_handle<P> finished) const noexcept
    {
        PromiseBase *parent = finished.promise().parent;
        if (!parent)
            return std::noop_coroutine();
        if (parent->isOrphan()) {
            parent->destroyChain();
            return std::noop_coroutine();
        }
        return parent->self;
    }
    void await_resume() const noexcept { }
};

template<class T>
struct ValueStore {
    std::optional<T> value;
    template<class U>
    void return_value(U &&v)
    {
        value.emplace(std::forward<U>(v));
    }
    T take() { return std::move(*value); }
};

template<>
struct ValueStore<void> {
    void return_void() const noexcept { }
    void take() const noexcept { }
};
}

template<class T = void>
class [[nodiscard]] Task
{
public:
    struct promise_type : task_detail::PromiseBase, task_detail::ValueStore<T> {
        promise_type() = default;

        /// Chosen for member coroutines: the first argument is the object. For a lambda it is the
        /// closure, whose type is still incomplete here.
        template<class Self, class... Args>
            requires(requires { sizeof(Self); } && std::derived_from<std::remove_cv_t<Self>, QObject>)
        explicit promise_type(Self &object, Args &...)
        {
            bind(&object);
        }

        Task get_return_object()
        {
            auto handle = std::coroutine_handle<promise_type>::from_promise(*this);
            self = handle;
            return Task(handle);
        }
        std::suspend_always initial_suspend() const noexcept { return {}; }
        task_detail::FinalAwaiter final_suspend() const noexcept { return {}; }
        void unhandled_exception() { error = std::current_exception(); }
    };

    Task(Task &&other) noexcept
        : m_handle(std::exchange(other.m_handle, {}))
    {
    }
    Task &operator=(Task &&other) noexcept
    {
        if (this != &other) {
            if (m_handle)
                m_handle.destroy();
            m_handle = std::exchange(other.m_handle, {});
        }
        return *this;
    }
    Task(const Task &) = delete;
    Task &operator=(const Task &) = delete;
    ~Task()
    {
        if (m_handle)
            m_handle.destroy();
    }

    bool await_ready() const noexcept { return false; }
    template<class P>
    std::coroutine_handle<> await_suspend(std::coroutine_handle<P> awaiting) noexcept
    {
        m_handle.promise().parent = &awaiting.promise();
        return m_handle;
    }
    T await_resume()
    {
        if (m_handle.promise().error)
            std::rethrow_exception(m_handle.promise().error);
        return m_handle.promise().take();
    }

private:
    explicit Task(std::coroutine_handle<promise_type> handle)
        : m_handle(handle)
    {
    }
    std::coroutine_handle<promise_type> m_handle;
};

/// Result of an operation that ends in a callback. Copies share the same operation.
template<class T = void>
class Completion
{
    struct State {
        task_detail::ValueStore<T> store;
        std::exception_ptr error;
        bool done = false;
        task_detail::PromiseBase *waiter = nullptr;
        std::function<void()> abandoned;
    };

public:
    Completion()
        : m_state(std::make_shared<State>())
    {
    }

    /// Runs when nobody waits for the result any more.
    void onAbandoned(std::function<void()> handler) { m_state->abandoned = std::move(handler); }

    bool isDone() const { return m_state->done; }

    template<class... V>
    void complete(V &&...value) const
    {
        if (m_state->done)
            return;
        if constexpr (sizeof...(V) > 0)
            m_state->store.return_value(std::forward<V>(value)...);
        finish();
    }

    void fail(std::exception_ptr error) const
    {
        if (m_state->done)
            return;
        m_state->error = std::move(error);
        finish();
    }

    class Awaiter
    {
    public:
        explicit Awaiter(std::shared_ptr<State> state)
            : m_state(std::move(state))
        {
        }
        Awaiter(const Awaiter &) = delete;
        Awaiter &operator=(const Awaiter &) = delete;
        ~Awaiter()
        {
            m_state->waiter = nullptr;
            if (!m_state->done && m_state->abandoned)
                std::exchange(m_state->abandoned, {})();
        }
        bool await_ready() const noexcept { return m_state->done; }
        template<class P>
        void await_suspend(std::coroutine_handle<P> awaiting) noexcept
        {
            m_state->waiter = &awaiting.promise();
        }
        T await_resume()
        {
            if (m_state->error)
                std::rethrow_exception(m_state->error);
            return m_state->store.take();
        }

    private:
        std::shared_ptr<State> m_state;
    };

    Awaiter operator co_await() const { return Awaiter(m_state); }

private:
    void finish() const
    {
        m_state->done = true;
        m_state->abandoned = {};
        // Always from the event loop: the callback that ended the operation has returned by then, so
        // the coroutine may delete its sender or open a dialog.
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [state = m_state] {
                task_detail::PromiseBase *waiter = std::exchange(state->waiter, nullptr);
                if (!waiter)
                    return;
                if (waiter->isOrphan())
                    waiter->destroyChain();
                else
                    waiter->self.resume();
            },
            Qt::QueuedConnection);
    }

    std::shared_ptr<State> m_state;
};

namespace task_detail
{
struct Detached {
    struct promise_type : PromiseBase {
        Detached get_return_object()
        {
            self = std::coroutine_handle<promise_type>::from_promise(*this);
            return {};
        }
        std::suspend_never initial_suspend() const noexcept { return {}; }
        std::suspend_never final_suspend() const noexcept { return {}; }
        void return_void() const noexcept { }
        void unhandled_exception() const noexcept { }
    };
};

inline Detached runDetached(Task<void> task)
{
    try {
        co_await task;
    } catch (const std::exception &e) {
        qWarning("Unhandled error of a background task: %s", e.what());
    }
}
}

/// Starts a task from ordinary code. Errors have to be handled inside it.
inline void spawn(Task<void> task)
{
    task_detail::runDetached(std::move(task));
}

/// Shared "please stop" flag of a long operation.
class CancelToken
{
    struct State {
        bool cancelled = false;
        std::vector<std::pair<int, std::function<void()>>> handlers;
        int nextId = 0;
    };

public:
    CancelToken()
        : m_state(std::make_shared<State>())
    {
    }
    bool isCancelled() const { return m_state->cancelled; }
    void cancel() const
    {
        if (std::exchange(m_state->cancelled, true))
            return;
        const auto handlers = std::exchange(m_state->handlers, {});
        for (const auto &handler : handlers)
            handler.second();
    }
    void throwIfCancelled() const
    {
        if (isCancelled())
            throw Cancelled();
    }

    /// Removes its handler when it goes out of scope.
    class Registration
    {
    public:
        Registration(std::shared_ptr<State> state, int id)
            : m_state(std::move(state))
            , m_id(id)
        {
        }
        Registration(const Registration &) = delete;
        Registration &operator=(const Registration &) = delete;
        ~Registration()
        {
            std::erase_if(m_state->handlers, [this](const auto &h) { return h.first == m_id; });
        }

    private:
        std::shared_ptr<State> m_state;
        int m_id;
    };

    [[nodiscard]] Registration onCancel(std::function<void()> handler) const
    {
        const int id = m_state->nextId++;
        m_state->handlers.emplace_back(id, std::move(handler));
        return Registration(m_state, id);
    }

private:
    std::shared_ptr<State> m_state;
};

/// Waits without blocking. Throws Cancelled when the token is cancelled meanwhile.
inline Task<void> delay(int milliseconds, CancelToken token = {})
{
    token.throwIfCancelled();
    Completion<> done;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &timer, [done] { done.complete(); });
    const auto registration = token.onCancel([done] { done.fail(std::make_exception_ptr(Cancelled())); });
    timer.start(milliseconds);
    co_await done;
}

/// Runs blocking work on a worker thread and gives its result, or its exception, back here.
template<class Work>
auto runInThread(Work work) -> Task<std::invoke_result_t<Work>>
{
    using Result = std::invoke_result_t<Work>;
    Completion<Result> done;
    QThreadPool::globalInstance()->start([work = std::move(work), done]() mutable {
        std::exception_ptr error;
        if constexpr (std::is_void_v<Result>) {
            try {
                work();
            } catch (...) {
                error = std::current_exception();
            }
            QMetaObject::invokeMethod(QCoreApplication::instance(), [done, error] {
                if (error)
                    done.fail(error);
                else
                    done.complete();
            }, Qt::QueuedConnection);
        } else {
            std::shared_ptr<Result> result;
            try {
                result = std::make_shared<Result>(work());
            } catch (...) {
                error = std::current_exception();
            }
            QMetaObject::invokeMethod(QCoreApplication::instance(), [done, error, result] {
                if (error)
                    done.fail(error);
                else
                    done.complete(std::move(*result));
            }, Qt::QueuedConnection);
        }
    });
    co_return co_await done;
}
