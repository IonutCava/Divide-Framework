// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_FRAME_CAPTURE_WRITER_H_
#define DVD_FRAME_CAPTURE_WRITER_H_

#include "Platform/Video/Headers/TextureData.h"

namespace Divide
{
    struct FrameCaptureInfo
    {
        U64  _sceneTimeUS{ 0u };
        U64  _trackTimeUS{ 0u };
        U32  _present{ 0u };
        bool _hasTrackTime{ false };
    };

    /// Encodes captured frames on several threads and commits them one at a time, in submission order
    class FrameCaptureWriter final : private NonCopyable
    {
    public:
        enum class CommitResult : U8
        {
            CONTINUE = 0u,
            STOP, ///< Drops all later frames
            FAILED,
            COUNT
        };

        struct Callbacks
        {
            DELEGATE<bool, const ImageReadbackData&, vector<Byte>&> _encode;
            DELEGATE<CommitResult, const FrameCaptureInfo&, std::span<const Byte>> _commit;
            DELEGATE<void> _onFailure; ///< Called once, on a writer thread. May end the process.
        };

        FrameCaptureWriter() = default;
        ~FrameCaptureWriter();

        void start( Callbacks&& callbacks, size_t threadCount );
        /// Waits while the queue is full. Swaps the pixels with an earlier frame's storage. Returns false if the frame was dropped.
        bool submit( const FrameCaptureInfo& info, ImageReadbackData& imageInOut );
        /// Waits for the frames submitted so far. Returns false on a failure, on a timeout or on a writer thread.
        [[nodiscard]] bool drain( std::optional<std::chrono::milliseconds> timeout = std::nullopt );
        /// Finishes the pending frames and joins the threads
        void stop();

    private:
        struct Slot
        {
            ImageReadbackData _image{};
            vector<Byte>      _encoded{};
            FrameCaptureInfo  _info{};
            bool              _isEncoded{ false };
            bool              _isEncodeFailed{ false };
        };

        void run();
        [[nodiscard]] Slot& slot( U64 sequence ) noexcept;
        [[nodiscard]] bool accepting() const noexcept;

        std::array<Slot, Config::SmokeCapture::MAX_PENDING_FRAMES> _slots{};
        Callbacks _callbacks{};
        std::condition_variable _workAvailable{};
        std::condition_variable _progressMade{};
        Mutex _lock{};
        vector<std::thread> _threads{};
        U64 _nextSubmit{ 0u };
        U64 _nextEncode{ 0u };
        U64 _nextCommit{ 0u };
        bool _isCommitting{ false };
        bool _isStopped{ false };
        bool _hasFailed{ false };
        bool _isShuttingDown{ false };
    };
}

#endif // DVD_FRAME_CAPTURE_WRITER_H_
