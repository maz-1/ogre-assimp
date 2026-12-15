#pragma once

#include <type_traits>
#include <utility>

namespace Ogre_Assimp
{
    template <typename F>
    class ScopeExit
    {
        F mFn;
        bool mActive = true;

    public:
        explicit ScopeExit(F&& fn) noexcept(std::is_nothrow_move_constructible<F>::value)
            : mFn(std::move(fn))
        {
        }

        explicit ScopeExit(const F& fn)
            : mFn(fn)
        {
        }

        ScopeExit(ScopeExit&& other) noexcept(std::is_nothrow_move_constructible<F>::value)
            : mFn(std::move(other.mFn)), mActive(other.mActive)
        {
            other.mActive = false;
        }

        ScopeExit(const ScopeExit&) = delete;
        ScopeExit& operator=(const ScopeExit&) = delete;
        ScopeExit& operator=(ScopeExit&&) = delete;

        ~ScopeExit()
        {
            if(mActive)
                mFn();
        }

        void release() noexcept { mActive = false; }
    };

    template <typename F>
    ScopeExit<typename std::decay<F>::type> makeScopeExit(F&& fn)
    {
        return ScopeExit<typename std::decay<F>::type>(std::forward<F>(fn));
    }
} // namespace Ogre_Assimp
