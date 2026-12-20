/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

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
#ifndef DVD_ALLOCATION_TRACKER_H_
#define DVD_ALLOCATION_TRACKER_H_

#include "EngineConfig.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <type_traits>

#if defined(_DEBUG) || defined(_PROFILE)
#define DVD_ALLOCATION_TRACKING 1
#else
#define DVD_ALLOCATION_TRACKING 0
#endif

#if DVD_ALLOCATION_TRACKING && !defined(DIVIDE_ASAN_REQUESTED) && !defined(DVD_ALLOCATION_OBSERVER_DISABLED)
#define DVD_ALLOCATION_GLOBAL_OBSERVER 1
#else
#define DVD_ALLOCATION_GLOBAL_OBSERVER 0
#endif

namespace Divide
{
    class Kernel;
    class GFXDevice;
    class TaskPool;
    struct Task;
    struct DebugInterface;

    namespace RenderSmokeTest
    {
        struct AllocationTrackerSmokeAccess;
    }

    namespace Attorney
    {
        class AllocationTrackerKernel;
        class AllocationTrackerGFX;
        class AllocationTrackerTaskPool;
        class AllocationTrackerSmoke;
        class AllocationTrackerTest;
    }

    namespace Memory
    {
        [[nodiscard]] constexpr bool IsAllocationTrackingEnabled() noexcept
        {
            return DVD_ALLOCATION_TRACKING != 0;
        }

        [[nodiscard]] constexpr bool HasGlobalNewObserver() noexcept
        {
            return DVD_ALLOCATION_GLOBAL_OBSERVER != 0;
        }

#if DVD_ALLOCATION_TRACKING
        // Runtime switch for allocation tracking and its logs. Off by default. Set from debug.enableAllocationTracking
        // in Config/Config.xml or UserData/Config.xml. Smoke runs can request mid-frame allocation reports.
        inline std::atomic<bool> g_runtimeAllocationTrackingEnabled{ false };

        [[nodiscard]] inline bool RuntimeAllocationTrackingEnabled() noexcept
        {
            return g_runtimeAllocationTrackingEnabled.load( std::memory_order_relaxed );
        }

        inline void SetRuntimeAllocationTrackingEnabled( const bool enabled ) noexcept
        {
            g_runtimeAllocationTrackingEnabled.store( enabled, std::memory_order_relaxed );
        }
#else
        // Release has no runtime switch: tracking and its logs are compiled out.
        [[nodiscard]] constexpr bool RuntimeAllocationTrackingEnabled() noexcept
        {
            return false;
        }

        static_assert( !RuntimeAllocationTrackingEnabled(), "Release builds must not enable allocation tracking at runtime" );
#endif

        enum class AllocationOrigin : U8
        {
            GLOBAL_NEW = 0u,
            EASTL_EXTENDED,
            EASTL_ALLOCATOR,
            DVD_ALLOCATOR,
            TASK_QUEUE,
            FRAME_ARENA_SLAB,
            COMMAND_MEMORY,
            ECS_POOL,
            SCRIPT_VM,
            COUNT
        };

        enum class ExternalAllocationOrigin : U8
        {
            IMGUI = 0u,
            VULKAN,
            VMA,
            FONTSTASH,
            JOLT,
            DETOUR,
            PUGIXML,
            COUNT
        };

        enum class AllowReason : U8
        {
            NONE = 0u,
            // Reviewed production exceptions only; each entry requires an owner and call-site comment.
            // Owner: Core/Memory/FrameArena. Used only around arena reset/shrink slab release at a thread's frame-boundary point.
            FRAME_ARENA_SHRINK,
            COUNT
        };

        static_assert( to_base( AllowReason::COUNT ) <= Config::AllocationTracking::MAX_ALLOW_REASONS,
                       "AllowReason::COUNT exceeds Config::AllocationTracking::MAX_ALLOW_REASONS" );

        enum CoverageFailureFlags : U32
        {
            COVERAGE_OK                     = 0u,
            COVERAGE_COUNTER_OVERFLOW       = 1u << 0u,
            COVERAGE_OUTSTANDING_AT_SUSPEND = 1u << 1u,
            COVERAGE_OUTSTANDING_AT_END     = 1u << 2u,
            COVERAGE_MISSING_PRESENT        = 1u << 3u,
            COVERAGE_DUPLICATE_PRESENT      = 1u << 4u,
            COVERAGE_FRAME_END_ABORTED      = 1u << 5u,
            COVERAGE_MINIMIZED_WHILE_ARMED  = 1u << 6u,
            COVERAGE_UNTICKETED_JOIN        = 1u << 7u,
            COVERAGE_LATE_ADMISSION         = 1u << 8u,
            COVERAGE_SESSION_POISONED       = 1u << 9u,
            COVERAGE_INVALID_ALLOW_REASON   = 1u << 10u
        };

        constexpr U16 UNTAGGED_ALLOCATION_TAG = 0u;
        enum class AllocationPhase : U16
        {
            UNATTRIBUTED = UNTAGGED_ALLOCATION_TAG,
            SIMULATION,
            RENDER_RECORDING,
            RENDER_SUBMISSION,
            SCENE_UI,
            EDITOR_UI,
            PRESENTATION,
            VIEW_RECORDING,
            VISIBILITY,
            NODE_PREPARATION,
            DRAW_PACKAGES,
            DRAW_COMMANDS,
            COMMAND_BATCHING,
            POST_PROCESSING,
            COUNT
        };

        constexpr const char* ALLOCATION_COVERAGE_LABEL = "engine_v2";

        struct AllocationBucket
        {
            U64 _count{ 0u };
            U64 _bytes{ 0u };
            U64 _peakRequest{ 0u };
        };

        struct AllocationTagBucket
        {
            U16 _tagId{ UNTAGGED_ALLOCATION_TAG };
            U64 _count{ 0u };
            U64 _bytes{ 0u };
        };

        struct FrameAllocationSnapshot
        {
            U32 _epoch{ 0u };
            bool _valid{ false };
            U32 _failureFlags{ COVERAGE_OK };
            AllocationBucket _disallowed{};
            std::array<AllocationBucket, Config::AllocationTracking::MAX_ALLOW_REASONS> _allowed{};
            std::array<U64, to_base( AllocationOrigin::COUNT )> _originCounts{};
            std::array<AllocationBucket, to_base( ExternalAllocationOrigin::COUNT )> _external{};
            bool _externalOverflow{ false };
            std::array<AllocationTagBucket, Config::AllocationTracking::TAG_TABLE_SIZE> _tagBuckets{};
            AllocationBucket _tagOverflow{};
            U64 _unticketedWaits{ 0u };
            U64 _lateAdmissions{ 0u };
            U32 _presentSegments{ 0u };
            U8 _fixedSteps{ 0u };

            [[nodiscard]] AllocationBucket totalAllowed() const noexcept
            {
                AllocationBucket total{};
                for ( size_t i = 1u; i < _allowed.size(); ++i )
                {
                    const AllocationBucket& bucket = _allowed[i];
                    total._count = ( bucket._count > U64_MAX - total._count ) ? U64_MAX : ( total._count + bucket._count );
                    total._bytes = ( bucket._bytes > U64_MAX - total._bytes ) ? U64_MAX : ( total._bytes + bucket._bytes );
                    if ( bucket._peakRequest > total._peakRequest )
                    {
                        total._peakRequest = bucket._peakRequest;
                    }
                }
                return total;
            }
        };

        [[nodiscard]] constexpr const char* AllocationOriginName( const AllocationOrigin origin ) noexcept
        {
            switch ( origin )
            {
                case AllocationOrigin::GLOBAL_NEW:       return "global_new";
                case AllocationOrigin::EASTL_EXTENDED:   return "eastl_extended";
                case AllocationOrigin::EASTL_ALLOCATOR:  return "eastl_allocator";
                case AllocationOrigin::DVD_ALLOCATOR:    return "dvd_allocator";
                case AllocationOrigin::TASK_QUEUE:       return "task_queue";
                case AllocationOrigin::FRAME_ARENA_SLAB: return "frame_arena_slab";
                case AllocationOrigin::COMMAND_MEMORY:   return "command_memory";
                case AllocationOrigin::ECS_POOL:         return "ecs_pool";
                case AllocationOrigin::SCRIPT_VM:        return "script_vm";
                case AllocationOrigin::COUNT:            break;
            }
            return "unknown";
        }

        [[nodiscard]] constexpr const char* ExternalAllocationOriginName( const ExternalAllocationOrigin origin ) noexcept
        {
            switch ( origin )
            {
                case ExternalAllocationOrigin::IMGUI:     return "imgui";
                case ExternalAllocationOrigin::VULKAN:    return "vulkan";
                case ExternalAllocationOrigin::VMA:       return "vma";
                case ExternalAllocationOrigin::FONTSTASH: return "fontstash";
                case ExternalAllocationOrigin::JOLT:      return "jolt";
                case ExternalAllocationOrigin::DETOUR:    return "detour";
                case ExternalAllocationOrigin::PUGIXML:   return "pugixml";
                case ExternalAllocationOrigin::COUNT:     break;
            }
            return "unknown";
        }

        [[nodiscard]] constexpr const char* AllowReasonName( const AllowReason reason ) noexcept
        {
            switch ( reason )
            {
                case AllowReason::NONE:  return "none";
                case AllowReason::FRAME_ARENA_SHRINK: return "frame_arena_shrink";
                case AllowReason::COUNT: break;
            }
            return "unknown";
        }

        [[nodiscard]] constexpr const char* CoverageFailureToken( const U32 flags ) noexcept
        {
            if ( flags == COVERAGE_OK )                           { return "none"; }
            if ( ( flags & COVERAGE_SESSION_POISONED ) != 0u )    { return "session_poisoned"; }
            if ( ( flags & COVERAGE_OUTSTANDING_AT_SUSPEND ) != 0u ) { return "outstanding_at_suspend"; }
            if ( ( flags & COVERAGE_OUTSTANDING_AT_END ) != 0u )  { return "outstanding_at_end"; }
            if ( ( flags & COVERAGE_MINIMIZED_WHILE_ARMED ) != 0u ) { return "minimized_while_armed"; }
            if ( ( flags & COVERAGE_FRAME_END_ABORTED ) != 0u )   { return "frame_end_aborted"; }
            if ( ( flags & COVERAGE_MISSING_PRESENT ) != 0u )     { return "missing_present_segment"; }
            if ( ( flags & COVERAGE_DUPLICATE_PRESENT ) != 0u )   { return "duplicate_present_segment"; }
            if ( ( flags & COVERAGE_UNTICKETED_JOIN ) != 0u )     { return "unticketed_join"; }
            if ( ( flags & COVERAGE_LATE_ADMISSION ) != 0u )      { return "late_admission"; }
            if ( ( flags & COVERAGE_COUNTER_OVERFLOW ) != 0u )    { return "counter_overflow"; }
            if ( ( flags & COVERAGE_INVALID_ALLOW_REASON ) != 0u ) { return "invalid_allow_reason"; }
            return "unknown";
        }

#if DVD_ALLOCATION_TRACKING

        namespace Detail
        {
            struct ThreadAllocationContext
            {
                U32 _epoch{ 0u };
                U16 _tag{ UNTAGGED_ALLOCATION_TAG };
                AllowReason _reason{ AllowReason::NONE };
                U8 _seamDepth{ 0u };
            };

            static_assert( sizeof( ThreadAllocationContext ) <= 16u, "ThreadAllocationContext must stay <= 16 bytes" );
            static_assert( std::is_trivially_destructible_v<ThreadAllocationContext>, "ThreadAllocationContext must be trivially destructible" );

            extern thread_local ThreadAllocationContext g_threadAllocContext;

            void RecordHeapRequestSlow( AllocationOrigin origin, size_t bytes ) noexcept;
            void RecordHeapRequestOverflowSlow( AllocationOrigin origin ) noexcept;
            void RecordExternalRequestSlow( ExternalAllocationOrigin origin, size_t bytes, U32 scope ) noexcept;

            U32 BeginMidFrameTracking() noexcept;
            void SuspendMidFrameTracking() noexcept;
            void MarkMinimizedWhileArmed() noexcept;
            FrameAllocationSnapshot EndMidFrameTracking( bool frameEndOk, U8 fixedSteps ) noexcept;
            void StoreLastSnapshot( const FrameAllocationSnapshot& snapshot ) noexcept;
            [[nodiscard]] FrameAllocationSnapshot GetLastSnapshot() noexcept;
            [[nodiscard]] bool IsSessionPoisoned() noexcept;

            [[nodiscard]] bool BeginPresentationResume( ThreadAllocationContext& savedOut ) noexcept;
            void EndPresentationResume( const ThreadAllocationContext& saved ) noexcept;

            [[nodiscard]] bool AcquireTicket( U32 expectedEpoch ) noexcept;
            void RetireTicket() noexcept;
            void RecordUnticketedWait() noexcept;
            [[nodiscard]] U8 ValidAllowReasonCount() noexcept;
            void RecordInvalidAllowReason() noexcept;

            void ResetSessionForTest() noexcept;
            void SetDisallowedBytesForTest( U64 bytes ) noexcept;
            void SetValidAllowReasonCountForTest( U8 count ) noexcept;
        } // namespace Detail

        FORCE_INLINE void RecordHeapRequest( const AllocationOrigin origin, const size_t bytes ) noexcept
        {
            const Detail::ThreadAllocationContext& tls = Detail::g_threadAllocContext;
            if ( tls._epoch == 0u || tls._seamDepth != 0u ) [[likely]]
            {
                return;
            }
            Detail::RecordHeapRequestSlow( origin, bytes );
        }

        FORCE_INLINE void RecordHeapRequestOverflow( const AllocationOrigin origin ) noexcept
        {
            const Detail::ThreadAllocationContext& tls = Detail::g_threadAllocContext;
            if ( tls._epoch == 0u || tls._seamDepth != 0u ) [[likely]]
            {
                return;
            }
            Detail::RecordHeapRequestOverflowSlow( origin );
        }

        FORCE_INLINE void RecordExternalRequest( const ExternalAllocationOrigin origin, const size_t bytes, const U32 scope = 0u ) noexcept
        {
            if ( Detail::g_threadAllocContext._epoch == 0u ) [[likely]]
            {
                return;
            }
            Detail::RecordExternalRequestSlow( origin, bytes, scope );
        }

        class ScopedHeapSeam final
        {
        public:
            explicit ScopedHeapSeam( const AllocationOrigin origin, const size_t bytes ) noexcept
            {
                Detail::ThreadAllocationContext& tls = Detail::g_threadAllocContext;
                if ( tls._epoch != 0u ) [[unlikely]]
                {
                    if ( tls._seamDepth == 0u )
                    {
                        Detail::RecordHeapRequestSlow( origin, bytes );
                    }
                    if ( tls._seamDepth < U8_MAX ) [[likely]]
                    {
                        ++tls._seamDepth;
                        _incremented = true;
                    }
                }
            }

            ~ScopedHeapSeam() noexcept
            {
                if ( _incremented ) [[unlikely]]
                {
                    --Detail::g_threadAllocContext._seamDepth;
                }
            }

            ScopedHeapSeam( const ScopedHeapSeam& ) = delete;
            ScopedHeapSeam& operator=( const ScopedHeapSeam& ) = delete;
            ScopedHeapSeam( ScopedHeapSeam&& ) = delete;
            ScopedHeapSeam& operator=( ScopedHeapSeam&& ) = delete;

        private:
            bool _incremented{ false };
        };

        class ScopedAllowHeapAllocation final
        {
        public:
            explicit ScopedAllowHeapAllocation( const AllowReason reason ) noexcept
            {
                Detail::ThreadAllocationContext& tls = Detail::g_threadAllocContext;
                if ( tls._epoch != 0u ) [[unlikely]]
                {
                    _previous = tls._reason;
                    _active = true;
                    tls._reason = reason;
                    if ( reason == AllowReason::NONE ||
                         to_base( reason ) >= Detail::ValidAllowReasonCount() )
                    {
                        Detail::RecordInvalidAllowReason();
                    }
                }
            }

            ~ScopedAllowHeapAllocation() noexcept
            {
                if ( _active ) [[unlikely]]
                {
                    Detail::g_threadAllocContext._reason = _previous;
                }
            }

            ScopedAllowHeapAllocation( const ScopedAllowHeapAllocation& ) = delete;
            ScopedAllowHeapAllocation& operator=( const ScopedAllowHeapAllocation& ) = delete;
            ScopedAllowHeapAllocation( ScopedAllowHeapAllocation&& ) = delete;
            ScopedAllowHeapAllocation& operator=( ScopedAllowHeapAllocation&& ) = delete;

        private:
            AllowReason _previous{ AllowReason::NONE };
            bool _active{ false };
        };

        class ScopedAllocationTag final
        {
        public:
            explicit ScopedAllocationTag( const U16 tagId ) noexcept
            {
                Detail::ThreadAllocationContext& tls = Detail::g_threadAllocContext;
                if ( tls._epoch != 0u ) [[unlikely]]
                {
                    _previous = tls._tag;
                    _active = true;
                    tls._tag = tagId;
                }
            }

            explicit ScopedAllocationTag( const AllocationPhase phase ) noexcept
                : ScopedAllocationTag( to_base( phase ) )
            {
            }

            ~ScopedAllocationTag() noexcept
            {
                if ( _active ) [[unlikely]]
                {
                    Detail::g_threadAllocContext._tag = _previous;
                }
            }

            ScopedAllocationTag( const ScopedAllocationTag& ) = delete;
            ScopedAllocationTag& operator=( const ScopedAllocationTag& ) = delete;
            ScopedAllocationTag( ScopedAllocationTag&& ) = delete;
            ScopedAllocationTag& operator=( ScopedAllocationTag&& ) = delete;

        private:
            U16 _previous{ UNTAGGED_ALLOCATION_TAG };
            bool _active{ false };
        };

#else // DVD_ALLOCATION_TRACKING

        FORCE_INLINE void RecordHeapRequest( AllocationOrigin, size_t ) noexcept {}
        FORCE_INLINE void RecordHeapRequestOverflow( AllocationOrigin ) noexcept {}
        FORCE_INLINE void RecordExternalRequest( ExternalAllocationOrigin, size_t, U32 = 0u ) noexcept {}

        class ScopedHeapSeam final
        {
        public:
            explicit ScopedHeapSeam( AllocationOrigin, size_t ) noexcept {}
            ~ScopedHeapSeam() noexcept = default;
            ScopedHeapSeam( const ScopedHeapSeam& ) = delete;
            ScopedHeapSeam& operator=( const ScopedHeapSeam& ) = delete;
            ScopedHeapSeam( ScopedHeapSeam&& ) = delete;
            ScopedHeapSeam& operator=( ScopedHeapSeam&& ) = delete;
        };

        class ScopedAllowHeapAllocation final
        {
        public:
            explicit ScopedAllowHeapAllocation( AllowReason ) noexcept {}
            ~ScopedAllowHeapAllocation() noexcept = default;
            ScopedAllowHeapAllocation( const ScopedAllowHeapAllocation& ) = delete;
            ScopedAllowHeapAllocation& operator=( const ScopedAllowHeapAllocation& ) = delete;
            ScopedAllowHeapAllocation( ScopedAllowHeapAllocation&& ) = delete;
            ScopedAllowHeapAllocation& operator=( ScopedAllowHeapAllocation&& ) = delete;
        };

        class ScopedAllocationTag final
        {
        public:
            explicit ScopedAllocationTag( U16 ) noexcept {}
            explicit ScopedAllocationTag( AllocationPhase ) noexcept {}
            ~ScopedAllocationTag() noexcept = default;
            ScopedAllocationTag( const ScopedAllocationTag& ) = delete;
            ScopedAllocationTag& operator=( const ScopedAllocationTag& ) = delete;
            ScopedAllocationTag( ScopedAllocationTag&& ) = delete;
            ScopedAllocationTag& operator=( ScopedAllocationTag&& ) = delete;
        };

#endif // DVD_ALLOCATION_TRACKING

    } // namespace Memory

    namespace Attorney
    {
        class AllocationTrackerKernel
        {
            static U32 BeginMidFrameTracking() noexcept
            {
#if DVD_ALLOCATION_TRACKING
                return Memory::Detail::BeginMidFrameTracking();
#else
                return 0u;
#endif
            }

            static void SuspendMidFrameTracking() noexcept
            {
#if DVD_ALLOCATION_TRACKING
                Memory::Detail::SuspendMidFrameTracking();
#endif
            }

            static void MarkMinimizedWhileArmed() noexcept
            {
#if DVD_ALLOCATION_TRACKING
                Memory::Detail::MarkMinimizedWhileArmed();
#endif
            }

            static Memory::FrameAllocationSnapshot EndMidFrameTracking( const bool frameEndOk, const U8 fixedSteps ) noexcept
            {
#if DVD_ALLOCATION_TRACKING
                return Memory::Detail::EndMidFrameTracking( frameEndOk, fixedSteps );
#else
                (void)frameEndOk;
                (void)fixedSteps;
                return {};
#endif
            }

            static void StoreLastSnapshot( const Memory::FrameAllocationSnapshot& snapshot ) noexcept
            {
#if DVD_ALLOCATION_TRACKING
                Memory::Detail::StoreLastSnapshot( snapshot );
#else
                (void)snapshot;
#endif
            }

            static Memory::FrameAllocationSnapshot GetLastSnapshot() noexcept
            {
#if DVD_ALLOCATION_TRACKING
                return Memory::Detail::GetLastSnapshot();
#else
                return {};
#endif
            }

            static bool IsSessionPoisoned() noexcept
            {
#if DVD_ALLOCATION_TRACKING
                return Memory::Detail::IsSessionPoisoned();
#else
                return false;
#endif
            }

            friend class Divide::Kernel;
            friend struct Divide::DebugInterface;
            friend class AllocationTrackerTest;
        };

        class AllocationTrackerGFX
        {
            class ScopedPresentationResume final
            {
            public:
                ScopedPresentationResume() noexcept
                {
#if DVD_ALLOCATION_TRACKING
                    _active = Memory::Detail::BeginPresentationResume( _saved );
#endif
                }

                ~ScopedPresentationResume() noexcept
                {
#if DVD_ALLOCATION_TRACKING
                    if ( _active )
                    {
                        Memory::Detail::EndPresentationResume( _saved );
                    }
#endif
                }

                ScopedPresentationResume( const ScopedPresentationResume& ) = delete;
                ScopedPresentationResume& operator=( const ScopedPresentationResume& ) = delete;
                ScopedPresentationResume( ScopedPresentationResume&& ) = delete;
                ScopedPresentationResume& operator=( ScopedPresentationResume&& ) = delete;

            private:
#if DVD_ALLOCATION_TRACKING
                Memory::Detail::ThreadAllocationContext _saved{};
                bool _active{ false };
#endif
            };

            friend class Divide::GFXDevice;
            friend class AllocationTrackerTest;
        };

        class AllocationTrackerTaskPool
        {
            [[nodiscard]] static U32 CurrentThreadEpoch() noexcept
            {
#if DVD_ALLOCATION_TRACKING
                return Memory::Detail::g_threadAllocContext._epoch;
#else
                return 0u;
#endif
            }

            [[nodiscard]] static U16 CurrentThreadTag() noexcept
            {
#if DVD_ALLOCATION_TRACKING
                return Memory::Detail::g_threadAllocContext._tag;
#else
                return Memory::UNTAGGED_ALLOCATION_TAG;
#endif
            }

            [[nodiscard]] static bool AcquireTicket( const U32 expectedEpoch ) noexcept
            {
#if DVD_ALLOCATION_TRACKING
                return Memory::Detail::AcquireTicket( expectedEpoch );
#else
                (void)expectedEpoch;
                return false;
#endif
            }

            static void RetireTicket() noexcept
            {
#if DVD_ALLOCATION_TRACKING
                Memory::Detail::RetireTicket();
#endif
            }

            static void RecordUnticketedWait() noexcept
            {
#if DVD_ALLOCATION_TRACKING
                Memory::Detail::RecordUnticketedWait();
#endif
            }

            class ScopedTaskExecution final
            {
            public:
                explicit ScopedTaskExecution( const U32 epoch, const U16 tag, const bool ticketActive, const bool enabled = true ) noexcept
#if DVD_ALLOCATION_TRACKING
                    : _enabled( enabled )
#endif
                {
#if DVD_ALLOCATION_TRACKING
                    if ( _enabled )
                    {
                        _saved = Memory::Detail::g_threadAllocContext;
                        Memory::Detail::g_threadAllocContext = ticketActive
                            ? Memory::Detail::ThreadAllocationContext{ epoch, tag, Memory::AllowReason::NONE, 0u }
                            : Memory::Detail::ThreadAllocationContext{};
                    }
#else
                    (void)epoch;
                    (void)tag;
                    (void)ticketActive;
                    (void)enabled;
#endif
                }

                void clearToUntracked() noexcept
                {
#if DVD_ALLOCATION_TRACKING
                    if ( _enabled )
                    {
                        Memory::Detail::g_threadAllocContext = Memory::Detail::ThreadAllocationContext{};
                    }
#endif
                }

                ~ScopedTaskExecution() noexcept
                {
#if DVD_ALLOCATION_TRACKING
                    if ( _enabled )
                    {
                        Memory::Detail::g_threadAllocContext = _saved;
                    }
#endif
                }

                ScopedTaskExecution( const ScopedTaskExecution& ) = delete;
                ScopedTaskExecution& operator=( const ScopedTaskExecution& ) = delete;
                ScopedTaskExecution( ScopedTaskExecution&& ) = delete;
                ScopedTaskExecution& operator=( ScopedTaskExecution&& ) = delete;

            private:
#if DVD_ALLOCATION_TRACKING
                Memory::Detail::ThreadAllocationContext _saved{};
                bool _enabled{ true };
#endif
            };

            class ScopedParallelForHelperTicket final
            {
            public:
                explicit ScopedParallelForHelperTicket( const U32 callerEpoch, const U16 callerTag ) noexcept
                {
#if DVD_ALLOCATION_TRACKING
                    _saved = Memory::Detail::g_threadAllocContext;
                    if ( callerEpoch != 0u && Memory::Detail::AcquireTicket( callerEpoch ) )
                    {
                        _admitted = true;
                        Memory::Detail::g_threadAllocContext = Memory::Detail::ThreadAllocationContext{
                            callerEpoch, callerTag, Memory::AllowReason::NONE, 0u
                        };
                    }
                    else
                    {
                        Memory::Detail::g_threadAllocContext = Memory::Detail::ThreadAllocationContext{};
                    }
#else
                    (void)callerEpoch;
                    (void)callerTag;
#endif
                }

                ~ScopedParallelForHelperTicket() noexcept
                {
#if DVD_ALLOCATION_TRACKING
                    if ( _admitted )
                    {
                        Memory::Detail::RetireTicket();
                    }
                    Memory::Detail::g_threadAllocContext = _saved;
#endif
                }

                ScopedParallelForHelperTicket( const ScopedParallelForHelperTicket& ) = delete;
                ScopedParallelForHelperTicket& operator=( const ScopedParallelForHelperTicket& ) = delete;
                ScopedParallelForHelperTicket( ScopedParallelForHelperTicket&& ) = delete;
                ScopedParallelForHelperTicket& operator=( ScopedParallelForHelperTicket&& ) = delete;

            private:
#if DVD_ALLOCATION_TRACKING
                Memory::Detail::ThreadAllocationContext _saved{};
                bool _admitted{ false };
#endif
            };

            friend class Divide::TaskPool;
            friend class AllocationTrackerTest;
        };

        class AllocationTrackerSmoke
        {
            class ScopedUntracked final
            {
            public:
                ScopedUntracked() noexcept
                {
#if DVD_ALLOCATION_TRACKING
                    _saved = Memory::Detail::g_threadAllocContext;
                    Memory::Detail::g_threadAllocContext = Memory::Detail::ThreadAllocationContext{};
#endif
                }

                ~ScopedUntracked() noexcept
                {
#if DVD_ALLOCATION_TRACKING
                    Memory::Detail::g_threadAllocContext = _saved;
#endif
                }

                ScopedUntracked( const ScopedUntracked& ) = delete;
                ScopedUntracked& operator=( const ScopedUntracked& ) = delete;
                ScopedUntracked( ScopedUntracked&& ) = delete;
                ScopedUntracked& operator=( ScopedUntracked&& ) = delete;

            private:
#if DVD_ALLOCATION_TRACKING
                Memory::Detail::ThreadAllocationContext _saved{};
#endif
            };

            friend struct Divide::RenderSmokeTest::AllocationTrackerSmokeAccess;
            friend class AllocationTrackerTest;
        };
    } // namespace Attorney
} // namespace Divide

#endif //DVD_ALLOCATION_TRACKER_H_
