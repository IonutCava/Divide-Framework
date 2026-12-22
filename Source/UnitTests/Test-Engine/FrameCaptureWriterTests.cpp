// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/FrameCaptureWriter.h"

namespace Divide
{
    namespace
    {
        using CommitResult = FrameCaptureWriter::CommitResult;

        constexpr size_t WRITER_THREADS = 4u;
        constexpr U32    PENDING_FRAMES = to_U32( Config::SmokeCapture::MAX_PENDING_FRAMES );

        [[nodiscard]] FrameCaptureInfo Info( const U32 present )
        {
            FrameCaptureInfo info{};
            info._present = present;
            return info;
        }

        [[nodiscard]] ImageReadbackData Image( const U32 present )
        {
            ImageReadbackData image{};
            image._data.push_back( static_cast<Byte>( present ) );
            return image;
        }

        /// Holds writer threads at a known point until the test releases them
        struct Gate
        {
            void wait()
            {
                ++_waiting;
                std::unique_lock<std::mutex> lock( _lock );
                _changed.wait( lock, [this]() { return _isOpen; } );
            }

            void open()
            {
                {
                    std::lock_guard<std::mutex> lock( _lock );
                    _isOpen = true;
                }
                _changed.notify_all();
            }

            std::atomic<U32>        _waiting{ 0u };
            std::condition_variable _changed{};
            std::mutex              _lock{};
            bool                    _isOpen{ false };
        };

        [[nodiscard]] bool Encode( const ImageReadbackData& image, vector<Byte>& encodedOut )
        {
            encodedOut.assign( image._data.begin(), image._data.end() );
            return true;
        }
    }

    TEST_CASE( "Captured frames are committed once each in submission order", "[render_smoke][frame_capture]" )
    {
        constexpr U32 FRAME_COUNT = 200u;

        std::vector<U32> committed{};
        bool             matchesPixels = true;
        std::atomic<U32> activeCommits{ 0u };
        std::atomic<U32> overlappingCommits{ 0u };

        FrameCaptureWriter writer{};
        FrameCaptureWriter::Callbacks callbacks{};
        callbacks._encode = []( const ImageReadbackData& image, vector<Byte>& encodedOut )
        {
            // Finish neighbouring frames out of order
            if ( std::to_integer<U32>( image._data.front() ) % 3u == 0u )
            {
                std::this_thread::sleep_for( std::chrono::microseconds( 200 ) );
            }
            return Encode( image, encodedOut );
        };
        callbacks._commit = [&committed, &matchesPixels, &activeCommits, &overlappingCommits]( const FrameCaptureInfo& info, const std::span<const Byte> encoded )
        {
            overlappingCommits += activeCommits++;
            committed.push_back( info._present );
            matchesPixels = matchesPixels && encoded.size() == 1u && encoded.front() == static_cast<Byte>( info._present );
            --activeCommits;
            return CommitResult::CONTINUE;
        };
        writer.start( MOV( callbacks ), WRITER_THREADS );

        U32 accepted = 0u;
        for ( U32 present = 1u; present <= FRAME_COUNT; ++present )
        {
            ImageReadbackData image = Image( present );
            accepted += writer.submit( Info( present ), image ) ? 1u : 0u;
        }
        writer.stop();

        CHECK( accepted == FRAME_COUNT );
        REQUIRE( committed.size() == FRAME_COUNT );
        CHECK( std::ranges::is_sorted( committed ) );
        CHECK( committed.front() == 1u );
        CHECK( committed.back() == FRAME_COUNT );
        CHECK( matchesPixels );
        CHECK( overlappingCommits.load() == 0u );
    }

    TEST_CASE( "Submitting waits while the pending frame limit is reached", "[render_smoke][frame_capture]" )
    {
        Gate             gate{};
        std::atomic<U32> commits{ 0u };

        FrameCaptureWriter writer{};
        FrameCaptureWriter::Callbacks callbacks{};
        callbacks._encode = [&gate]( const ImageReadbackData& image, vector<Byte>& encodedOut )
        {
            gate.wait();
            return Encode( image, encodedOut );
        };
        callbacks._commit = [&commits]( const FrameCaptureInfo&, const std::span<const Byte> )
        {
            ++commits;
            return CommitResult::CONTINUE;
        };
        writer.start( MOV( callbacks ), WRITER_THREADS );

        for ( U32 present = 1u; present <= PENDING_FRAMES; ++present )
        {
            ImageReadbackData image = Image( present );
            REQUIRE( writer.submit( Info( present ), image ) );
        }

        std::atomic<bool> isSubmitted{ false };
        std::thread submitter( [&writer, &isSubmitted]()
        {
            ImageReadbackData image = Image( PENDING_FRAMES + 1u );
            isSubmitted = writer.submit( Info( PENDING_FRAMES + 1u ), image );
        } );
        CHECK_FALSE( writer.drain( std::chrono::milliseconds( 50 ) ) );
        CHECK_FALSE( isSubmitted.load() );
        CHECK( commits.load() == 0u );

        gate.open();
        submitter.join();
        CHECK( isSubmitted.load() );
        CHECK( writer.drain() );
        CHECK( commits.load() == PENDING_FRAMES + 1u );
    }

    TEST_CASE( "A commit that reaches the limit is the last one", "[render_smoke][frame_capture]" )
    {
        Gate             gate{};
        std::vector<U32> committed{};
        U32              failures = 0u;

        FrameCaptureWriter writer{};
        FrameCaptureWriter::Callbacks callbacks{};
        callbacks._encode = [&gate]( const ImageReadbackData& image, vector<Byte>& encodedOut )
        {
            gate.wait();
            return Encode( image, encodedOut );
        };
        callbacks._commit = [&committed]( const FrameCaptureInfo& info, const std::span<const Byte> )
        {
            committed.push_back( info._present );
            return info._present == 3u ? CommitResult::STOP : CommitResult::CONTINUE;
        };
        callbacks._onFailure = [&failures]() { ++failures; };
        writer.start( MOV( callbacks ), WRITER_THREADS );

        // Frames past the limit are already pending when it is reached
        for ( U32 present = 1u; present <= PENDING_FRAMES; ++present )
        {
            ImageReadbackData image = Image( present );
            REQUIRE( writer.submit( Info( present ), image ) );
        }
        gate.open();

        CHECK( writer.drain() );
        ImageReadbackData late = Image( 100u );
        CHECK_FALSE( writer.submit( Info( 100u ), late ) );
        writer.stop();
        CHECK( committed == std::vector<U32>{ 1u, 2u, 3u } );
        CHECK( failures == 0u );
    }

    TEST_CASE( "A frame that cannot be saved is reported once and releases every waiting thread", "[render_smoke][frame_capture]" )
    {
        const bool failsEncoding = GENERATE( true, false );
        constexpr U32 FAILING_PRESENT = 4u;

        Gate              gate{};
        std::vector<U32>  committed{};
        std::atomic<U32>  failures{ 0u };
        std::atomic<bool> drainedOnWriterThread{ true };

        FrameCaptureWriter writer{};
        FrameCaptureWriter::Callbacks callbacks{};
        callbacks._encode = [&gate, failsEncoding]( const ImageReadbackData& image, vector<Byte>& encodedOut )
        {
            gate.wait();
            const bool isFailing = image._data.front() == static_cast<Byte>( FAILING_PRESENT );
            return Encode( image, encodedOut ) && !( failsEncoding && isFailing );
        };
        callbacks._commit = [&committed]( const FrameCaptureInfo& info, const std::span<const Byte> )
        {
            if ( info._present == FAILING_PRESENT )
            {
                return CommitResult::FAILED;
            }
            committed.push_back( info._present );
            return CommitResult::CONTINUE;
        };
        callbacks._onFailure = [&failures, &drainedOnWriterThread, &writer]()
        {
            // The smoke run's failure path waits for pending frames, also when a writer thread is the one failing
            drainedOnWriterThread = writer.drain();
            ++failures;
        };
        writer.start( MOV( callbacks ), WRITER_THREADS );

        for ( U32 present = 1u; present <= PENDING_FRAMES; ++present )
        {
            ImageReadbackData image = Image( present );
            REQUIRE( writer.submit( Info( present ), image ) );
        }
        std::atomic<bool> isLateFrameAccepted{ true };
        std::thread submitter( [&writer, &isLateFrameAccepted]()
        {
            // Room appears as the frames before the failing one are committed, so submit until the failure stops the writer
            U32 present = PENDING_FRAMES;
            do
            {
                ImageReadbackData image = Image( ++present );
                isLateFrameAccepted = writer.submit( Info( present ), image );
            } while ( isLateFrameAccepted && present < PENDING_FRAMES * 100u );
        } );
        gate.open();
        submitter.join();

        CHECK_FALSE( writer.drain() );
        writer.stop();
        CHECK_FALSE( isLateFrameAccepted.load() );
        CHECK_FALSE( drainedOnWriterThread.load() );
        CHECK( failures.load() == 1u );
        // The frames before the failing one are saved
        CHECK( committed == std::vector<U32>{ 1u, 2u, 3u } );
    }

    TEST_CASE( "Submitting hands back an earlier frame's storage", "[render_smoke][frame_capture]" )
    {
        FrameCaptureWriter writer{};
        FrameCaptureWriter::Callbacks callbacks{};
        callbacks._encode = Encode;
        callbacks._commit = []( const FrameCaptureInfo&, const std::span<const Byte> ) { return CommitResult::CONTINUE; };
        writer.start( MOV( callbacks ), 1u );

        ImageReadbackData image = Image( 1u );
        const Byte* firstPixels = image._data.data();
        for ( U32 present = 1u; present <= PENDING_FRAMES; ++present )
        {
            REQUIRE( writer.submit( Info( present ), image ) );
            CHECK( image._data.empty() );
            image = Image( present + 1u );
        }
        REQUIRE( writer.submit( Info( PENDING_FRAMES + 1u ), image ) );
        CHECK( image._data.data() == firstPixels );
    }
}
