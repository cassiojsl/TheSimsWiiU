// TS_THREAD_LOCAL(type, name[, initial value]): a thread's own variable. thread_local, except on
// the Wii U, whose programs (RPX) can't hold thread-local storage: there each thread's copy is
// found by the thread (ThreadLocal below). For a variable inside a function; at namespace scope
// use ts::ThreadLocal<T> and .get() on the Wii U.
// (A type with a comma in it needs a `using` first: the macro would split it.)
#pragma once

#if defined(__WIIU__)

#include <coreinit/thread.h>

#include <cstdio>
#include <cstdlib>
#include <new>

namespace ts {

template <class T>
class ThreadLocal {
public:
    constexpr ThreadLocal() : init_() {}
    constexpr explicit ThreadLocal(T init) : init_(init) {}

    T &get()
    {
        const void *me = OSGetCurrentThread();
        for (Slot &s : slots_)
            if (__atomic_load_n(&s.thread, __ATOMIC_ACQUIRE) == me)
                return *s.value;
        while (__atomic_test_and_set(&lock_, __ATOMIC_ACQUIRE)) {
        }
        T *made = nullptr;
        for (Slot &s : slots_)
            if (!s.thread) {
                made = new (std::malloc(sizeof(T))) T(init_);
                s.value = made;
                __atomic_store_n(&s.thread, me, __ATOMIC_RELEASE);
                break;
            }
        __atomic_clear(&lock_, __ATOMIC_RELEASE);
        if (!made) {   // more threads than slots: they share the last (never seen: the game has a dozen)
            std::fputs("ThreadLocal: out of slots\n", stderr);
            return *slots_[kSlots - 1].value;
        }
        return *made;
    }

private:
    struct Slot {
        const void *thread = nullptr;
        T *value = nullptr;
    };
    static constexpr int kSlots = 64;
    Slot slots_[kSlots] = {};
    bool lock_ = false;
    T init_;
};

} // namespace ts

#define TS_THREAD_LOCAL(type, name, ...)                                                                              \
    static ::ts::ThreadLocal<type> name##_tls_{ __VA_ARGS__ };                                                         \
    type &name = name##_tls_.get()

#else

#define TS_THREAD_LOCAL(type, name, ...) thread_local type name{ __VA_ARGS__ }

#endif
