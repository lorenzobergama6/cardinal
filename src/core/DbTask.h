#pragma once
#include <chrono>
#include <coroutine>
#include <exception>
#include <thread>
#include <utility>

// A single-owner operation. Only the innermost suspended call is polled.
// Nested operations transfer control back to their caller without another frame delay.
class DbTask {
  public:
    struct promise_type;
    using Handle = std::coroutine_handle<promise_type>;

    struct promise_type {
        Handle child{};
        Handle parent{};
        std::exception_ptr error;

        DbTask get_return_object() { return DbTask(Handle::from_promise(*this)); }

        std::suspend_always initial_suspend() noexcept { return {}; }

        void return_void() noexcept {}

        void unhandled_exception() noexcept { error = std::current_exception(); }

        struct Finish : std::suspend_always {
            std::coroutine_handle<> await_suspend(Handle self) noexcept {
                if (auto parent = self.promise().parent) {
                    parent.promise().child = {};
                    return parent;
                }
                return std::noop_coroutine();
            }
        };

        Finish final_suspend() noexcept { return {}; }
    };

    DbTask(DbTask &&other) noexcept : handle(std::exchange(other.handle, {})), started(other.started) {}

    ~DbTask() {
        if (!handle)
            return;
        // Pending ODBC calls still own their argument buffers, even after SQLCancel.
        if (started && !handle.done()) {
            try {
                run();
            } catch (...) {
            }
        }
        handle.destroy();
    }

    bool await_ready() const noexcept { return false; }

    Handle await_suspend(Handle parent) noexcept {
        parent.promise().child = handle;
        handle.promise().parent = parent;
        return handle;
    }

    void await_resume() const {
        if (handle.promise().error)
            std::rethrow_exception(handle.promise().error);
    }

    bool poll() {
        started = true;
        if (!handle.done()) {
            auto current = handle;
            while (current.promise().child)
                current = current.promise().child;
            current.resume();
        }
        if (!handle.done())
            return false;
        await_resume();
        return true;
    }

    void run() {
        while (!poll())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

  private:
    explicit DbTask(Handle h) : handle(h) {}

    Handle handle;
    bool started = false;
};
