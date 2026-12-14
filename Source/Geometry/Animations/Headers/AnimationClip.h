// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_ANIMATION_CLIP_H_
#define DVD_ANIMATION_CLIP_H_

#include "Skeleton.h"

namespace Divide
{
    class AnimEvaluator;
}

namespace Divide::Animation
{
    class AnimationClip;

    /// Returns the regular key grid rate; a terminal key at the clip duration may be off-grid. Returns 0 if no grid is found.
    [[nodiscard]] F32 DetectKeyGridRate( const AnimEvaluator& source ) noexcept;
    /// Sample rate for a key grid rate (0 means no grid): the smallest multiple of the grid at or above MIN_SAMPLE_RATE_HZ,
    /// or the grid divided down to MAX_SAMPLE_RATE_HZ or below, clamped to both limits so every key stays a sample
    [[nodiscard]] F32 ChooseSampleRate( F32 keyGridRateHz ) noexcept;
    /// Samples sit at whole multiples of the sample period, plus a last sample at the duration when it falls between them
    [[nodiscard]] U32 SampleCountFor( D64 durationSeconds, F32 sampleRateHz ) noexcept;
    /// Time of a sample: index / rate, except the last sample, which is at the duration
    [[nodiscard]] D64 SampleTime( const AnimationClip& clip, U32 sampleIndex ) noexcept;

    /// Samples every joint of the skeleton from the source's channels. Joints without a channel hold their bind pose.
    [[nodiscard]] bool BuildClip( const Skeleton& skeleton, const AnimEvaluator& source, AnimationClip& out );

    /// Parent-relative joint transforms on a grid at the sample rate: sample 0 at time 0 and the last sample at the duration.
    /// Only the last span can be shorter than the sample period, so samples stay on the source's key grid.
    class AnimationClip
    {
    public:
        [[nodiscard]] std::span<const JointTransform> samples() const noexcept { return { _samples.data(), _samples.size() }; }
        [[nodiscard]] std::span<const JointTransform> sample( const U32 index ) const noexcept
        {
            return { _samples.data() + to_size( index ) * _jointCount, _jointCount };
        }

        [[nodiscard]] const string& name()        const noexcept { return _name; }
        [[nodiscard]] U64           nameHash()    const noexcept { return _nameHash; }
        [[nodiscard]] D64           duration()    const noexcept { return _duration; }
        [[nodiscard]] F32           sampleRate()  const noexcept { return _sampleRate; }
        [[nodiscard]] U32           sampleCount() const noexcept { return _sampleCount; }
        [[nodiscard]] U32           jointCount()  const noexcept { return _jointCount; }
        [[nodiscard]] bool          hasScale()    const noexcept { return _hasScale; }
        [[nodiscard]] size_t        byteSize()    const noexcept { return _samples.size() * sizeof( JointTransform ); }

    private:
        friend bool BuildClip( const Skeleton& skeleton, const AnimEvaluator& source, AnimationClip& out );

        vector<JointTransform> _samples;
        string _name;
        D64    _duration{ 0.0 };
        U64    _nameHash{ 0u };
        F32    _sampleRate{ 0.f };
        U32    _sampleCount{ 0u };
        U32    _jointCount{ 0u };
        bool   _hasScale{ false };
    };

} // namespace Divide::Animation

#endif //DVD_ANIMATION_CLIP_H_
