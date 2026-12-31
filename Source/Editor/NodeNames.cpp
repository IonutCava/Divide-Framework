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
        [[nodiscard]] string LowerCase( const std::string_view text )
        {
            string ret{ text };
            for ( char& character : ret )
            {
                character = static_cast<char>( std::tolower( static_cast<U8>( character ) ) );
            }
            return ret;
        }

        /// A model creates it and decides about its name
        [[nodiscard]] bool IsModelPart( const XML::SceneNode& node ) noexcept
        {
            return node.generated || node.typeHash == _ID( "SUBMESH" );
        }

        [[nodiscard]] NodeSaveLocation LocationOf( const XML::SceneNode& node, const NodeSaveLocation& parentLocation ) noexcept
        {
            return parentLocation.child( node.name.c_str(), node.generated, node.sameNameIndex );
        }

        /// Mesh::addSubMeshNode names the parts of a model after it
        void RenameParts( XML::SceneNode& modelInOut, const std::string_view oldName, const std::string_view newName )
        {
            for ( XML::SceneNode& child : modelInOut.children )
            {
                if ( !IsModelPart( child ) )
                {
                    continue;
                }
                const std::string_view partName = child.name.c_str();
                if ( !child.generated && partName.starts_with( oldName ) && partName.substr( oldName.size() ).starts_with( '_' ) )
                {
                    child.name = Util::StringFormat<Str<64>>( "{}{}", newName, partName.substr( oldName.size() ) );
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
        _names.insert( LowerCase( node.name().c_str() ) );
        _files.insert( LowerCase( location.fileName() ) );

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
        if ( !IsModelPart( nodeInOut ) && isFileTaken( nodeInOut, parentLocation ) )
        {
            const Str<64> name = UniqueNodeName( nodeInOut.name.c_str(), [this, &nodeInOut, &parentLocation]( const std::string_view candidate )
            {
                const XML::SceneNode renamed = Renamed( nodeInOut, candidate );
                return isNameTaken( renamed ) || isFileTaken( renamed, parentLocation );
            } );
            nodeInOut = Renamed( nodeInOut, name.c_str() );
        }

        const NodeSaveLocation location = LocationOf( nodeInOut, parentLocation );
        _names.insert( LowerCase( nodeInOut.name.c_str() ) );
        _files.insert( LowerCase( location.fileName() ) );
        for ( XML::SceneNode& child : nodeInOut.children )
        {
            take( child, location );
        }
    }

    bool NodeNames::isNameTaken( const XML::SceneNode& node ) const
    {
        // Models repeat the names of the nodes that they generate
        const bool taken = !node.generated && _names.contains( LowerCase( node.name.c_str() ) );
        return taken || std::ranges::any_of( node.children, [this]( const XML::SceneNode& child )
        {
            return IsModelPart( child ) && isNameTaken( child );
        } );
    }

    bool NodeNames::isFileTaken( const XML::SceneNode& node, const NodeSaveLocation& parentLocation ) const
    {
        const NodeSaveLocation location = LocationOf( node, parentLocation );
        const bool taken = _files.contains( LowerCase( location.fileName() ) );
        return taken || std::ranges::any_of( node.children, [this, &location]( const XML::SceneNode& child )
        {
            return IsModelPart( child ) && isFileTaken( child, location );
        } );
    }
} //namespace Divide
