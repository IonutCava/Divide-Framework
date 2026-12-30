// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_GEOMETRY_UPLOAD_STATE_H_
#define DVD_GEOMETRY_UPLOAD_STATE_H_

#include "Core/TemplateLibraries/Headers/Vector.h"
#include "Platform/Headers/PlatformDataTypes.h"

namespace Divide
{
    /// Decides when the vertices of a CEGUI geometry buffer go to the GPU, and to which slot of its ring.
    /// Geometry is appended one image or letter at a time, so nothing is uploaded until the first draw after a change.
    /// The ring moves on at most once per frame: with more slots than frames in flight, it never reaches a slot that
    /// the GPU may still read. Draws look up their slot when the frame is submitted, so a second change in one frame
    /// can rewrite the slot of the first.
    class GeometryUploadState
    {
    public:
        struct Upload
        {
            bool _isNeeded       = false;
            bool _needsNewBuffer = false;
            bool _advancesRing   = false;
        };

        explicit constexpr GeometryUploadState( const U32 capacity ) noexcept
            : _capacity( capacity )
        {
        }

        void markChanged() noexcept
        {
            _isPending = true;
        }

        /// Call once per draw. The caller must carry out the returned upload.
        [[nodiscard]] Upload next( const U32 vertexCount, const U64 frameNumber ) noexcept
        {
            if ( !_isPending || vertexCount == 0u )
            {
                return {};
            }

            _isPending = false;

            const Upload upload
            {
                ._isNeeded       = true,
                ._needsNewBuffer = vertexCount > _capacity,
                ._advancesRing   = frameNumber != _lastUploadFrame
            };

            if ( upload._needsNewBuffer )
            {
                // Spare room, so that text growing letter by letter does not replace the buffer every time
                _capacity = vertexCount + vertexCount / 2u;
            }
            _lastUploadFrame = frameNumber;

            return upload;
        }

        /// Vertices that fit in one slot of the ring
        [[nodiscard]] U32 capacity() const noexcept
        {
            return _capacity;
        }

    private:
        U64  _lastUploadFrame = U64_MAX;
        U32  _capacity        = 0u;
        bool _isPending       = false;
    };

    /// Owns the buffer that a CEGUI geometry buffer draws from, and the ones it outgrew in the last frame that needed more room
    template<typename BufferPtr>
    class GeometryBufferChain
    {
    public:
        using Buffer = typename BufferPtr::element_type;

        explicit GeometryBufferChain( BufferPtr buffer ) noexcept
            : _current( MOV( buffer ) )
        {
        }

        /// Call once per draw, also when nothing needs an upload. Afterwards the current buffer is ready for that upload.
        template<typename Create>
        void prepare( const GeometryUploadState::Upload& upload, const U64 frameNumber, Create&& create )
        {
            if ( frameNumber != _replacedFrame )
            {
                // Every draw and lock that points at these has been submitted. The GPU may still be reading them, but both
                // backends hold on to the memory of a destroyed buffer until it is done.
                _replaced.clear();
            }
            if ( upload._needsNewBuffer )
            {
                // An earlier view of this frame may have recorded a draw that points at the buffer, even without an upload
                _replaced.push_back( MOV( _current ) );
                _replacedFrame = frameNumber;
                _current = create();
            }
            if ( upload._advancesRing )
            {
                _current->incQueue();
            }
        }

        [[nodiscard]] Buffer& current() const noexcept
        {
            return *_current;
        }

    private:
        vector<BufferPtr> _replaced;
        BufferPtr         _current;
        U64               _replacedFrame = U64_MAX;
    };
} // namespace Divide

#endif // DVD_GEOMETRY_UPLOAD_STATE_H_
