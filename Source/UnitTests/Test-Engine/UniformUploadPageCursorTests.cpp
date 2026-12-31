// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/BufferLocks.h"
#include "Platform/Video/Headers/GPUCompletionGuard.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/DescriptorSets.h"
#include "Platform/Video/RenderBackend/OpenGL/Buffers/Headers/glRetiredBlocks.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/glFenceUtils.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkSwapChain.h"
#include "Platform/Video/Shaders/Headers/ShaderDataUploader.h"

namespace Divide
{
    namespace Attorney
    {
        class UniformBlockUploaderTestAccess
        {
        public:
            static void Apply( const UniformData& uniforms, const std::span<const UniformBlockUploader::BlockMember> members,
                               const std::span<Byte> destination, UniformUploadSnapshotState& snapshot )
            {
                UniformBlockUploader::ApplyUniformData( uniforms, members, destination, snapshot );
            }

            static DescriptorSetBinding* FindBinding( DescriptorSet& set, const U8 slot, U8& hint )
            {
                return UniformBlockUploader::FindBinding( set, slot, hint );
            }
        };
    }

    TEST_CASE( "Uniform member lookup preserves partial writes and all equal hashes", "[renderer][uniform-upload]" )
    {
        using BlockMember = UniformBlockUploader::BlockMember;
        std::array<BlockMember, 5u> members{};
        for ( size_t i = 0u; i < members.size(); ++i )
        {
            members[i]._nameHash = i == 3u ? 30u : ( i + 1u ) * 10u;
            members[i]._offset = i * 8u;
            members[i]._size = 8u;
        }
        std::array<Byte, 40u> bytes{};
        UniformUploadSnapshotState snapshot;
        snapshot.markUploaded();

        UniformData data;
        const U32 value = 123456u;
        data.set( 30u, PushConstantType::UINT, value );
        data.set( 5u, PushConstantType::UINT, value );
        data.set( 60u, PushConstantType::UINT, value );
        Attorney::UniformBlockUploaderTestAccess::Apply( data, members, bytes, snapshot );
        CHECK( snapshot.needsUpload() );
        std::array<Byte, 40u> expected{};
        std::memcpy( expected.data() + 16u, &value, sizeof( value ) );
        std::memcpy( expected.data() + 24u, &value, sizeof( value ) );
        CHECK( bytes == expected );
        snapshot.markUploaded();
        Attorney::UniformBlockUploaderTestAccess::Apply( data, members, bytes, snapshot );
        CHECK_FALSE( snapshot.needsUpload() );

        UniformData arrayData;
        const std::array<U32, 2u> values{ 7u, 9u };
        arrayData.set( 10u, PushConstantType::UINT, values.data(), values.size() );
        arrayData.set( 50u, PushConstantType::UINT, value );
        arrayData.set( 20u, PushConstantType::COUNT, value );
        arrayData.set( 0u, PushConstantType::UINT, value );
        Attorney::UniformBlockUploaderTestAccess::Apply( arrayData, members, bytes, snapshot );
        std::memcpy( expected.data(), values.data(), sizeof( values ) );
        std::memcpy( expected.data() + 32u, &value, sizeof( value ) );
        CHECK( bytes == expected );
        snapshot.markUploaded();
        Attorney::UniformBlockUploaderTestAccess::Apply( data, {}, bytes, snapshot );
        CHECK_FALSE( snapshot.needsUpload() );
    }

    TEST_CASE( "Uniform binding index hints recover after descriptor replacement and reordering", "[renderer][uniform-upload]" )
    {
        DescriptorSet set{};
        U8 hint = U8_MAX;
        using Access = Attorney::UniformBlockUploaderTestAccess;
        constexpr U8 imageSlot = to_base( PerDrawSlot::IMAGE_0 );
        constexpr U8 storageSlot = to_base( PerDrawSlot::SSBO_0 );
        CHECK( Access::FindBinding( set, imageSlot, hint ) == nullptr );
        CHECK( hint == U8_MAX );
        set._bindingCount = 3u;
        set._bindings[0]._slot = to_base( PerDrawSlot::TEX_2 );
        set._bindings[1]._slot = imageSlot;
        set._bindings[2]._slot = storageSlot;
        CHECK( Access::FindBinding( set, imageSlot, hint ) == &set._bindings[1] );
        CHECK( hint == 1u );
        CHECK( Access::FindBinding( set, imageSlot, hint ) == &set._bindings[1] );
        eastl::swap( set._bindings[0], set._bindings[1] );
        CHECK( Access::FindBinding( set, imageSlot, hint ) == &set._bindings[0] );
        CHECK( hint == 0u );
        CHECK( Access::FindBinding( set, storageSlot, hint ) == &set._bindings[2] );
        CHECK( hint == 2u );
        set = {};
        CHECK( Access::FindBinding( set, imageSlot, hint ) == nullptr );
        CHECK( hint == U8_MAX );
        set._bindingCount = MAX_BINDINGS_PER_DESCRIPTOR_SET;
        for ( U8 slot = 0u; slot < MAX_BINDINGS_PER_DESCRIPTOR_SET; ++slot )
        {
            set._bindings[slot]._slot = slot;
        }
        constexpr U8 lastSlot = MAX_BINDINGS_PER_DESCRIPTOR_SET - 1u;
        CHECK( Access::FindBinding( set, lastSlot, hint ) == &set._bindings[lastSlot] );
        CHECK( hint == lastSlot );
    }

    namespace
    {
        // Runs `_onWait` in the middle of a wait, in place of what other threads may do then.
        class TestRangeLockManager final : public LockManager
        {
        public:
            bool _failWait{ true };
            bool _failedBefore{ false };
            U32 _waitCount{ 0u };
            U32 _issuedCommandWaits{ 0u };
            mutable U32 _reservationWaits{ 0u };
            std::chrono::milliseconds _reservationLimit{ std::chrono::seconds( 60 ) };
            std::function<void()> _onWait{};
            std::function<void()> _beforeReservationWait{};
            std::function<void()> _afterReservationWait{};

            [[nodiscard]] static bool IsFree( const SyncObjectHandle& handle )
            {
                LockGuard<Mutex> r_lock( s_bufferLockLock );
                return s_bufferLockPool[handle._id]._ptr->_frameNumber == SyncObject::INVALID_FRAME_NUMBER;
            }

            [[nodiscard]] static U32 Waiters( const SyncObjectHandle& handle )
            {
                LockGuard<Mutex> r_lock( s_bufferLockLock );
                return s_bufferLockPool[handle._id]._waiters;
            }

        protected:
            bool waitForSyncObject( SyncObject& sync, const BufferRange<>& range, const bool failedBefore ) override
            {
                ++_waitCount;
                _failedBefore = failedBefore;
                if ( _onWait )
                {
                    _onWait();
                }
                return !_failWait && LockManager::waitForSyncObject( sync, range, failedBefore );
            }

            bool waitForIssuedCommands( const BufferRange<>& range ) override
            {
                ++_issuedCommandWaits;
                return !_failWait && LockManager::waitForIssuedCommands( range );
            }

            bool waitForReservation( const SyncObjectHandle& handle, const bool failedBefore ) override
            {
                if ( _beforeReservationWait )
                {
                    _beforeReservationWait();
                }
                const bool placed = LockManager::waitForReservation( handle, failedBefore );
                if ( _afterReservationWait )
                {
                    _afterReservationWait();
                }
                return placed;
            }

            // Only a wait that is ready to block asks for its limit.
            std::chrono::milliseconds reservationWaitLimit() const noexcept override
            {
                ++_reservationWaits;
                return _reservationLimit;
            }
        };

        struct TestLockedBuffer final : LockableBuffer
        {
            TestLockedBuffer()
            {
                auto manager = std::make_unique<TestRangeLockManager>();
                _manager = manager.get();
                _manager->_failWait = false;
                _lockManager = MOV( manager );
            }

            TestRangeLockManager* _manager{ nullptr };
        };
    }

    TEST_CASE( "A transient uniform upload failure recovers and resets the failure streak", "[renderer][uniform-upload]" )
    {
        UniformUploadFailurePolicy policy;

        policy.beginFrame();
        CHECK( policy.onFailure( UniformUploadResult::ALLOCATION_FAILED ) );
        CHECK_FALSE( policy.onFailure( UniformUploadResult::ALLOCATION_FAILED ) );
        CHECK( policy.endFrame() );
        CHECK( policy.consecutiveFailureFrames() == 1u );
        CHECK_FALSE( policy.recovered() );

        policy.beginFrame();
        CHECK_FALSE( policy.onFailure( UniformUploadResult::ALLOCATION_FAILED ) );
        CHECK( policy.endFrame() );
        CHECK( policy.consecutiveFailureFrames() == 2u );

        policy.beginFrame();
        CHECK( policy.endFrame() );
        CHECK( policy.recovered() );
        CHECK( policy.consecutiveFailureFrames() == 0u );

        policy.beginFrame();
        CHECK( policy.onFailure( UniformUploadResult::ALLOCATION_FAILED ) );
        CHECK( policy.endFrame() );
    }

    TEST_CASE( "Sustained uniform upload failures stop the renderer", "[renderer][uniform-upload]" )
    {
        UniformUploadFailurePolicy policy;
        for ( U32 frame = 1u; frame < UniformUploadFailurePolicy::MAX_CONSECUTIVE_FAILURE_FRAMES; ++frame )
        {
            policy.beginFrame();
            DIVIDE_UNUSED( policy.onFailure( UniformUploadResult::ALLOCATION_FAILED ) );
            REQUIRE( policy.endFrame() );
        }

        policy.beginFrame();
        DIVIDE_UNUSED( policy.onFailure( UniformUploadResult::ALLOCATION_FAILED ) );
        CHECK_FALSE( policy.endFrame() );
        CHECK_FALSE( policy.fatal() );
    }

    TEST_CASE( "Uniform upload internal errors stop the renderer immediately", "[renderer][uniform-upload]" )
    {
        UniformUploadFailurePolicy policy;
        policy.beginFrame();
        CHECK_FALSE( policy.onFailure( UniformUploadResult::INTERNAL_ERROR ) );
        CHECK( policy.fatal() );
        CHECK_FALSE( policy.endFrame() );
    }

    TEST_CASE( "Invalid uniform blocks never stop the renderer", "[renderer][uniform-upload]" )
    {
        UniformUploadFailurePolicy policy;
        for ( U32 frame = 0u; frame < UniformUploadFailurePolicy::MAX_CONSECUTIVE_FAILURE_FRAMES * 2u; ++frame )
        {
            policy.beginFrame();
            CHECK_FALSE( policy.onFailure( UniformUploadResult::INVALID_BLOCK ) );
            REQUIRE( policy.endFrame() );
        }
        CHECK( policy.consecutiveFailureFrames() == 0u );
        CHECK_FALSE( policy.fatal() );
    }

    TEST_CASE( "A missing uniform block outranks changed and unchanged commits", "[renderer][uniform-upload]" )
    {
        using enum UniformCommitResult;
        CHECK( CombineUniformCommitResults( UNCHANGED, UNCHANGED ) == UNCHANGED );
        CHECK( CombineUniformCommitResults( UNCHANGED, CHANGED ) == CHANGED );
        CHECK( CombineUniformCommitResults( CHANGED, UNCHANGED ) == CHANGED );
        CHECK( CombineUniformCommitResults( CHANGED, MISSING ) == MISSING );
        CHECK( CombineUniformCommitResults( MISSING, UNCHANGED ) == MISSING );
    }

    TEST_CASE( "A slot handed back after a failed page allocation is reused for the retry", "[renderer][uniform-upload]" )
    {
        UniformUploadPageCursor cursor;
        REQUIRE( cursor.beginFrame( 3u ) );

        const UniformUploadPageCursor::Allocation failed = cursor.reserve();
        REQUIRE( cursor.release( failed, {} ) );

        const UniformUploadPageCursor::Allocation retry = cursor.reserve();
        CHECK( retry._page == failed._page );
        CHECK( retry._slot == failed._slot );
        CHECK( retry._generation > failed._generation );

        const UniformUploadPageCursor::Allocation next = cursor.reserve();
        CHECK( next._page == 0u );
        CHECK( next._slot == 1u );
    }

    TEST_CASE("Uniform upload cursor allocates unique slots across pages", "[renderer][uniform-upload]")
    {
        STATIC_CHECK(UniformUploadPageCursor::SlotsPerPage == 64u);

        UniformUploadPageCursor cursor;
        REQUIRE(cursor.beginFrame(17u));
        constexpr size_t reservationCount = 1301u;

        for (size_t index = 0u; index < reservationCount; ++index)
        {
            CAPTURE(index);
            const UniformUploadPageCursor::Allocation allocation = cursor.reserve();
            CHECK(allocation._page == index / UniformUploadPageCursor::SlotsPerPage);
            CHECK(allocation._slot == to_U16(index % UniformUploadPageCursor::SlotsPerPage));
            CHECK(allocation._generation == 1u);
        }
    }

    TEST_CASE("Uniform snapshots remain unchanged across frames until their data changes", "[renderer][uniform-upload]")
    {
        UniformUploadPageCursor cursor;
        UniformUploadSnapshotState snapshot;
        REQUIRE(cursor.beginFrame(0u));
        CHECK(snapshot.needsUpload());

        const auto first = cursor.reserve();
        snapshot.markUploaded();
        snapshot.markUsed(0u);
        CHECK_FALSE(snapshot.needsUpload());
        REQUIRE(cursor.beginFrame(1u));
        snapshot.markUsed(1u);
        CHECK_FALSE(snapshot.needsUpload());
        CHECK(snapshot.usage()._frames[0]._number == 0u);
        CHECK(snapshot.usage()._frames[1]._number == 1u);
        snapshot.markDirty();
        CHECK(snapshot.needsUpload());
        const auto replacement = cursor.reserve();
        REQUIRE(cursor.release(first, snapshot.usage()));
        CHECK((replacement._page != first._page || replacement._slot != first._slot));
        snapshot.markUploaded();
        snapshot.markUsed(1u);
        CHECK_FALSE(snapshot.needsUpload());
        CHECK_FALSE(snapshot.usage()._frames[0]._valid);
        CHECK(snapshot.usage()._frames[1]._valid);

        REQUIRE(cursor.beginFrame(Config::MAX_FRAMES_IN_FLIGHT));
        const auto beforeFinalConsumer = cursor.reserve();
        CHECK((beforeFinalConsumer._page != first._page || beforeFinalConsumer._slot != first._slot));
        REQUIRE(cursor.beginFrame(Config::MAX_FRAMES_IN_FLIGHT + 1u));
        const auto recycled = cursor.reserve();
        CHECK(recycled._page == first._page);
        CHECK(recycled._slot == first._slot);
        CHECK(recycled._generation != first._generation);
    }

    TEST_CASE("Identical uniform bytes do not dirty an uploaded snapshot", "[renderer][uniform-upload]")
    {
        UniformUploadSnapshotState snapshot;
        std::array<Byte, 4> stored{{ Byte{1u}, Byte{2u}, Byte{3u}, Byte{4u} }};
        const std::array<Byte, 4> equal = stored;
        const std::array<Byte, 4> changed{{ Byte{1u}, Byte{2u}, Byte{9u}, Byte{4u} }};

        snapshot.markUploaded();
        snapshot.markUsed(0u);
        snapshot.updateBytes(stored.data(), equal.data(), equal.size());
        snapshot.markUsed(1u);
        CHECK_FALSE(snapshot.needsUpload());
        CHECK(stored == equal);

        snapshot.updateBytes(stored.data(), changed.data(), changed.size());
        CHECK(snapshot.needsUpload());
        CHECK(stored == changed);
        snapshot.markUploaded();
        snapshot.updateBytes(stored.data(), changed.data(), changed.size());
        CHECK_FALSE(snapshot.needsUpload());
        snapshot.updateBytes(nullptr, nullptr, 0u);
        CHECK_FALSE(snapshot.needsUpload());
    }

    TEST_CASE("Uniform retirement waits for every used frame slot even when frames are skipped", "[renderer][uniform-upload]")
    {
        UniformUploadPageCursor cursor;
        UniformUploadPageCursor::Usage usage;
        REQUIRE(cursor.beginFrame(0u));
        const auto first = cursor.reserve();
        usage.markUsed(0u);
        REQUIRE(cursor.beginFrame(1u));
        usage.markUsed(1u);
        REQUIRE(cursor.release(first, usage));

        REQUIRE(cursor.beginFrame(Config::MAX_FRAMES_IN_FLIGHT + 1u));
        const auto stillInUse = cursor.reserve();
        CHECK((stillInUse._page != first._page || stillInUse._slot != first._slot));
        REQUIRE(cursor.beginFrame(Config::MAX_FRAMES_IN_FLIGHT * 2u));
        const auto recycled = cursor.reserve();
        CHECK(recycled._page == first._page);
        CHECK(recycled._slot == first._slot);
    }

    TEST_CASE("Uniform retirement does not recycle repeated frames or held snapshots", "[renderer][uniform-upload]")
    {
        UniformUploadPageCursor cursor;
        UniformUploadPageCursor::Usage usage;
        REQUIRE(cursor.beginFrame(0u));
        const auto held = cursor.reserve();
        const auto retired = cursor.reserve();
        usage.markUsed(0u);
        REQUIRE(cursor.release(retired, usage));
        REQUIRE(cursor.beginFrame(0u));
        const auto next = cursor.reserve();
        CHECK(next._slot != retired._slot);
        REQUIRE(cursor.beginFrame(1u));
        CHECK_FALSE(cursor.beginFrame(0u));
        REQUIRE(cursor.beginFrame(Config::MAX_FRAMES_IN_FLIGHT));
        const auto recycled = cursor.reserve();
        CHECK(recycled._slot == retired._slot);
        const auto another = cursor.reserve();
        CHECK(another._slot != held._slot);
        CHECK(another._slot != recycled._slot);
    }

    TEST_CASE("Uniform replacements do not wrap an in-flight page", "[renderer][uniform-upload]")
    {
        UniformUploadPageCursor cursor;
        UniformUploadPageCursor::Usage usage;
        REQUIRE(cursor.beginFrame(0u));
        usage.markUsed(0u);
        constexpr size_t count = UniformUploadPageCursor::SlotsPerPage * 2u + 1u;
        std::array<UniformUploadPageCursor::Allocation, count> allocations{};
        for (size_t i = 0u; i < allocations.size(); ++i)
        {
            allocations[i] = cursor.reserve();
            REQUIRE(cursor.release(allocations[i], usage));
            CHECK(allocations[i]._page == i / UniformUploadPageCursor::SlotsPerPage);
            CHECK(allocations[i]._slot == to_U16(i % UniformUploadPageCursor::SlotsPerPage));
        }

        REQUIRE(cursor.beginFrame(Config::MAX_FRAMES_IN_FLIGHT));
        for (size_t i = 0u; i < allocations.size(); ++i)
        {
            const auto reused = cursor.reserve();
            CHECK(reused._generation == 2u);
            CHECK_FALSE(cursor.release(allocations[i], {}));
        }
    }

    TEST_CASE("Uniform allocations reject stale, duplicate, and invalid releases", "[renderer][uniform-upload]")
    {
        UniformUploadPageCursor cursor;
        REQUIRE(cursor.beginFrame(5u));
        const auto first = cursor.reserve();
        REQUIRE(cursor.release(first, {}));
        CHECK_FALSE(cursor.release(first, {}));

        const auto replacement = cursor.reserve();
        CHECK(replacement._page == first._page);
        CHECK(replacement._slot == first._slot);
        CHECK(replacement._generation != first._generation);
        CHECK_FALSE(cursor.release(first, {}));

        UniformUploadPageCursor::Usage future;
        future.markUsed(6u);
        CHECK_FALSE(cursor.release(replacement, future));
        auto invalid = replacement;
        invalid._slot = UniformUploadPageCursor::SlotsPerPage;
        CHECK_FALSE(cursor.release(invalid, {}));
        invalid = replacement;
        invalid._page = SIZE_MAX;
        CHECK_FALSE(cursor.release(invalid, {}));
        REQUIRE(cursor.release(replacement, {}));
    }

    TEST_CASE("Uniform retirement handles maximum frame numbers", "[renderer][uniform-upload]")
    {
        UniformUploadPageCursor cursor;
        UniformUploadPageCursor::Usage usage;
        const U64 previousFrame = U64_MAX - to_U64(Config::MAX_FRAMES_IN_FLIGHT);
        REQUIRE(cursor.beginFrame(previousFrame));
        const auto first = cursor.reserve();
        usage.markUsed(previousFrame);
        REQUIRE(cursor.release(first, usage));
        REQUIRE(cursor.beginFrame(U64_MAX));
        const auto recycled = cursor.reserve();
        CHECK(recycled._page == first._page);
        CHECK(recycled._slot == first._slot);
        CHECK(recycled._generation != first._generation);
        CHECK_FALSE(cursor.beginFrame(previousFrame));
    }

    TEST_CASE("Uniform block uploaders transfer rather than copy ownership", "[renderer][uniform-upload]")
    {
        STATIC_CHECK(std::is_move_constructible_v<UniformBlockUploader>);
        STATIC_CHECK_FALSE(std::is_copy_constructible_v<UniformBlockUploader>);
        STATIC_CHECK_FALSE(std::is_copy_assignable_v<UniformBlockUploader>);
    }

    TEST_CASE("Uniform page strides isolate non-coherent atoms without inflating the bound range", "[renderer][uniform-upload]")
    {
        size_t stride = 0u;
        REQUIRE(UniformUploadArena::CalculateSlotStride(17u, 65536u, 256u, 512u, stride));
        CHECK(stride == 512u);
        REQUIRE(UniformUploadArena::CalculateSlotStride(257u, 65536u, 256u, 1024u, stride));
        CHECK(stride == 1024u);
        REQUIRE(UniformUploadArena::CalculateSlotStride(61u, 65536u, 12u, 20u, stride));
        CHECK(stride == 120u);
        REQUIRE(UniformUploadArena::CalculateSlotStride(65536u, 65536u, 256u, 4096u, stride));
        CHECK(stride == 65536u);
        REQUIRE(UniformUploadArena::CalculateSlotStride(1u, 65536u, 256u, 131072u, stride));
        CHECK(stride == 131072u);
        REQUIRE(UniformUploadArena::CalculateSlotStride(1u, 65536u, 256u, 67108864u, stride));
        CHECK(stride == 67108864u);

        CHECK_FALSE(UniformUploadArena::CalculateSlotStride(65537u, 65536u, 256u, 1u, stride));
        CHECK(stride == 0u);
        CHECK_FALSE(UniformUploadArena::CalculateSlotStride(0u, 65536u, 256u, 1u, stride));
        CHECK_FALSE(UniformUploadArena::CalculateSlotStride(1u, 65536u, 0u, 1u, stride));
        CHECK_FALSE(UniformUploadArena::CalculateSlotStride(1u, 65536u, 256u, 0u, stride));
        CHECK_FALSE(UniformUploadArena::CalculateSlotStride(SIZE_MAX, SIZE_MAX, 2u, 1u, stride));
        CHECK_FALSE(UniformUploadArena::CalculateSlotStride(1u, SIZE_MAX, SIZE_MAX, 2u, stride));
        CHECK_FALSE(UniformUploadArena::CalculateSlotStride(1u, 65536u, 256u, 134217728u, stride));
    }

    TEST_CASE("Buffer range wait failures retain locks for a later retry", "[renderer][uniform-upload][lock-manager]")
    {
        LockableBuffer buffer;
        auto manager = std::make_unique<TestRangeLockManager>();
        TestRangeLockManager* managerPtr = manager.get();
        buffer._lockManager = MOV(manager);
        SyncObjectHandle sync = LockManager::CreateSyncObject(RenderAPI::None);
        REQUIRE(sync._id != SyncObjectHandle::INVALID_SYNC_ID);
        REQUIRE(buffer.lockRange({0u, 128u}, sync));

        CHECK(buffer.waitForLockedRange({128u, 128u}));
        CHECK(managerPtr->_waitCount == 0u);
        CHECK_FALSE(buffer.waitForLockedRange({0u, 64u}));
        CHECK(managerPtr->_waitCount == 1u);
        managerPtr->_failWait = false;
        CHECK(buffer.waitForLockedRange({0u, 64u}));
        CHECK(managerPtr->_waitCount == 2u);
        CHECK(buffer.waitForLockedRange({0u, 64u}));
        CHECK(managerPtr->_waitCount == 2u);
    }

    TEST_CASE("Sync objects and buffers stay usable during a buffer range wait", "[renderer][lock-manager]")
    {
        TestLockedBuffer buffer;
        SyncObjectHandle sync = LockManager::CreateSyncObject(RenderAPI::None);
        REQUIRE(buffer.lockRange({0u, 128u}, sync));

        SyncObjectHandle created{};
        buffer._manager->_onWait = [&]
        {
            // Every call here would deadlock with a lock held across the wait.
            created = LockManager::CreateSyncObject(RenderAPI::None);
            CHECK(buffer.lockRange({256u, 128u}, created));
            LockManager::CleanExpiredSyncObjects(RenderAPI::None, GFXDevice::FrameCount() + Config::MAX_FRAMES_IN_FLIGHT);
            CHECK(created._id != sync._id);
            CHECK_FALSE(TestRangeLockManager::IsFree(sync));
            CHECK(TestRangeLockManager::Waiters(sync) == 1u);
        };
        CHECK(buffer.waitForLockedRange({0u, 128u}));
        CHECK(buffer._manager->_waitCount == 1u);
        CHECK(TestRangeLockManager::IsFree(sync));
        CHECK(TestRangeLockManager::Waiters(sync) == 0u);
    }

    TEST_CASE("A range wait leaves a finished sync object to its next user", "[renderer][lock-manager]")
    {
        TestLockedBuffer first;
        TestLockedBuffer second;
        SyncObjectHandle sync = LockManager::CreateSyncObject(RenderAPI::None);
        REQUIRE(first.lockRange({0u, 128u}, sync));
        REQUIRE(second.lockRange({0u, 128u}, sync));
        REQUIRE(first.waitForLockedRange({0u, 128u}));
        REQUIRE(TestRangeLockManager::IsFree(sync));

        // The freed entry still has the generation the second buffer knows. Another thread takes it during the wait.
        SyncObjectHandle reused{};
        second._manager->_onWait = [&reused] { reused = LockManager::CreateSyncObject(RenderAPI::None); };
        CHECK(second.waitForLockedRange({0u, 128u}));
        CHECK(second._manager->_waitCount == 0u);
        if (reused._id != SyncObjectHandle::INVALID_SYNC_ID)
        {
            CHECK_FALSE(TestRangeLockManager::IsFree(reused));
        }
    }

    TEST_CASE("The last of several range waits releases their sync object", "[renderer][lock-manager]")
    {
        TestLockedBuffer first;
        TestLockedBuffer second;
        SyncObjectHandle sync = LockManager::CreateSyncObject(RenderAPI::None);
        REQUIRE(first.lockRange({0u, 128u}, sync));
        REQUIRE(second.lockRange({0u, 128u}, sync));

        first._manager->_onWait = [&]
        {
            CHECK(second.waitForLockedRange({0u, 128u}));
            CHECK_FALSE(TestRangeLockManager::IsFree(sync));
            CHECK(TestRangeLockManager::Waiters(sync) == 1u);
        };
        CHECK(first.waitForLockedRange({0u, 128u}));
        CHECK(TestRangeLockManager::IsFree(sync));
    }

    TEST_CASE("A failed range wait releases its waiter and is not repeated in full", "[renderer][lock-manager]")
    {
        TestLockedBuffer buffer;
        SyncObjectHandle sync = LockManager::CreateSyncObject(RenderAPI::None);
        REQUIRE(buffer.lockRange({0u, 128u}, sync));

        buffer._manager->_failWait = true;
        CHECK_FALSE(buffer.waitForLockedRange({0u, 128u}));
        CHECK_FALSE(buffer._manager->_failedBefore);
        CHECK(TestRangeLockManager::Waiters(sync) == 0u);
        CHECK_FALSE(TestRangeLockManager::IsFree(sync));
        CHECK_FALSE(buffer.waitForLockedRange({0u, 128u}));
        CHECK(buffer._manager->_failedBefore);

        buffer._manager->_failWait = false;
        CHECK(buffer.waitForLockedRange({0u, 128u}));
        REQUIRE(TestRangeLockManager::IsFree(sync));

        // The next user of the entry starts without the failure.
        SyncObjectHandle next = LockManager::CreateSyncObject(RenderAPI::None);
        while (next._id != sync._id)
        {
            next = LockManager::CreateSyncObject(RenderAPI::None);
        }
        REQUIRE(buffer.lockRange({0u, 128u}, next));
        CHECK(buffer.waitForLockedRange({0u, 128u}));
        CHECK_FALSE(buffer._manager->_failedBefore);
    }

    TEST_CASE("A range locked with a reserved fence waits until the fence is placed", "[renderer][lock-manager]")
    {
        platformInitRunListener::PlatformInit();
        TestLockedBuffer buffer;
        SyncObjectHandle sync = LockManager::ReserveSyncObject(RenderAPI::None);
        REQUIRE(buffer.lockRange({0u, 128u}, sync));

        std::atomic_bool placed{ false };
        bool placedBeforeWait = false;
        bool completed = false;
        buffer._manager->_onWait = [&] { placedBeforeWait = placed.load(); };
        std::thread writer([&] { completed = buffer.waitForLockedRange({0u, 128u}); });
        while (TestRangeLockManager::Waiters(sync) == 0u)
        {
            std::this_thread::yield();
        }
        placed = true;
        LockManager::PlaceReservedSyncObject(RenderAPI::None, sync);
        writer.join();

        CHECK(completed);
        CHECK(placedBeforeWait);
        CHECK(TestRangeLockManager::IsFree(sync));
    }

    TEST_CASE("A main thread wait leaves a reserved fence to the end of the command buffer", "[renderer][lock-manager]")
    {
        platformInitRunListener::PlatformInit();
        TestLockedBuffer buffer;
        SyncObjectHandle earlier = LockManager::CreateSyncObject(RenderAPI::None);
        SyncObjectHandle reserved = LockManager::ReserveSyncObject(RenderAPI::None);
        REQUIRE(buffer.lockRange({0u, 64u}, reserved));
        REQUIRE(buffer.lockRange({128u, 64u}, earlier));

        // Another range is not affected by the reservation.
        CHECK(buffer.waitForLockedRange({64u, 64u}));
        CHECK(buffer._manager->_issuedCommandWaits == 0u);

        CHECK(buffer.waitForLockedRange({0u, 192u}));
        CHECK(buffer._manager->_waitCount == 1u);
        CHECK(TestRangeLockManager::IsFree(earlier));
        CHECK(buffer._manager->_issuedCommandWaits == 1u);

        buffer._manager->_failWait = true;
        CHECK_FALSE(buffer.waitForLockedRange({0u, 64u}));
        buffer._manager->_failWait = false;

        // The range is still locked for the commands that follow.
        CHECK_FALSE(TestRangeLockManager::IsFree(reserved));
        LockManager::PlaceReservedSyncObject(RenderAPI::None, reserved);
        CHECK(buffer._manager->_waitCount == 1u);
        CHECK(buffer.waitForLockedRange({0u, 64u}));
        CHECK(buffer._manager->_waitCount == 2u);
        CHECK(TestRangeLockManager::IsFree(reserved));
    }

    TEST_CASE("A failed wait for a reserved fence is not repeated until the fence is placed", "[renderer][lock-manager]")
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        TestLockedBuffer buffer;
        SyncObjectHandle sync = LockManager::ReserveSyncObject(RenderAPI::None);
        REQUIRE(buffer.lockRange({0u, 128u}, sync));
        buffer._manager->_reservationLimit = std::chrono::milliseconds(5);

        const auto waitOnWorker = [&buffer]
        {
            bool completed = false;
            std::thread worker([&] { completed = buffer.waitForLockedRange({0u, 128u}); });
            worker.join();
            return completed;
        };

        CHECK_FALSE(waitOnWorker());
        CHECK(buffer._manager->_reservationWaits == 1u);
        CHECK(TestRangeLockManager::Waiters(sync) == 0u);
        CHECK_FALSE(TestRangeLockManager::IsFree(sync));

        CHECK_FALSE(waitOnWorker());
        CHECK(buffer._manager->_reservationWaits == 1u);
        CHECK(buffer._manager->_waitCount == 0u);

        // The fence itself has not failed, so it gets a full wait.
        LockManager::PlaceReservedSyncObject(RenderAPI::None, sync);
        CHECK(waitOnWorker());
        CHECK(buffer._manager->_waitCount == 1u);
        CHECK_FALSE(buffer._manager->_failedBefore);
        CHECK(TestRangeLockManager::IsFree(sync));
    }

    TEST_CASE("A failed wait for a reserved fence does not count against the placed fence", "[renderer][lock-manager]")
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        TestLockedBuffer buffer;
        TestRangeLockManager& manager = *buffer._manager;
        SyncObjectHandle sync = LockManager::ReserveSyncObject(RenderAPI::None);
        REQUIRE(buffer.lockRange({0u, 128u}, sync));
        manager._reservationLimit = std::chrono::milliseconds(5);

        bool completed = false;
        const auto startWorker = [&]
        {
            return std::thread([&] { completed = buffer.waitForLockedRange({0u, 128u}); });
        };

        std::atomic_bool reached{ false };
        std::atomic_bool placed{ false };
        const auto pauseUntilPlaced = [&]
        {
            reached = true;
            while (!placed)
            {
                std::this_thread::yield();
            }
        };
        // Places the fence while a worker is held at one point of its wait.
        const auto placeDuringWait = [&]
        {
            std::thread worker = startWorker();
            while (!reached)
            {
                std::this_thread::yield();
            }
            LockManager::PlaceReservedSyncObject(RenderAPI::None, sync);
            placed = true;
            worker.join();
            manager._beforeReservationWait = {};
            manager._afterReservationWait = {};
        };

        SECTION("Placed after a later wait has seen the failure")
        {
            startWorker().join();
            REQUIRE_FALSE(completed);

            manager._beforeReservationWait = pauseUntilPlaced;
            placeDuringWait();
            CHECK(completed);
            CHECK(manager._waitCount == 1u);
            CHECK_FALSE(manager._failedBefore);
        }

        SECTION("Placed after the time limit but before the failure is recorded")
        {
            manager._afterReservationWait = pauseUntilPlaced;
            placeDuringWait();
            CHECK_FALSE(completed);
            CHECK(manager._waitCount == 0u);

            startWorker().join();
            CHECK(completed);
            CHECK(manager._waitCount == 1u);
            CHECK_FALSE(manager._failedBefore);
        }

        SECTION("A failure of the placed fence itself is remembered")
        {
            manager._failWait = true;
            manager._beforeReservationWait = pauseUntilPlaced;
            placeDuringWait();
            CHECK_FALSE(completed);
            CHECK_FALSE(manager._failedBefore);

            manager._failWait = false;
            startWorker().join();
            CHECK(completed);
            CHECK(manager._failedBefore);
        }

        CHECK(TestRangeLockManager::IsFree(sync));
    }

    TEST_CASE("The sync object pool can be cleared while a fence is reserved", "[renderer][lock-manager]")
    {
        platformInitRunListener::PlatformInit();
        const SyncObjectHandle abandoned = LockManager::ReserveSyncObject(RenderAPI::None);
        LockManager::CleanExpiredSyncObjects(RenderAPI::OpenGL, U64_MAX - 1u);
        CHECK_FALSE(TestRangeLockManager::IsFree(abandoned));
        LockManager::Clear();

        TestLockedBuffer buffer;
        SyncObjectHandle sync = LockManager::ReserveSyncObject(RenderAPI::None);
        REQUIRE(buffer.lockRange({0u, 128u}, sync));
        LockManager::PlaceReservedSyncObject(RenderAPI::None, sync);
        CHECK(buffer.waitForLockedRange({0u, 128u}));
        CHECK(TestRangeLockManager::IsFree(sync));
    }

    TEST_CASE("Clearing the sync object pool lets a wait for a reserved fence end first", "[renderer][lock-manager]")
    {
        platformInitRunListener::PlatformInit();
        TestLockedBuffer buffer;
        SyncObjectHandle sync = LockManager::ReserveSyncObject(RenderAPI::None);
        REQUIRE(buffer.lockRange({0u, 128u}, sync));
        SyncObjectHandle other = LockManager::ReserveSyncObject(RenderAPI::None);
        REQUIRE(buffer.lockRange({256u, 128u}, other));

        std::atomic_bool waitEnding{ false };
        bool completed = false;
        buffer._manager->_afterReservationWait = [&waitEnding]
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            waitEnding = true;
        };
        std::thread writer([&] { completed = buffer.waitForLockedRange({0u, 128u}); });
        while (TestRangeLockManager::Waiters(sync) == 0u)
        {
            std::this_thread::yield();
        }
        LockManager::Clear();
        const bool endedBeforeClear = waitEnding;
        writer.join();

        CHECK(endedBeforeClear);
        CHECK(completed);
        CHECK(buffer.waitForLockedRange({256u, 128u}));
    }

    TEST_CASE("GPU resources are destroyed only after required completion succeeds", "[renderer][uniform-upload]")
    {
        vector<I32> events;
        const auto teardown = [&] { events.push_back(2); };

        SECTION("No arena requires no GPU wait")
        {
            REQUIRE(TeardownAfterGPUCompletion(false, [&] { events.push_back(1); return false; }, teardown));
            CHECK(events == vector<I32>{2});
        }

        SECTION("A completed wait permits teardown")
        {
            REQUIRE(TeardownAfterGPUCompletion(true, [&] { events.push_back(1); return true; }, teardown));
            CHECK((events == vector<I32>{1, 2}));
        }

        SECTION("A failed wait prevents teardown")
        {
            CHECK_FALSE(TeardownAfterGPUCompletion(true, [&] { events.push_back(1); return false; }, teardown));
            CHECK(events == vector<I32>{1});
        }
    }

    TEST_CASE("OpenGL uniform teardown retains fences if a context wait fails", "[renderer][uniform-upload][opengl]")
    {
        I32 firstFence = 1;
        I32 secondFence = 2;
        std::array<vector<I32*>, Config::MAX_FRAMES_IN_FLIGHT> groups{};
        groups[0].push_back(&firstFence);
        groups[1].push_back(&secondFence);
        vector<I32> events;

        const bool success = GLUtil::FinishFenceGroups(
            std::span{groups},
            [&](const I32* fence)
            {
                events.push_back(*fence);
                return fence == &firstFence;
            },
            [&] { events.push_back(20); return true; },
            [&](I32*& fence)
            {
                events.push_back(30 + *fence);
                fence = nullptr;
            });

        CHECK_FALSE(success);
        const vector<I32> expected{1, 2};
        CHECK(events == expected);
        REQUIRE(groups[0].size() == 1u);
        REQUIRE(groups[1].size() == 1u);
        CHECK(groups[0][0] == &firstFence);
        CHECK(groups[1][0] == &secondFence);
    }

    TEST_CASE("OpenGL uniform teardown retains fences if the main context fails to finish", "[renderer][uniform-upload][opengl]")
    {
        I32 fence = 1;
        std::array<vector<I32*>, Config::MAX_FRAMES_IN_FLIGHT> groups{};
        groups[0].push_back(&fence);
        vector<I32> events;

        CHECK_FALSE(GLUtil::FinishFenceGroups(
            std::span{groups},
            [&](const I32*) { events.push_back(1); return true; },
            [&] { events.push_back(2); return false; },
            [&](I32*&) { events.push_back(3); }));
        CHECK((events == vector<I32>{1, 2}));
        REQUIRE(groups[0].size() == 1u);
        CHECK(groups[0][0] == &fence);
    }

    TEST_CASE("OpenGL uniform teardown finishes the main context before releasing fences", "[renderer][uniform-upload][opengl]")
    {
        I32 fence = 1;
        std::array<vector<I32*>, Config::MAX_FRAMES_IN_FLIGHT> groups{};
        groups[0].push_back(&fence);
        groups[1].push_back(nullptr);
        U32 waitCount = 0u;
        U32 finishCount = 0u;
        U32 destroyCount = 0u;

        REQUIRE(GLUtil::FinishFenceGroups(
            std::span{groups},
            [&](const I32*) { ++waitCount; return true; },
            [&] { ++finishCount; return true; },
            [&](I32*& entry) { ++destroyCount; entry = nullptr; }));
        CHECK(waitCount == 1u);
        CHECK(finishCount == 1u);
        CHECK(destroyCount == 1u);
        for (const auto& fences : groups)
        {
            CHECK(fences.empty());
        }
    }

    TEST_CASE("OpenGL end-frame fences must be waited on only once their frame slot is reused", "[renderer][opengl]")
    {
        STATIC_CHECK_FALSE(GLUtil::EndFrameFenceMustWait(0u, 0u, 3u));
        STATIC_CHECK_FALSE(GLUtil::EndFrameFenceMustWait(0u, 2u, 3u));
        STATIC_CHECK(GLUtil::EndFrameFenceMustWait(0u, 3u, 3u));
        STATIC_CHECK_FALSE(GLUtil::EndFrameFenceMustWait(1u, 3u, 3u));
        STATIC_CHECK(GLUtil::EndFrameFenceMustWait(1u, 10u, 3u));
        STATIC_CHECK_FALSE(GLUtil::EndFrameFenceMustWait(8u, 10u, 3u));

        // Low latency: only the frame just before this one may still be unfinished
        STATIC_CHECK(GLUtil::EndFrameFenceMustWait(8u, 10u, Config::LOW_LATENCY_FRAMES_IN_FLIGHT));
        STATIC_CHECK_FALSE(GLUtil::EndFrameFenceMustWait(9u, 10u, Config::LOW_LATENCY_FRAMES_IN_FLIGHT));
    }

    TEST_CASE("Freed OpenGL buffer memory is reused only once the next end-frame fence has signalled", "[renderer][opengl]")
    {
        GLUtil::GLMemory::RetiredBlocks<U32> retired;
        vector<U32> released;
        const auto release = [&released](const U32 block) { released.push_back(block); };

        retired.retire(1u, 10u);
        retired.retire(2u, 10u);
        retired.retire(3u, 11u);

        // Fence 9 came before the blocks were freed, so the GPU may still be reading them
        retired.releaseCompleted(9u, release);
        CHECK(released.empty());

        retired.releaseCompleted(10u, release);
        CHECK(released == vector<U32>{1u, 2u});

        // Several fences can signal at once
        retired.retire(4u, 12u);
        retired.releaseCompleted(13u, release);
        CHECK(released == vector<U32>{1u, 2u, 3u, 4u});

        // Nothing is released twice
        retired.releaseCompleted(20u, release);
        CHECK(released.size() == 4u);
    }

    TEST_CASE("A failed OpenGL buffer allocation reuses retired memory before giving up", "[renderer][opengl]")
    {
        // One block of memory, still held by the GPU until the next fence
        GLUtil::GLMemory::RetiredBlocks<U32> retired;
        retired.retire(1u, 10u);
        bool blockFree = false;
        U32 attempts = 0u;
        U32 waits = 0u;

        const auto tryAllocate = [&attempts, &blockFree]()
        {
            ++attempts;
            return std::exchange(blockFree, false);
        };
        U64 completedFence = 10u;
        const auto waitForFence = [&waits, &retired, &blockFree, &completedFence]()
        {
            ++waits;
            retired.releaseCompleted(completedFence, [&blockFree](const U32)
            {
                blockFree = true;
            });
            return true;
        };

        SECTION("Free memory is used without waiting for the GPU")
        {
            blockFree = true;
            CHECK(GLUtil::GLMemory::AllocateOrReclaim(tryAllocate, waitForFence));
            CHECK(attempts == 1u);
            CHECK(waits == 0u);
        }
        SECTION("Waiting for the GPU makes the retired block available")
        {
            CHECK(GLUtil::GLMemory::AllocateOrReclaim(tryAllocate, waitForFence));
            CHECK(attempts == 2u);
            CHECK(waits == 1u);
        }
        SECTION("The allocation is retried only once")
        {
            completedFence = 9u;
            CHECK_FALSE(GLUtil::GLMemory::AllocateOrReclaim(tryAllocate, waitForFence));
            CHECK(attempts == 2u);
            CHECK(waits == 1u);
        }
        SECTION("Without anything to wait for, the failure is reported at once")
        {
            const auto nothingToWaitFor = []()
            {
                return false;
            };
            CHECK_FALSE(GLUtil::GLMemory::AllocateOrReclaim(tryAllocate, nothingToWaitFor));
            CHECK(attempts == 1u);
        }
    }

    TEST_CASE("Vulkan frame-slot completion waits for every submitted window", "[renderer][uniform-upload][vulkan]")
    {
        std::array<FrameData, VKSwapChain::FrameSlotCount()> firstWindow{};
        std::array<FrameData, VKSwapChain::FrameSlotCount()> secondWindow{};
        for (size_t i = 0u; i < firstWindow.size(); ++i)
        {
            firstWindow[i]._renderFence._handle = reinterpret_cast<VkFence>(&firstWindow[i]);
            secondWindow[i]._renderFence._handle = reinterpret_cast<VkFence>(&secondWindow[i]);
        }

        const VkDevice device = reinterpret_cast<VkDevice>(&firstWindow);
        vector<VkFence> waited;
        const auto wait = [&](const VkDevice requestedDevice, const VkFence fence)
        {
            CHECK(requestedDevice == device);
            waited.push_back(fence);
            return VK_SUCCESS;
        };

        firstWindow[0]._submissionPending = true;
        secondWindow[0]._submissionPending = true;
        firstWindow[1]._submissionPending = true;

        REQUIRE(VKSwapChain::WaitForFrameSlot(firstWindow, Config::MAX_FRAMES_IN_FLIGHT, device, wait) == VK_SUCCESS);
        REQUIRE(VKSwapChain::WaitForFrameSlot(secondWindow, Config::MAX_FRAMES_IN_FLIGHT, device, wait) == VK_SUCCESS);
        REQUIRE(waited.size() == 2u);
        CHECK(waited[0] == firstWindow[0]._renderFence._handle);
        CHECK(waited[1] == secondWindow[0]._renderFence._handle);
        CHECK_FALSE(firstWindow[0]._submissionPending);
        CHECK_FALSE(secondWindow[0]._submissionPending);
        CHECK(firstWindow[1]._submissionPending);

        REQUIRE(VKSwapChain::WaitForFrameSlot(firstWindow, Config::MAX_FRAMES_IN_FLIGHT, device, wait) == VK_SUCCESS);
        CHECK(waited.size() == 2u);
        REQUIRE(VKSwapChain::WaitForFrameSlot(firstWindow, 1u, device, wait) == VK_SUCCESS);
        REQUIRE(waited.size() == 3u);
        CHECK(waited[2] == firstWindow[1]._renderFence._handle);
    }

    TEST_CASE("Vulkan frame-slot failures prevent unsafe reuse without waiting on unsignaled fences",
              "[renderer][uniform-upload][vulkan]")
    {
        std::array<FrameData, VKSwapChain::FrameSlotCount()> frames{};
        for (FrameData& frame : frames)
        {
            frame._renderFence._handle = reinterpret_cast<VkFence>(&frame);
        }

        const VkDevice device = reinterpret_cast<VkDevice>(&frames);
        U32 waitCount = 0u;
        const auto lostWait = [&](const VkDevice, const VkFence)
        {
            ++waitCount;
            return VK_ERROR_DEVICE_LOST;
        };
        const auto unexpectedWait = [&](const VkDevice, const VkFence)
        {
            ++waitCount;
            return VK_SUCCESS;
        };

        frames[0]._submissionPending = true;
        REQUIRE(VKSwapChain::WaitForFrameSlot(frames, 0u, device, lostWait) == VK_ERROR_DEVICE_LOST);
        CHECK(frames[0]._submissionPending);
        CHECK(frames[0]._frameError == VK_ERROR_DEVICE_LOST);
        CHECK(waitCount == 1u);
        CHECK(VKSwapChain::WaitForFrameSlot(frames, 1u, device, unexpectedWait) == VK_ERROR_DEVICE_LOST);
        CHECK(waitCount == 1u);

        frames[0]._frameError = VK_SUCCESS;
        frames[0]._submissionPending = false;
        frames[1]._frameError = VK_ERROR_OUT_OF_HOST_MEMORY;
        CHECK(VKSwapChain::WaitForFrameSlot(frames, 0u, device, unexpectedWait) == VK_ERROR_OUT_OF_HOST_MEMORY);
        CHECK(waitCount == 1u);

        frames[1]._frameError = VK_SUCCESS;
        CHECK(VKSwapChain::WaitForFrameSlot(std::span<FrameData>{}, 0u, VK_NULL_HANDLE, unexpectedWait) == VK_SUCCESS);
        CHECK(VKSwapChain::WaitForFrameSlot(std::span{frames}.first(frames.size() - 1u), 0u, device, unexpectedWait) ==
              VK_ERROR_INITIALIZATION_FAILED);
        CHECK(VKSwapChain::WaitForFrameSlot(frames, 0u, VK_NULL_HANDLE, unexpectedWait) == VK_ERROR_INITIALIZATION_FAILED);
        CHECK(waitCount == 1u);
    }

    TEST_CASE("Vulkan frame-slot busy query reports only pending, unsignaled, healthy slots", "[renderer][vulkan]")
    {
        std::array<FrameData, VKSwapChain::FrameSlotCount()> frames{};
        for (FrameData& frame : frames)
        {
            frame._renderFence._handle = reinterpret_cast<VkFence>(&frame);
        }

        const VkDevice device = reinterpret_cast<VkDevice>(&frames);
        VkResult fenceStatus = VK_NOT_READY;
        vector<VkFence> queried;
        const auto getFenceStatus = [&](const VkDevice requestedDevice, const VkFence fence)
        {
            CHECK(requestedDevice == device);
            queried.push_back(fence);
            return fenceStatus;
        };

        CHECK_FALSE(VKSwapChain::FrameSlotBusy(frames, 0u, device, getFenceStatus));
        CHECK(queried.empty());

        frames[0]._submissionPending = true;
        CHECK(VKSwapChain::FrameSlotBusy(frames, 0u, device, getFenceStatus));
        REQUIRE(queried.size() == 1u);
        CHECK(queried[0] == frames[0]._renderFence._handle);
        CHECK(frames[0]._submissionPending);

        CHECK(VKSwapChain::FrameSlotBusy(frames, VKSwapChain::FrameSlotCount(), device, getFenceStatus));
        CHECK(queried.size() == 2u);

        fenceStatus = VK_SUCCESS;
        CHECK_FALSE(VKSwapChain::FrameSlotBusy(frames, 0u, device, getFenceStatus));
        fenceStatus = VK_ERROR_DEVICE_LOST;
        CHECK_FALSE(VKSwapChain::FrameSlotBusy(frames, 0u, device, getFenceStatus));
        CHECK(queried.size() == 4u);

        fenceStatus = VK_NOT_READY;
        frames[0]._frameError = VK_ERROR_DEVICE_LOST;
        CHECK_FALSE(VKSwapChain::FrameSlotBusy(frames, 0u, device, getFenceStatus));
        frames[0]._frameError = VK_SUCCESS;

        // Cross-slot error: target slot is pending/not-ready, but another slot already failed.
        frames[1]._frameError = VK_ERROR_OUT_OF_HOST_MEMORY;
        CHECK_FALSE(VKSwapChain::FrameSlotBusy(frames, 0u, device, getFenceStatus));
        CHECK(queried.size() == 4u);
        frames[1]._frameError = VK_SUCCESS;

        CHECK_FALSE(VKSwapChain::FrameSlotBusy(std::span<const FrameData>{}, 0u, device, getFenceStatus));
        CHECK_FALSE(VKSwapChain::FrameSlotBusy(std::span<const FrameData>{frames}.first(frames.size() - 1u), 0u, device, getFenceStatus));
        CHECK_FALSE(VKSwapChain::FrameSlotBusy(frames, 0u, VK_NULL_HANDLE, getFenceStatus));
        frames[0]._renderFence._handle = VK_NULL_HANDLE;
        CHECK_FALSE(VKSwapChain::FrameSlotBusy(frames, 0u, device, getFenceStatus));
        CHECK(queried.size() == 4u);
    }

    TEST_CASE("Vulkan frames start once no more earlier frames than the limit allows are unfinished", "[renderer][vulkan]")
    {
        std::array<FrameData, VKSwapChain::FrameSlotCount()> frames{};
        for (FrameData& frame : frames)
        {
            frame._renderFence._handle = reinterpret_cast<VkFence>(&frame);
        }

        const VkDevice device = reinterpret_cast<VkDevice>(&frames);
        constexpr U64 frameNumber = 10u;
        // The earlier frame that used this frame's slot, and the ones after it, oldest first
        const auto fenceOf = [&frames](const U64 frame) { return frames[VKSwapChain::FrameSlotIndex(frame)]._renderFence._handle; };

        const auto waitedFences = [&](const U8 framesInFlight)
        {
            for (FrameData& frame : frames)
            {
                frame._submissionPending = true;
            }
            vector<VkFence> waited;
            const auto wait = [&waited](const VkDevice, const VkFence fence)
            {
                waited.push_back(fence);
                return VK_SUCCESS;
            };
            CHECK(VKSwapChain::WaitForFrameStart(frames, frameNumber, framesInFlight, device, wait) == VK_SUCCESS);
            return waited;
        };

        CHECK(waitedFences(Config::MAX_FRAMES_IN_FLIGHT) == vector<VkFence>{ fenceOf(7u) });
        CHECK(waitedFences(Config::LOW_LATENCY_FRAMES_IN_FLIGHT) == vector<VkFence>{ fenceOf(7u), fenceOf(8u) });
        CHECK(frames[VKSwapChain::FrameSlotIndex(9u)]._submissionPending);
        CHECK(waitedFences(1u) == vector<VkFence>{ fenceOf(7u), fenceOf(8u), fenceOf(9u) });

        // The slot being reused always has to be free, and there are only so many slots to wait for
        CHECK(waitedFences(U8_MAX) == vector<VkFence>{ fenceOf(7u) });
        CHECK(waitedFences(0u).size() == VKSwapChain::FrameSlotCount());

        // The GPU finished every frame but the last two
        for (FrameData& frame : frames)
        {
            frame._submissionPending = true;
        }
        const auto getFenceStatus = [&fenceOf](const VkDevice, const VkFence fence)
        {
            return fence == fenceOf(7u) ? VK_SUCCESS : VK_NOT_READY;
        };
        CHECK_FALSE(VKSwapChain::FrameStartBusy(frames, frameNumber, Config::MAX_FRAMES_IN_FLIGHT, device, getFenceStatus));
        CHECK(VKSwapChain::FrameStartBusy(frames, frameNumber, Config::LOW_LATENCY_FRAMES_IN_FLIGHT, device, getFenceStatus));

        // A failed wait stops there
        U32 waitCount = 0u;
        const auto lostWait = [&waitCount](const VkDevice, const VkFence)
        {
            ++waitCount;
            return VK_ERROR_DEVICE_LOST;
        };
        CHECK(VKSwapChain::WaitForFrameStart(frames, frameNumber, 1u, device, lostWait) == VK_ERROR_DEVICE_LOST);
        CHECK(waitCount == 1u);
    }

    TEST_CASE("Vulkan present mode preference matches the OpenGL swap interval policy", "[renderer][vulkan]")
    {
        using Modes = std::array<VkPresentModeKHR, 2>;
        STATIC_CHECK(VKSwapChain::PresentModePreference(false, false) == Modes{ VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_FIFO_KHR });
        STATIC_CHECK(VKSwapChain::PresentModePreference(false, true) == Modes{ VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_FIFO_KHR });
        STATIC_CHECK(VKSwapChain::PresentModePreference(true, false) == Modes{ VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_FIFO_KHR });
        STATIC_CHECK(VKSwapChain::PresentModePreference(true, true) == Modes{ VK_PRESENT_MODE_FIFO_RELAXED_KHR, VK_PRESENT_MODE_FIFO_KHR });
    }

    TEST_CASE("Vulkan present-mode report de-dup fires only when the granted mode or request changes", "[renderer][vulkan]")
    {
        using Report = VKSwapChain::PresentModeReport;
        constexpr Report unset{};
        constexpr Report fifo{ VK_PRESENT_MODE_FIFO_KHR, true, false };
        constexpr Report relaxed{ VK_PRESENT_MODE_FIFO_RELAXED_KHR, true, true };
        constexpr Report fifoAdaptiveRequest{ VK_PRESENT_MODE_FIFO_KHR, true, true };
        constexpr Report immediate{ VK_PRESENT_MODE_IMMEDIATE_KHR, false, false };

        STATIC_CHECK(VKSwapChain::ShouldReportPresentMode(unset, fifo));
        STATIC_CHECK_FALSE(VKSwapChain::ShouldReportPresentMode(fifo, fifo));
        STATIC_CHECK(VKSwapChain::ShouldReportPresentMode(fifo, relaxed));
        STATIC_CHECK(VKSwapChain::ShouldReportPresentMode(relaxed, fifoAdaptiveRequest));
        STATIC_CHECK(VKSwapChain::ShouldReportPresentMode(fifo, Report{ VK_PRESENT_MODE_FIFO_KHR, false, false }));
        STATIC_CHECK(VKSwapChain::ShouldReportPresentMode(fifo, immediate));
    }

    TEST_CASE("Uniform slots are not recycled when a window completion fails", "[renderer][uniform-upload][vulkan]")
    {
        UniformUploadPageCursor cursor;
        UniformUploadPageCursor::Usage usage;
        REQUIRE(cursor.beginFrame(0u));
        const auto allocation = cursor.reserve();
        usage.markUsed(0u);
        REQUIRE(cursor.release(allocation, usage));

        std::array<FrameData, VKSwapChain::FrameSlotCount()> firstWindow{};
        std::array<FrameData, VKSwapChain::FrameSlotCount()> secondWindow{};
        firstWindow[0]._renderFence._handle = reinterpret_cast<VkFence>(&firstWindow[0]);
        secondWindow[0]._renderFence._handle = reinterpret_cast<VkFence>(&secondWindow[0]);
        firstWindow[0]._submissionPending = true;
        secondWindow[0]._submissionPending = true;
        const VkDevice device = reinterpret_cast<VkDevice>(&firstWindow);
        const auto wait = [&](const VkDevice, const VkFence fence)
        {
            return fence == firstWindow[0]._renderFence._handle ? VK_SUCCESS : VK_ERROR_DEVICE_LOST;
        };
        const U64 nextFrame = Config::MAX_FRAMES_IN_FLIGHT;
        const bool allCompleted =
            VKSwapChain::WaitForFrameSlot(firstWindow, nextFrame, device, wait) == VK_SUCCESS &&
            VKSwapChain::WaitForFrameSlot(secondWindow, nextFrame, device, wait) == VK_SUCCESS;
        CHECK_FALSE(allCompleted);
        if (allCompleted)
        {
            REQUIRE(cursor.beginFrame(nextFrame));
        }
        const auto next = cursor.reserve();
        CHECK((next._page != allocation._page || next._slot != allocation._slot));
        CHECK(secondWindow[0]._frameError == VK_ERROR_DEVICE_LOST);
    }
}
