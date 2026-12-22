// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/ByteBuffer.h"
#include "Graphs/Headers/SceneStateCache.h"

namespace Divide
{
    namespace
    {
        struct TestNode
        {
            const char*           _name      = "";
            I32                   _state     = 0;
            SceneNodeType         _type      = SceneNodeType::TYPE_TRANSFORM;
            bool                  _generated = false;
            std::vector<TestNode> _children{};
        };

        template<typename Node, typename Visitor>
        void ForEachNode( Node& node, const U64 nodeID, Visitor&& visit )
        {
            visit( node, nodeID );

            std::vector<SceneStateCache::ChildKey> keys;
            for ( const TestNode& child : node._children )
            {
                keys.push_back( { ._nameHash = _ID( child._name ), ._type = child._type, ._generated = child._generated } );
            }
            std::vector<U64> childIDs( keys.size() );
            SceneStateCache::ComputeChildIDs( nodeID, keys, childIDs );
            for ( size_t i = 0u; i < childIDs.size(); ++i )
            {
                ForEachNode( node._children[i], childIDs[i], visit );
            }
        }

        [[nodiscard]] ByteBuffer Save( const TestNode& root )
        {
            ByteBuffer buffer;
            SceneStateCache::BeginFile( buffer );
            ForEachNode( root, _ID( root._name ), [&buffer]( const TestNode& node, const U64 nodeID )
            {
                buffer << nodeID;
                const size_t block = buffer.beginBlock();
                buffer << node._state;
                buffer.endBlock( block );
            } );
            SceneStateCache::EndFile( buffer );
            return buffer;
        }

        /// Returns how many records had no node, or nothing if the file was refused
        [[nodiscard]] std::optional<U32> Load( TestNode& root, ByteBuffer buffer )
        {
            U16 version = 0u;
            if ( SceneStateCache::OpenFile( buffer, version ) != SceneStateCache::OpenResult::READY )
            {
                return std::nullopt;
            }

            std::unordered_map<U64, TestNode*> nodes;
            ForEachNode( root, _ID( root._name ), [&nodes]( TestNode& node, const U64 nodeID )
            {
                CHECK( nodes.emplace( nodeID, &node ).second );
            } );

            U32 missingCount = 0u;
            while ( buffer.bufferSize() > sizeof( ByteBuffer::BUFFER_FORMAT_VERSION ) )
            {
                U64 nodeID = 0u;
                size_t blockEnd = 0u;
                buffer >> nodeID;
                REQUIRE( buffer.readBlock( blockEnd ) );
                if ( const auto it = nodes.find( nodeID ); it != nodes.end() )
                {
                    buffer >> it->second->_state;
                }
                else
                {
                    ++missingCount;
                }
                DIVIDE_UNUSED( buffer.rpos( blockEnd ) );
            }
            return missingCount;
        }

        /// Two instances of one model, as glTF scenes have them, and nodes added by hand
        [[nodiscard]] TestNode MakeScene( const bool hasState )
        {
            const auto state = [hasState]( const I32 value ) { return hasState ? value : 0; };
            const auto robot = [&state]( const char* name, const I32 base )
            {
                return TestNode{ name, state( base ), SceneNodeType::TYPE_MESH, false,
                {
                    { "Arm", state( base + 1 ), SceneNodeType::TYPE_TRANSFORM, true, { { "Hand", state( base + 2 ), SceneNodeType::TYPE_SUBMESH, true } } },
                    { "Arm", state( base + 3 ), SceneNodeType::TYPE_TRANSFORM, true, { { "Hand", state( base + 4 ), SceneNodeType::TYPE_SUBMESH, true } } },
                    { "Arm", state( base + 5 ), SceneNodeType::TYPE_TRANSFORM, false }
                } };
            };
            return TestNode{ "ROOT", state( 1 ), SceneNodeType::TYPE_TRANSFORM, false, { robot( "Robot1", 10 ), robot( "Robot2", 20 ), { "Lamp", state( 30 ) } } };
        }
    }

    TEST_CASE( "Nodes that share a name keep their own saved state", "[scene_graph][serialisation]" )
    {
        TestNode scene = MakeScene( false );
        REQUIRE( Load( scene, Save( MakeScene( true ) ) ) == 0u );

        for ( const size_t robot : { 0u, 1u } )
        {
            const TestNode& node = scene._children[robot];
            const I32 base = to_I32( robot + 1u ) * 10;
            CHECK( node._state == base );
            CHECK( node._children[0]._state == base + 1 );
            CHECK( node._children[0]._children[0]._state == base + 2 );
            CHECK( node._children[1]._state == base + 3 );
            CHECK( node._children[1]._children[0]._state == base + 4 );
            CHECK( node._children[2]._state == base + 5 );
        }
        CHECK( scene._children[2]._state == 30 );
    }

    TEST_CASE( "Saved scene state follows a scene that changed", "[scene_graph][serialisation]" )
    {
        const ByteBuffer save = Save( MakeScene( true ) );
        TestNode scene = MakeScene( false );

        SECTION( "Siblings with different names can change places" )
        {
            std::ranges::reverse( scene._children );
            CHECK( Load( scene, save ) == 0u );
            CHECK( scene._children[0]._state == 30 );
            CHECK( scene._children[1]._state == 20 );
            CHECK( scene._children[2]._children[1]._children[0]._state == 14 );
        }

        SECTION( "A removed node loses its state together with its children" )
        {
            scene._children.erase( scene._children.begin() );
            CHECK( Load( scene, save ) == 6u );
            CHECK( scene._children[0]._state == 20 );
            CHECK( scene._children[0]._children[1]._children[0]._state == 24 );
            CHECK( scene._children[1]._state == 30 );
        }

        SECTION( "An added node keeps the state from the scene" )
        {
            scene._children.insert( scene._children.begin(), TestNode{ "Crate", 7 } );
            CHECK( Load( scene, save ) == 0u );
            CHECK( scene._children[0]._state == 7 );
            CHECK( scene._children[1]._state == 10 );
            CHECK( scene._children[3]._state == 30 );
        }

        SECTION( "A node under another parent does not take its old state along" )
        {
            scene._children[0]._children.push_back( scene._children[2] );
            scene._children.pop_back();
            CHECK( Load( scene, save ) == 1u );
            CHECK( scene._children[0]._children[3]._state == 0 );
        }

        SECTION( "Without one of two namesakes nothing tells which one is left" )
        {
            std::vector<TestNode>& arms = scene._children[0]._children;
            arms.erase( arms.begin() );
            CHECK( Load( scene, save ) == 4u );
            CHECK( arms[0]._state == 0 );
            CHECK( arms[0]._children[0]._state == 0 );
            CHECK( arms[1]._state == 15 );
            CHECK( scene._children[1]._children[0]._state == 21 );
        }

        SECTION( "A node of another type under the same name is another node" )
        {
            scene._children[2]._type = SceneNodeType::TYPE_BOX_3D;
            CHECK( Load( scene, save ) == 1u );
            CHECK( scene._children[2]._state == 0 );
        }
    }

    TEST_CASE( "A saved scene state is refused whole unless it is intact and current", "[scene_graph][serialisation]" )
    {
        const ByteBuffer save = Save( MakeScene( true ) );
        U16 version = 0u;

        const auto copyBytes = [&save]( const size_t size )
        {
            ByteBuffer copy;
            copy.append( save.contents(), size );
            return copy;
        };

        SECTION( "The format byte at the end of a file is no damage" )
        {
            ByteBuffer file = copyBytes( save.wpos() );
            file << ByteBuffer::BUFFER_FORMAT_VERSION;
            CHECK( SceneStateCache::OpenFile( file, version ) == SceneStateCache::OpenResult::READY );
        }

        SECTION( "A shortened file" )
        {
            for ( size_t size = 0u; size < save.wpos(); ++size )
            {
                ByteBuffer file = copyBytes( size );
                CHECK( SceneStateCache::OpenFile( file, version ) == SceneStateCache::OpenResult::DAMAGED );
            }
        }

        SECTION( "A changed byte" )
        {
            for ( size_t position = sizeof( SceneStateCache::VERSION ); position < save.wpos(); ++position )
            {
                ByteBuffer file = copyBytes( save.wpos() );
                file.put( position, static_cast<Byte>( to_U8( save[position] ) ^ 0x10u ) );
                CHECK( SceneStateCache::OpenFile( file, version ) == SceneStateCache::OpenResult::DAMAGED );
            }
        }

        SECTION( "Another version" )
        {
            ByteBuffer file = copyBytes( save.wpos() );
            file.put( 0u, U16{ 1u } );
            CHECK( SceneStateCache::OpenFile( file, version ) == SceneStateCache::OpenResult::OTHER_VERSION );
            CHECK( version == 1u );
        }
    }
}
