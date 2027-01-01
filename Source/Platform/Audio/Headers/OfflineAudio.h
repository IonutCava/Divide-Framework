// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_OFFLINE_AUDIO_H_
#define DVD_OFFLINE_AUDIO_H_

/// Sound mixed one simulation tick at a time for frame captures that step the simulation slower than real time.
namespace Divide::OfflineAudio
{
    /// Rounded: a tick is a whole number of microseconds, so 33333 us stands for exactly 1600 frames at 48 kHz
    [[nodiscard]] constexpr size_t FramesPerTick( const U64 tickUS, const U32 frequencyHz ) noexcept
    {
        return to_size( ( tickUS * frequencyHz + 500'000u ) / 1'000'000u );
    }

    /// The largest sample payload a WAV file can describe
    constexpr size_t MAX_WAV_DATA_BYTES = to_size( U32_MAX ) - 36u;

    /// A WAV file of interleaved 32-bit float samples. Empty if they do not fit in one.
    [[nodiscard]] inline std::string EncodeWav( const std::span<const F32> samples,
                                                const U16 channels,
                                                const U32 frequencyHz )
    {
        static_assert( std::endian::native == std::endian::little );

        std::string wav;
        if ( samples.size_bytes() > MAX_WAV_DATA_BYTES )
        {
            return wav;
        }

        const auto put = [&wav]( const auto value )
        {
            wav.append( reinterpret_cast<const char*>( &value ), sizeof( value ) );
        };

        constexpr U16 FORMAT_IEEE_FLOAT = 3u;
        const U32 dataBytes = to_U32( samples.size_bytes() );
        const U16 frameBytes = to_U16( channels * sizeof( F32 ) );
        wav.reserve( 44u + samples.size_bytes() );
        wav.append( "RIFF" );
        put( dataBytes + 36u );
        wav.append( "WAVEfmt " );
        put( U32{ 16u } );
        put( FORMAT_IEEE_FLOAT );
        put( channels );
        put( frequencyHz );
        put( frequencyHz * frameBytes );
        put( frameBytes );
        put( to_U16( 8u * sizeof( F32 ) ) );
        wav.append( "data" );
        put( dataBytes );
        wav.append( reinterpret_cast<const char*>( samples.data() ), samples.size_bytes() );
        return wav;
    }
} // namespace Divide::OfflineAudio

#endif //DVD_OFFLINE_AUDIO_H_
