// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/FrameCaptureWriter.h"

namespace Divide
{
    namespace
    {
        thread_local const FrameCaptureWriter* g_threadOwner = nullptr;
    }

    FrameCaptureWriter::~FrameCaptureWriter()
    {
        stop();
    }

    void FrameCaptureWriter::start( Callbacks&& callbacks, const size_t threadCount )
    {
        DIVIDE_ASSERT( _threads.empty() && threadCount > 0u );

        _callbacks      = MOV( callbacks );
        _isStopped      = false;
        _hasFailed      = false;
        _isShuttingDown = false;
        _threads.reserve( threadCount );
        for ( size_t i = 0u; i < threadCount; ++i )
        {
            _threads.emplace_back( [this]()
            {
                SetThreadName( "Frame_Capture" );
                run();
            } );
        }
    }

    FrameCaptureWriter::Slot& FrameCaptureWriter::slot( const U64 sequence ) noexcept
    {
        return _slots[sequence % _slots.size()];
    }

    bool FrameCaptureWriter::accepting() const noexcept
    {
        return !_isStopped && !_hasFailed && !_isShuttingDown;
    }

    bool FrameCaptureWriter::submit( const FrameCaptureInfo& info, ImageReadbackData& imageInOut )
    {
        {
            UniqueLock<Mutex> lock( _lock );
            _progressMade.wait( lock, [this]() { return !accepting() || _nextSubmit - _nextCommit < _slots.size(); } );
            if ( !accepting() || _threads.empty() )
            {
                return false;
            }

            Slot& target = slot( _nextSubmit );
            std::swap( target._image, imageInOut );
            target._info           = info;
            target._isEncoded      = false;
            target._isEncodeFailed = false;
            ++_nextSubmit;
        }
        _workAvailable.notify_one();
        return true;
    }

    bool FrameCaptureWriter::drain( const std::optional<std::chrono::milliseconds> timeout )
    {
        if ( g_threadOwner == this )
        {
            return false;
        }

        UniqueLock<Mutex> lock( _lock );
        // Another thread may keep submitting, so wait only for the frames that are pending now
        const auto isDone = [this, end = _nextSubmit]() { return _hasFailed || _nextCommit >= end; };
        if ( !timeout.has_value() )
        {
            _progressMade.wait( lock, isDone );
        }
        else if ( !_progressMade.wait_for( lock, *timeout, isDone ) )
        {
            return false;
        }
        return !_hasFailed;
    }

    void FrameCaptureWriter::stop()
    {
        {
            LockGuard<Mutex> lock( _lock );
            _isShuttingDown = true;
        }
        _workAvailable.notify_all();
        for ( std::thread& thread : _threads )
        {
            thread.join();
        }
        _threads.clear();
    }

    void FrameCaptureWriter::run()
    {
        g_threadOwner = this;

        UniqueLock<Mutex> lock( _lock );
        while ( true )
        {
            const auto canCommit = [this]() { return !_isCommitting && _nextCommit < _nextEncode && slot( _nextCommit )._isEncoded; };
            const auto canEncode = [this]() { return _nextEncode < _nextSubmit; };
            _workAvailable.wait( lock, [&canCommit, &canEncode, this]()
            {
                return canCommit() || canEncode() || ( _isShuttingDown && _nextEncode == _nextSubmit );
            } );

            bool failed = false;
            if ( canCommit() )
            {
                const Slot& source = slot( _nextCommit );
                _isCommitting = true;
                if ( source._isEncodeFailed )
                {
                    // Reported here rather than when encoding failed, so the frames before this one are still saved
                    failed = !_isStopped;
                }
                else if ( !_isStopped && !_hasFailed )
                {
                    lock.unlock();
                    const CommitResult result = _callbacks._commit( source._info, source._encoded );
                    lock.lock();
                    _isStopped = _isStopped || result == CommitResult::STOP;
                    failed     = result == CommitResult::FAILED;
                }
                _isCommitting = false;
                ++_nextCommit;
            }
            else if ( canEncode() )
            {
                Slot& target = slot( _nextEncode++ );
                if ( !_isStopped && !_hasFailed )
                {
                    lock.unlock();
                    const bool isEncoded = _callbacks._encode( target._image, target._encoded );
                    lock.lock();
                    target._isEncodeFailed = !isEncoded;
                }
                target._isEncoded = true;
            }
            else
            {
                // Every frame is encoded. The thread that is still encoding or committing also commits what is left.
                return;
            }

            const bool reportFailure = failed && !_hasFailed;
            _hasFailed = _hasFailed || failed;
            _progressMade.notify_all();
            _workAvailable.notify_all();
            if ( reportFailure )
            {
                lock.unlock();
                _callbacks._onFailure();
                lock.lock();
            }
        }
    }
}
