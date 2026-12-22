// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Platform/Audio/Headers/OfflineAudio.h"

namespace Divide
{
    TEST_CASE( "Offline audio ticks span the same time as the video frames they accompany", "[audio]" )
    {
        STATIC_CHECK( OfflineAudio::FramesPerTick( 33'333u, 48'000u ) == 1'600u );
        STATIC_CHECK( OfflineAudio::FramesPerTick( 16'667u, 48'000u ) == 800u );
        STATIC_CHECK( OfflineAudio::FramesPerTick( 16'666u, 48'000u ) == 800u );
        STATIC_CHECK( OfflineAudio::FramesPerTick( 33'333u, 44'100u ) == 1'470u );
    }

    TEST_CASE( "An encoded WAV describes its float samples and stores them unchanged", "[audio]" )
    {
        constexpr std::array<F32, 4> samples{ 0.f, -1.f, 0.5f, 1.25f };
        const std::string wav = OfflineAudio::EncodeWav( samples, 2u, 48'000u );
        REQUIRE( wav.size() == 44u + sizeof( samples ) );

        const auto read = [&wav]<typename T>( const size_t offset, T value )
        {
            std::memcpy( &value, wav.data() + offset, sizeof( T ) );
            return value;
        };

        CHECK( wav.substr( 0u, 4u ) == "RIFF" );
        CHECK( read( 4u, U32{} ) == wav.size() - 8u );
        CHECK( wav.substr( 8u, 8u ) == "WAVEfmt " );
        CHECK( read( 16u, U32{} ) == 16u );
        CHECK( read( 20u, U16{} ) == 3u );
        CHECK( read( 22u, U16{} ) == 2u );
        CHECK( read( 24u, U32{} ) == 48'000u );
        CHECK( read( 28u, U32{} ) == 48'000u * 8u );
        CHECK( read( 32u, U16{} ) == 8u );
        CHECK( read( 34u, U16{} ) == 32u );
        CHECK( wav.substr( 36u, 4u ) == "data" );
        CHECK( read( 40u, U32{} ) == sizeof( samples ) );
        CHECK( std::memcmp( wav.data() + 44u, samples.data(), sizeof( samples ) ) == 0 );
    }
} // namespace Divide
