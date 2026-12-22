// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_CORE_TIME_MAIN_THREAD_TIMINGS_H_
#define DVD_CORE_TIME_MAIN_THREAD_TIMINGS_H_

namespace Divide::Time
{

/// What the main thread spends a frame on. Every moment counts towards exactly one phase, so the phases add up to the frame.
enum class MainThreadPhase : U8
{
    /// Everything the other phases do not cover
    OTHER = 0u,
    /// Waiting for the GPU to free a frame slot and for the next window image
    GPU_WAIT,
    /// Input, fixed ticks, scripts and UI updates
    SIMULATION,
    /// Preparing render passes, including the wait for the tasks that record them
    RECORDING,
    /// Turning recorded commands into render API calls
    TRANSLATION,
    /// Submitting and presenting the frame
    PRESENT,
    /// Sleeping to keep to the frame rate limit
    FRAME_LIMIT,
    COUNT
};

namespace Names
{
    inline constexpr std::array<const char*, to_base( MainThreadPhase::COUNT )> mainThreadPhase = {
        "other", "gpuWait", "simulation", "recording", "translation", "present", "frameLimit"
    };
}

/// Splits each frame of the main thread into phases and measures how old the input is when the GPU finishes the frame.
/// The input age leaves out the delay from drawing between two simulation ticks.
/// Keeps the last frames only. Times are in the SDL_GetTicksNS() clock. Main thread only.
class MainThreadTimings final : NonCopyable
{
  public:
    struct Summary
    {
        F32 _medianMS{ 0.f };
        /// 99% of the samples are at or below this
        F32 _p99MS{ 0.f };
    };

    struct Report
    {
        std::array<Summary, to_base( MainThreadPhase::COUNT )> _phases{};
        Summary _frame{};
        Summary _inputAge{};
        U32 _frameCount{ 0u };
        /// Zero unless performance statistics are on and the render API can place GPU timestamps on the CPU clock
        U32 _inputAgeCount{ 0u };
    };

    /// Ends the previous frame, if there is one, and starts the next.
    void beginFrame( U64 nowNS ) noexcept;
    /// Counts the time from now on towards this phase. Returns the phase that was active.
    MainThreadPhase enterPhase( MainThreadPhase phase, U64 nowNS ) noexcept;

    /// Call just before the input events are read.
    void inputRead( U64 nowNS ) noexcept;
    /// Call when a simulation tick is about to use the input read last.
    void inputUsed() noexcept;
    /// This frame draws the simulation as it is now. Without a new tick it still shows the input of the last one.
    void frameDrawn( U64 frameNumber ) noexcept;
    /// Ignores frames that were already reported, are too old or came before any input was used.
    void gpuFinished( U64 frameNumber, U64 finishedNS ) noexcept;

    [[nodiscard]] Report report() const noexcept;

  private:
    struct History
    {
        std::array<F32, Config::Profile::MAIN_THREAD_HISTORY_FRAMES> _samplesMS{};
        U32 _count{ 0u };
        U32 _next{ 0u };

        void add( F32 sampleMS ) noexcept;
        [[nodiscard]] Summary summarise() const noexcept;
    };

    struct FrameInput
    {
        U64 _frameNumber{ 0u };
        /// Zero once the frame's input age is known
        U64 _readNS{ 0u };
    };

    std::array<History, to_base( MainThreadPhase::COUNT )> _phaseHistory{};
    History _frameHistory{};
    History _inputAgeHistory{};
    std::array<U64, to_base( MainThreadPhase::COUNT )> _framePhaseNS{};
    std::array<FrameInput, Config::Profile::INPUT_AGE_TRACKED_FRAMES> _frameInputs{};
    U64 _frameStartNS{ 0u };
    U64 _phaseStartNS{ 0u };
    U64 _lastInputReadNS{ 0u };
    U64 _usedInputReadNS{ 0u };
    MainThreadPhase _phase{ MainThreadPhase::OTHER };
};

/// Counts the main thread's time towards a phase, then goes back to the phase around it.
class ScopedMainThreadPhase final : NonCopyable
{
  public:
    explicit ScopedMainThreadPhase( MainThreadTimings& timings, MainThreadPhase phase ) noexcept;
    ~ScopedMainThreadPhase();

  private:
    MainThreadTimings& _timings;
    MainThreadPhase _outerPhase{ MainThreadPhase::OTHER };
};

} // namespace Divide::Time

#endif // DVD_CORE_TIME_MAIN_THREAD_TIMINGS_H_
