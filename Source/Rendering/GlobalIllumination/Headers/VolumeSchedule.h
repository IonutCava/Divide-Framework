// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_VOLUME_SCHEDULE_H_
#define DVD_VOLUME_SCHEDULE_H_

namespace Divide
{
    struct VolumeCandidate
    {
        F32 _distance{ 0.f }; ///< Metres from the camera to the box, 0 inside
        U32 _waited{ 0u };    ///< Frames since its last update
        bool _ready{ false };
        bool _captured{ false };
    };

    constexpr size_t NO_VOLUME = std::numeric_limits<size_t>::max();

    /// The one volume to update this frame. Volumes that still look around come first, nearest to the camera, but leave
    /// every fourth frame to the others.
    [[nodiscard]] size_t PickVolume( std::span<const VolumeCandidate> candidates, U32 frame ) noexcept;

    struct ElementBlock
    {
        U32 _first{ 0u };
        U32 _count{ 0u };
    };

    constexpr U32 NO_ELEMENT = U32_MAX;

    /// The first gap between the used blocks that holds count elements, or NO_ELEMENT. Sorts the blocks.
    [[nodiscard]] U32 FindFreeElements( std::span<ElementBlock> used, U32 begin, U32 end, U32 count ) noexcept;

    /// Adapts the captures of a step, counted in triangles visited, to the GPU time that earlier steps took.
    /// Results arrive a few frames late and in any order.
    class CapturePacer
    {
    public:
        static constexpr F32 MIN_BUDGET = 2'000'000.f; ///< Below this a step takes hardly less time
        static constexpr F32 MAX_BUDGET = 64'000'000.f;
        static constexpr F32 FRAME_SHARE = 0.1f; ///< Slow frames may give captures this much of their time
        static constexpr F32 MAX_FRAME_MS = 100.f;
        static constexpr F32 OVERLAP_FORGET = 1.01f; ///< Growth per step of the costs learnt beside graphics work

        CapturePacer( F32 targetMS, F32 firstBudget ) noexcept;

        /// Follows faster frames at once and slower ones gradually, so a single hitch changes little.
        void frame( F32 frameMS ) noexcept;
        /// Returns the budget of a new step
        [[nodiscard]] F32 begin( U32 update ) noexcept;
        /// Graphics work beside a step only makes it look slower, so the fastest recent steps give the cost of overlapped ones.
        void measured( U32 update, F32 totalMS, F32 captureMS, bool overlapped ) noexcept;
        void completed( U32 update, U32 granted, U32 wanted ) noexcept;

        [[nodiscard]] F32 budget() const noexcept { return _budget; }

    private:
        struct Step
        {
            F32 _budget{ 0.f };
            F32 _totalMS{ -1.f };
            F32 _captureMS{ 0.f };
            U32 _update{ U32_MAX };
            U32 _granted{ 0u };
            U32 _wanted{ 0u };
            bool _completed{ false };
            bool _overlapped{ false };
        };

        [[nodiscard]] Step* find( U32 update ) noexcept;
        void adapt( Step& step ) noexcept;

        std::array<Step, 16> _steps{};
        F32 _targetMS{ 0.f };
        F32 _frameMS{ 0.f };
        F32 _budget{ 0.f };
        F32 _otherMS{ F32_MAX }; ///< Cost of a step besides its captures
        F32 _msPerUnit{ F32_MAX };
    };
} // namespace Divide

#endif //DVD_VOLUME_SCHEDULE_H_
