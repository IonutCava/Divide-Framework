// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TRANSFORM_EDIT_H_
#define DVD_TRANSFORM_EDIT_H_

#include "Core/Math/Headers/TransformInterface.h"

namespace Divide
{
    class ByteBuffer;

    /// Whether a node's transform was edited since the scene file was last written, and how the saved scene state keeps that
    /// edit until then. Movement that is not an edit, such as physics, never counts.
    /// Not thread safe: a node is loaded, edited and saved by one thread at a time.
    class TransformEdit
    {
      public:
        enum class LoadResult : U8
        {
            /// The state holds no edit
            NONE = 0u,
            RESTORED,
            /// The scene file has another transform than the one that was edited, so the edit was dropped. Never the answer while
            /// that is unknown, because the node's file is missing or unreadable
            OUTDATED
        };

        /// Identifies a transform by the exact numbers in the scene file. Never compare it with a node that has none (0)
        [[nodiscard]] static U64 FileID( const float3& position, const vec3<Angle::DEGREES_F>& orientation, const float3& scale ) noexcept;

        /// partsMask (TransformType bits) names the parts that were edited. The other values count only if there is no edit yet
        void onEdited( const TransformValues& values, U32 partsMask );

        /// The node now has the transform from the scene file
        void onFileRead( U64 fileID ) noexcept;
        /// These values were collected for the scene file, which gets the defaults. They can differ from an edit that a game save
        /// restored. The edit stays until onFileWriteEnd tells that the file has it
        void onFileWriteStart( U64 fileID, const TransformValues& values ) noexcept;
        /// writtenFileID is the transform that the node's file has now, or 0 if this node's file was not written. It is another one
        /// than this node's if a node with the same file name was written later. The edit then stays.
        void onFileWriteEnd( U64 writtenFileID ) noexcept;
        /// The transform in a write that has not ended yet, or 0
        [[nodiscard]] U64 pendingFileID() const noexcept { return _pendingFileID; }

        /// Writes the edited values, wherever the node is now. Saving changes nothing: every later save writes the edit again
        void save( ByteBuffer& outputBuffer ) const;
        /// Changes valuesInOut only if it returns RESTORED. The next save then writes the edit again
        [[nodiscard]] LoadResult load( ByteBuffer& inputBuffer, TransformValues& valuesInOut );
        /// Makes load return NONE for the edit at the read head. Returns whether there was one
        static bool DropSaved( ByteBuffer& bufferInOut );

        [[nodiscard]] bool edited() const noexcept { return _editedValues != nullptr; }
        /// Null without an edit
        [[nodiscard]] const TransformValues* editedValues() const noexcept { return _editedValues.get(); }

      private:
        /// The transform in the scene file, or 0 if the file has none for this node or could not be read
        U64                              _fileID        = 0u;
        U64                              _pendingFileID = 0u;
        std::unique_ptr<TransformValues> _editedValues; ///< Null without an edit
        bool                             _writesEdit = false; ///< The write that has not ended yet has the edit
    };
} //namespace Divide

#endif //DVD_TRANSFORM_EDIT_H_
