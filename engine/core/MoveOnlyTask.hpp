#pragma once

#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace lumora {

#if defined(__cpp_lib_move_only_function) && __cpp_lib_move_only_function >= 202110L
using MoveOnlyTask = std::move_only_function<void()>;
#else
/// Portable move-only void() callable for standard libraries that lack std::move_only_function
/// (such as Android NDK r27 libc++).
class MoveOnlyTask {
public:
    MoveOnlyTask() noexcept = default;
    MoveOnlyTask(std::nullptr_t) noexcept {}
    MoveOnlyTask(MoveOnlyTask&&) noexcept = default;
    MoveOnlyTask& operator=(MoveOnlyTask&&) noexcept = default;
    MoveOnlyTask& operator=(std::nullptr_t) noexcept {
        impl_.reset();
        return *this;
    }
    MoveOnlyTask(const MoveOnlyTask&) = delete;
    MoveOnlyTask& operator=(const MoveOnlyTask&) = delete;

    template <class F, std::enable_if_t<!std::is_same_v<std::decay_t<F>, MoveOnlyTask> &&
                                            std::is_invocable_v<std::decay_t<F>&>,
                                        int> = 0>
    MoveOnlyTask(F&& fn) : impl_(std::make_unique<Model<std::decay_t<F>>>(std::forward<F>(fn))) {}

    explicit operator bool() const noexcept { return static_cast<bool>(impl_); }
    void operator()() {
        if (impl_) impl_->invoke();
    }

private:
    struct Concept {
        virtual ~Concept() = default;
        virtual void invoke() = 0;
    };
    template <class F>
    struct Model final : Concept {
        explicit Model(F&& f) : fn(std::move(f)) {}
        explicit Model(const F& f) : fn(f) {}
        void invoke() override { fn(); }
        F fn;
    };
    std::unique_ptr<Concept> impl_;
};
#endif

} // namespace lumora
