// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SceneStateCache.h"

#include "Core/Headers/ByteBuffer.h"
#include "Core/Math/Headers/MathHelper.h"
#include "Utility/Headers/SourceIndex.h"

namespace Divide
{
    namespace SceneStateCache
    {
        namespace
        {
            struct Header
            {
                U64 _stateSize = 0u;
                U64 _stateHash = 0u;
            };

            /// Position of a child among the children with an equal key, and how many of those there are
            struct Namesakes
            {
                U32 _next  = 0u;
                U32 _count = 0u;
            };

            /// Up to this many children are compared with each other, which needs no allocation
            constexpr size_t SMALL_GROUP = 32u;

            constexpr size_t STATE_OFFSET = sizeof( VERSION ) + sizeof( Header );

            [[nodiscard]] U64 HashState( const ByteBuffer& buffer, const size_t stateSize ) noexcept
            {
                return SourceIndex::HashBytes( reinterpret_cast<const U8*>( buffer.contents() + STATE_OFFSET ), stateSize );
            }
        }

        void ComputeChildIDs( const U64 parentID, const std::span<const ChildKey> children, const std::span<U64> idsOut )
        {
            DIVIDE_ASSERT( children.size() == idsOut.size() );

            for ( size_t i = 0u; i < children.size(); ++i )
            {
                const ChildKey& key = children[i];
                size_t hash = to_size( parentID );
                Util::Hash_combine( hash, key._nameHash, to_U32( key._type ), key._generated ? 1u : 0u );
                idsOut[i] = to_U64( hash );
            }

            const auto addOrder = []( U64& idInOut, const Namesakes& order )
            {
                size_t hash = to_size( idInOut );
                Util::Hash_combine( hash, order._next, order._count );
                idInOut = to_U64( hash );
            };

            if ( idsOut.size() <= SMALL_GROUP )
            {
                std::array<Namesakes, SMALL_GROUP> orders{};
                for ( size_t i = 0u; i < idsOut.size(); ++i )
                {
                    for ( size_t j = 0u; j < idsOut.size(); ++j )
                    {
                        if ( idsOut[j] == idsOut[i] )
                        {
                            orders[i]._next += j < i ? 1u : 0u;
                            ++orders[i]._count;
                        }
                    }
                }
                for ( size_t i = 0u; i < idsOut.size(); ++i )
                {
                    addOrder( idsOut[i], orders[i] );
                }
                return;
            }

            hashMap<U64, Namesakes> namesakes;
            namesakes.reserve( idsOut.size() );
            for ( const U64 id : idsOut )
            {
                ++namesakes[id]._count;
            }
            for ( U64& id : idsOut )
            {
                Namesakes& group = namesakes[id];
                addOrder( id, group );
                ++group._next;
            }
        }

        void BeginFile( ByteBuffer& bufferOut )
        {
            DIVIDE_ASSERT( bufferOut.wpos() == 0u );

            bufferOut << VERSION;
            bufferOut << Header{};
        }

        void EndFile( ByteBuffer& bufferInOut )
        {
            DIVIDE_ASSERT( bufferInOut.wpos() >= STATE_OFFSET );

            const size_t stateSize = bufferInOut.wpos() - STATE_OFFSET;
            const Header header
            {
                ._stateSize = stateSize,
                ._stateHash = HashState( bufferInOut, stateSize )
            };
            bufferInOut.put( sizeof( VERSION ), header );
        }

        void UpdateHash( ByteBuffer& bufferInOut )
        {
            Header header{};
            bufferInOut.readNoSkipFrom( sizeof( VERSION ), header );
            header._stateHash = HashState( bufferInOut, to_size( header._stateSize ) );
            bufferInOut.put( sizeof( VERSION ), header );
        }

        OpenResult OpenFile( ByteBuffer& bufferInOut, U16& versionOut )
        {
            versionOut = 0u;
            if ( bufferInOut.bufferSize() < sizeof( VERSION ) )
            {
                return OpenResult::DAMAGED;
            }

            bufferInOut >> versionOut;
            if ( versionOut != VERSION )
            {
                return OpenResult::OTHER_VERSION;
            }

            Header header{};
            if ( bufferInOut.bufferSize() < sizeof( header ) )
            {
                return OpenResult::DAMAGED;
            }
            bufferInOut >> header;

            // ByteBuffer can add its own format byte at the end of a file
            const size_t available = bufferInOut.bufferSize();
            if ( header._stateSize > available || available - header._stateSize > sizeof( ByteBuffer::BUFFER_FORMAT_VERSION ) ||
                 HashState( bufferInOut, to_size( header._stateSize ) ) != header._stateHash )
            {
                return OpenResult::DAMAGED;
            }

            return OpenResult::READY;
        }
    }
}
