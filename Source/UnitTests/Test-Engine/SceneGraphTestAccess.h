// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SCENE_GRAPH_TEST_ACCESS_H_
#define DVD_SCENE_GRAPH_TEST_ACCESS_H_

#include "Graphs/Headers/SceneGraph.h"

namespace Divide::Attorney
{
    class SceneGraphTestAccess
    {
      public:
        /// Other frame listeners, such as the graphics device, need more than these tests set up
        [[nodiscard]] static bool FrameEnded( Divide::SceneGraph& graph ) { return graph.frameEnded( FrameEvent{} ); }

        /// Nodes whose events the next update delivers
        [[nodiscard]] static vector<const SceneGraphNode*> NodesWithEvents( const Divide::SceneGraph& graph )
        {
            return { graph._nodeEventQueue.begin(), graph._nodeEventQueue.end() };
        }

        /// Collisions found for a spatial change of the node
        [[nodiscard]] static size_t CollisionsAfterMove( Divide::SceneGraph& graph, const SceneGraphNode& node )
        {
            graph._intersectionsCache.resize( 0 );
            graph.onNodeSpatialChange( node );
            return std::exchange( graph._intersectionsCache, {} ).size();
        }
    };
}

#endif // DVD_SCENE_GRAPH_TEST_ACCESS_H_
