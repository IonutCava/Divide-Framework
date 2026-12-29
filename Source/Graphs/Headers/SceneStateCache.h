// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SCENE_STATE_CACHE_H_
#define DVD_SCENE_STATE_CACHE_H_

#include "SceneNodeFwd.h"

namespace Divide
{
    class ByteBuffer;

    /// The file that keeps a scene's state between two sessions, and how it tells the scene's nodes apart
    namespace SceneStateCache
    {
        /// Raise it whenever the layout of the file or of anything in it changes
        constexpr U16 VERSION = 3u;

        enum class OpenResult : U8
        {
            READY = 0u,
            OTHER_VERSION,
            DAMAGED
        };

        /// What tells the children of one node apart
        struct ChildKey
        {
            U64           _nameHash = 0u;
            SceneNodeType _type     = SceneNodeType::COUNT;
            /// See SceneGraphNodeDescriptor::_generated
            bool          _generated = false;
        };

        /// Writes the ID of every child, in the order of children. An ID covers the child's path from the root, so it is the
        /// same in every session that has the same nodes. The order of children with different keys has no effect.
        /// Children with equal keys are told apart by their order, and their IDs also depend on how many there are: once one of
        /// them is added or removed, nothing shows which of the others is which, so none of them keeps its ID.
        /// NodeSaveLocation::child does not fit here: it gives nodes from the scene file one location for equal names
        void ComputeChildIDs( U64 parentID, std::span<const ChildKey> children, std::span<U64> idsOut );

        /// Starts a file in an empty buffer. The state follows, then endFile
        void BeginFile( ByteBuffer& bufferOut );
        /// Completes the header that BeginFile left open
        void EndFile( ByteBuffer& bufferInOut );
        /// For a change that keeps the size of the state
        void UpdateHash( ByteBuffer& bufferInOut );
        /// Checks the whole file, so that a damaged one changes nothing in the scene. The read head moves to the state if READY
        [[nodiscard]] OpenResult OpenFile( ByteBuffer& bufferInOut, U16& versionOut );
    }
}

#endif //DVD_SCENE_STATE_CACHE_H_
