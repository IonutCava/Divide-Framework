/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_TASKS_H_
#define DVD_TASKS_H_

#include <cstddef>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace Divide {

class TaskPool;

namespace TaskDetail
{
    template<typename T>
    inline constexpr bool IsStdFunction = false;

    template<typename Signature>
    inline constexpr bool IsStdFunction<std::function<Signature>> = true;

    template<size_t InlineBytes, typename... Args>
    class TaskCallback
    {
      public:
        TaskCallback() noexcept {}
        TaskCallback( std::nullptr_t ) noexcept {}

        template<typename F>
            requires ( !std::is_same_v<std::decay_t<F>, TaskCallback> &&
                       std::is_constructible_v<std::decay_t<F>, F&&> &&
                       std::is_invocable_r_v<void, std::decay_t<F>&, Args...> )
        TaskCallback( F&& callback )
        {
            using Target = std::decay_t<F>;
            if constexpr ( std::is_pointer_v<Target> || std::is_member_pointer_v<Target> ||
                           IsStdFunction<Target> )
            {
                if ( !callback )
                {
                    return;
                }
            }

            if constexpr ( sizeof( Target ) <= InlineBytes && alignof( Target ) <= alignof( void* ) &&
                           std::is_nothrow_move_constructible_v<Target> && std::is_nothrow_destructible_v<Target> )
            {
                store( std::forward<F>( callback ) );
            }
            else
            {
                store( [target = std::make_unique<Target>( std::forward<F>( callback ) )]( Args... args )
                {
                    std::invoke( *target, std::forward<Args>( args )... );
                } );
            }
        }

        TaskCallback( TaskCallback&& other ) noexcept { moveFrom( other ); }

        TaskCallback& operator=( TaskCallback&& other ) noexcept
        {
            if ( this != &other )
            {
                reset();
                moveFrom( other );
            }
            return *this;
        }

        ~TaskCallback() { reset(); }

        [[nodiscard]] explicit operator bool() const noexcept { return _operations != nullptr; }

        void operator()( Args... args )
        {
            if ( _operations == nullptr )
            {
                throw std::bad_function_call{};
            }
            _operations->_invoke( _storage, std::forward<Args>( args )... );
        }

      private:
        struct Operations
        {
            void ( *_invoke )( void*, Args... );
            void ( *_move )( void*, void* ) noexcept;
            void ( *_destroy )( void* ) noexcept;
        };

        template<typename F>
        void store( F&& callback )
        {
            using Target = std::decay_t<F>;
            static_assert( sizeof( Target ) <= InlineBytes && alignof( Target ) <= alignof( void* ) );
            static_assert( std::is_nothrow_move_constructible_v<Target> && std::is_nothrow_destructible_v<Target> );
            static constexpr Operations operations{
                []( void* storage, Args... args )
                {
                    std::invoke( *std::launder( static_cast<Target*>( storage ) ), std::forward<Args>( args )... );
                },
                []( void* from, void* to ) noexcept
                {
                    Target* source = std::launder( static_cast<Target*>( from ) );
                    std::construct_at( static_cast<Target*>( to ), std::move( *source ) );
                    std::destroy_at( source );
                },
                []( void* storage ) noexcept
                {
                    std::destroy_at( std::launder( static_cast<Target*>( storage ) ) );
                }
            };
            std::construct_at( reinterpret_cast<Target*>( _storage ), std::forward<F>( callback ) );
            _operations = &operations;
        }

        void moveFrom( TaskCallback& other ) noexcept
        {
            _operations = std::exchange( other._operations, nullptr );
            if ( _operations != nullptr )
            {
                _operations->_move( other._storage, _storage );
            }
        }

        void reset() noexcept
        {
            if ( const Operations* operations = std::exchange( _operations, nullptr ); operations != nullptr )
            {
                operations->_destroy( _storage );
            }
        }

        alignas( void* ) std::byte _storage[InlineBytes];
        const Operations* _operations{ nullptr };
    };
}

enum class TaskPriority : U8
{
    DONT_CARE = 0,
    DONT_CARE_NO_IDLE, ///< don't run this task while idle or when waiting for other tasks to finish
    HIGH,
    REALTIME, ///< not threaded
    COUNT
};

struct alignas(128) Task
{
    static constexpr U32 INVALID_TASK_ID = Config::MAX_POOLED_TASKS;
    using Body = TaskDetail::TaskCallback<Config::TASK_BODY_INLINE_BYTES, Task&>;

    Body _callback;
    Task* _parent{ nullptr };
    std::atomic_uint _unfinishedJobs{ 0u };
    U32 _globalId{ INVALID_TASK_ID };
#if DVD_ALLOCATION_TRACKING
    U32 _allocEpoch{ 0u };
    U16 _allocTag{ Memory::UNTAGGED_ALLOCATION_TAG };
    std::atomic<U8> _allocTicketActive{ 0u };
#endif
};

static_assert( sizeof( Task ) == 128u, "Task must stay within a single 128-byte aligned slot" );

constexpr auto TASK_NOP = [](Task&) { NOP(); };

[[nodiscard]] bool Finished(const Task& task) noexcept;

}  // namespace Divide

#endif //DVD_TASKS_H_

#include "Task.inl"
