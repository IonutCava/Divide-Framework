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

            constexpr size_t STATE_OFFSET = sizeof( VERSION ) + sizeof( Header );

            [[nodiscard]] U64 HashState( const ByteBuffer& buffer, const size_t stateSize ) noexcept
            {
                return SourceIndex::HashBytes( reinterpret_cast<const U8*>( buffer.contents() + STATE_OFFSET ), stateSize );
            }
        }

        void ComputeChildIDs( const U64 parentID, const std::span<const ChildKey> children, const std::span<U64> idsOut )
        {
            DIVIDE_ASSERT( children.size() == idsOut.size() );

            struct Namesakes
            {
                U32 _count = 0u;
                U32 _next  = 0u;
            };

            hashMap<U64, Namesakes> namesakes;
            for ( size_t i = 0u; i < children.size(); ++i )
            {
                const ChildKey& key = children[i];
                size_t hash = to_size( parentID );
                Util::Hash_combine( hash, key._nameHash, to_U32( key._type ), key._generated ? 1u : 0u );
                idsOut[i] = to_U64( hash );
                ++namesakes[idsOut[i]]._count;
            }

            for ( U64& id : idsOut )
            {
                Namesakes& group = namesakes[id];
                size_t hash = to_size( id );
                Util::Hash_combine( hash, group._next++, group._count );
                id = to_U64( hash );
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
