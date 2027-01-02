// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_NODE_NAMES_H_
#define DVD_EDITOR_NODE_NAMES_H_

#include "Platform/File/Headers/FileManagement.h"

#include <set>

namespace Divide
{
    class SceneGraph;
    class SceneGraphNode;
    struct NodeSaveLocation;

    namespace XML
    {
        struct SceneNode;
    }

    /// The names of all nodes and of the files that save them. Case doesn't count, as in file names on some systems
    class NodeNames
    {
    public:
        explicit NodeNames( const SceneGraph& sceneGraph );

        /// For a node that is about to be added with everything below it. Each one whose file is taken gets a new name
        void take( XML::SceneNode& nodeInOut, const NodeSaveLocation& parentLocation );
        /// The same, but each one gets a new name
        void takeForCopy( XML::SceneNode& copyInOut, const NodeSaveLocation& parentLocation );

    private:
        void add( const SceneGraphNode& node, const NodeSaveLocation& location );
        void take( XML::SceneNode& nodeInOut, const NodeSaveLocation& parentLocation, bool isCopy );
        [[nodiscard]] bool isNameTaken( const XML::SceneNode& node ) const;
        [[nodiscard]] bool isFileTaken( const XML::SceneNode& node, const NodeSaveLocation& parentLocation ) const;

    private:
        std::set<string, FileNameLess> _names;
        std::set<string, FileNameLess> _files;
    };
} //namespace Divide

#endif //DVD_EDITOR_NODE_NAMES_H_
