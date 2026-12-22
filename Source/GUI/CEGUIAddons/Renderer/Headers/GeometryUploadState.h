// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_GEOMETRY_UPLOAD_STATE_H_
#define DVD_GEOMETRY_UPLOAD_STATE_H_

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
} // namespace Divide

#endif // DVD_GEOMETRY_UPLOAD_STATE_H_
