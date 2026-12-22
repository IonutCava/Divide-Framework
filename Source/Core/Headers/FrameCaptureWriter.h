// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_FRAME_CAPTURE_WRITER_H_
#define DVD_FRAME_CAPTURE_WRITER_H_

#include "Platform/Video/Headers/TextureData.h"

namespace Divide
{
    /// What a captured frame's record needs from the moment it was captured
    struct FrameCaptureInfo
    {
        U64  _sceneTimeUS{ 0u };
        U64  _trackTimeUS{ 0u };
        U32  _present{ 0u };
        bool _hasTrackTime{ false };
    };

    /// Encodes captured frames on its own threads and commits them one at a time in submission order.
    /// One thread submits. The encode callback runs on several threads at once; the commit callback never overlaps itself.
    class FrameCaptureWriter final : private NonCopyable
    {
    public:
        enum class CommitResult : U8
        {
            CONTINUE = 0u,
            STOP,   ///< This frame was the last one to keep. Later frames are dropped without a commit.
            FAILED,
            COUNT
        };

        struct Callbacks
        {
            DELEGATE<bool, const ImageReadbackData&, vector<Byte>&> _encode;
            DELEGATE<CommitResult, const FrameCaptureInfo&, std::span<const Byte>> _commit;
            /// Called once, on a writer thread, for the first frame that cannot be encoded or committed. Every earlier frame is
            /// committed by then and waiting threads are released. May end the process.
            DELEGATE<void> _onFailure;
        };

        FrameCaptureWriter() = default;
        ~FrameCaptureWriter();

        void start( Callbacks&& callbacks, size_t threadCount );
        /// Queues a frame and waits for room if Config::SmokeCapture::MAX_PENDING_FRAMES are already pending.
        /// Takes the pixels and leaves an earlier frame's storage in their place for reuse.
        /// Returns false if the frame was dropped because a commit stopped the writer or failed.
        bool submit( const FrameCaptureInfo& info, ImageReadbackData& imageInOut );
        /// Waits until every frame submitted before the call is committed or dropped. Returns false on a failure, on a timeout or if called from a writer thread.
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
        // Frame sequence numbers, guarded by _lock: _nextCommit <= _nextEncode <= _nextSubmit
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
