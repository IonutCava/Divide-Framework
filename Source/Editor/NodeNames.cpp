// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/NodeNames.h"
#include "Headers/NodeCatalogue.h"

#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Utility/Headers/XMLParser.h"

namespace Divide
{
    namespace
    {
        /// A model creates it and decides about its name
        [[nodiscard]] bool IsModelPart( const XML::SceneNode& node ) noexcept
        {
            return node.generated || node.typeHash == _ID( "SUBMESH" );
        }

        [[nodiscard]] NodeSaveLocation LocationOf( const XML::SceneNode& node, const NodeSaveLocation& parentLocation ) noexcept
        {
            return parentLocation.child( node.name.c_str(), node.generated, node.sameNameIndex );
        }

        void RenameParts( XML::SceneNode& modelInOut, const std::string_view oldName, const std::string_view newName )
        {
            for ( XML::SceneNode& child : modelInOut.children )
            {
                if ( !IsModelPart( child ) )
                {
                    continue;
                }
                if ( !child.generated )
                {
                    child.name = RenamedPart( child.name.c_str(), oldName, newName );
                }
                RenameParts( child, oldName, newName );
            }
        }

        [[nodiscard]] XML::SceneNode Renamed( const XML::SceneNode& node, const std::string_view name )
        {
            XML::SceneNode ret = node;
            ret.name = Str<64>( name.data(), name.size() );
            ret.sameNameIndex = 0u;
            RenameParts( ret, node.name.c_str(), name );
            return ret;
        }
    }

    NodeNames::NodeNames( const SceneGraph& sceneGraph )
    {
        const SceneGraphNode& root = *sceneGraph.getRoot();
        add( root, root.saveLocation() );
    }

    void NodeNames::add( const SceneGraphNode& node, const NodeSaveLocation& location )
    {
        _names.insert( node.name().c_str() );
        _files.insert( location.fileName() );

        const SceneGraphNode::ChildContainer& children = node.getChildren();
        SharedLock<SharedMutex> r_lock( children._lock );
        hashMap<U64, U32> generatedOccurrences;
        for ( size_t i = 0u; i < children._data.size(); ++i )
        {
            const SceneGraphNode& child = *children.authoredAt( i ); // Stop brings back what gameplay removed
            const U32 occurrence = child.generated() ? generatedOccurrences[child.nameHash()]++ : 0u;
            add( child, location.child( child.name().c_str(), child.generated(), occurrence ) );
        }
    }

    void NodeNames::take( XML::SceneNode& nodeInOut, const NodeSaveLocation& parentLocation )
    {
        take( nodeInOut, parentLocation, false );
    }

    void NodeNames::takeForCopy( XML::SceneNode& copyInOut, const NodeSaveLocation& parentLocation )
    {
        take( copyInOut, parentLocation, true );
    }

    void NodeNames::take( XML::SceneNode& nodeInOut, const NodeSaveLocation& parentLocation, const bool isCopy )
    {
        if ( !IsModelPart( nodeInOut ) && ( isCopy || isFileTaken( nodeInOut, parentLocation ) ) )
        {
            const Str<64> name = UniqueCopyName( nodeInOut.name.c_str(), [this, &nodeInOut, &parentLocation]( const std::string_view candidate )
            {
                const XML::SceneNode renamed = Renamed( nodeInOut, candidate );
                return isNameTaken( renamed ) || isFileTaken( renamed, parentLocation );
            } );
            nodeInOut = Renamed( nodeInOut, name.c_str() );
        }

        const NodeSaveLocation location = LocationOf( nodeInOut, parentLocation );
        _names.insert( nodeInOut.name.c_str() );
        _files.insert( location.fileName() );
        for ( XML::SceneNode& child : nodeInOut.children )
        {
            take( child, location, isCopy );
        }
    }

    bool NodeNames::isNameTaken( const XML::SceneNode& node ) const
    {
        // Models repeat the names of the nodes that they generate
        const bool taken = !node.generated && _names.contains( node.name.c_str() );
        return taken || std::ranges::any_of( node.children, [this]( const XML::SceneNode& child )
        {
            return IsModelPart( child ) && isNameTaken( child );
        } );
    }

    bool NodeNames::isFileTaken( const XML::SceneNode& node, const NodeSaveLocation& parentLocation ) const
    {
        const NodeSaveLocation location = LocationOf( node, parentLocation );
        const bool taken = _files.contains( location.fileName() );
        return taken || std::ranges::any_of( node.children, [this, &location]( const XML::SceneNode& child )
        {
            return IsModelPart( child ) && isFileTaken( child, location );
        } );
    }
} //namespace Divide
