// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/MaterialExtensions.h"

namespace Divide
{

namespace
{
    [[nodiscard]] size_t HashBlock( const std::span<const float4> block ) noexcept
    {
        size_t hash = 17u;
        for ( const float4& value : block )
        {
            Util::Hash_combine( hash, std::bit_cast<U32>( value.x ), std::bit_cast<U32>( value.y ), std::bit_cast<U32>( value.z ), std::bit_cast<U32>( value.w ) );
        }
        return hash;
    }

    [[nodiscard]] F32 AsFloat( const U32 bits ) noexcept
    {
        return std::bit_cast<F32>( bits );
    }
}

namespace MaterialExtensions
{
    bool DielectricSpecular::isDefault() const noexcept
    {
        return *this == DielectricSpecular{};
    }

    F32 IORReflectance( const F32 ior ) noexcept
    {
        return SQUARED( (ior - 1.f) / (ior + 1.f) );
    }

    void BuildBlock( const std::span<const UVTransform> slotTransforms, const std::span<const bool> slotHasTexture, const DielectricSpecular& specular, const F32 transmission, vector<float4>& blockOut )
    {
        DIVIDE_ASSERT( slotTransforms.size() == slotHasTexture.size() && slotTransforms.size() <= MAX_TRANSFORM_SLOTS );

        blockOut.clear();

        U32 transformMask = 0u;
        for ( size_t slot = 0u; slot < slotTransforms.size(); ++slot )
        {
            if ( slotHasTexture[slot] && !slotTransforms[slot].isIdentity() )
            {
                transformMask |= 1u << slot;
            }
        }

        U32 features = 0u;
        if ( transformMask != 0u )
        {
            features |= to_base( Feature::TEXTURE_TRANSFORMS );
        }
        const bool hasSpecular = !specular.isDefault();
        if ( hasSpecular )
        {
            features |= to_base( Feature::DIELECTRIC_SPECULAR );
        }
        const bool hasTransmission = transmission > 0.f;
        if ( hasTransmission )
        {
            features |= to_base( Feature::TRANSMISSION );
        }

        if ( features == 0u )
        {
            return;
        }

        blockOut.reserve( HEADER_SIZE + TRANSFORM_STRIDE * to_size( std::popcount( transformMask ) ) + (hasSpecular ? DIELECTRIC_SPECULAR_STRIDE : 0u) + (hasTransmission ? TRANSMISSION_STRIDE : 0u) );
        blockOut.emplace_back( AsFloat( features ), AsFloat( transformMask ), 0.f, 0.f );

        for ( size_t slot = 0u; slot < slotTransforms.size(); ++slot )
        {
            if ( (transformMask & (1u << slot)) == 0u )
            {
                continue;
            }

            const UVAffine affine = ToAffine( slotTransforms[slot] );
            blockOut.emplace_back( affine._row0.x, affine._row0.y, affine._row0.z, 0.f );
            blockOut.emplace_back( affine._row1.x, affine._row1.y, affine._row1.z, 0.f );
        }

        if ( hasSpecular )
        {
            const F32 reflectance = IORReflectance( specular._ior );
            blockOut.emplace_back( reflectance * specular._colour.r, reflectance * specular._colour.g, reflectance * specular._colour.b, specular._factor );
        }
        if ( hasTransmission )
        {
            blockOut.emplace_back( transmission, 0.f, 0.f, 0.f );
        }
    }
} //namespace MaterialExtensions

MaterialExtensionPool::MaterialExtensionPool()
{
    clear();
}

U32 MaterialExtensionPool::acquire( const std::span<const float4> block )
{
    DIVIDE_ASSERT( !block.empty() );

    const size_t hash = HashBlock( block );
    const U32 blockSize = to_U32( block.size() );

    LockGuard<Mutex> lock( _lock );
    for ( Block& existing : _blocks )
    {
        if ( existing._hash == hash && existing._size == blockSize &&
             std::memcmp( &_data[existing._offset], block.data(), block.size_bytes() ) == 0 )
        {
            ++existing._refCount;
            return existing._offset;
        }
    }

    U32 offset = to_U32( _data.size() );
    const auto freeRange = std::ranges::find_if( _freeRanges, [blockSize]( const FreeRange& range ) noexcept
    {
        return range._size >= blockSize;
    } );

    if ( freeRange != _freeRanges.end() )
    {
        offset = freeRange->_offset;
        if ( freeRange->_size == blockSize )
        {
            _freeRanges.erase( freeRange );
        }
        else
        {
            freeRange->_offset += blockSize;
            freeRange->_size -= blockSize;
        }
    }
    else
    {
        _data.resize( _data.size() + block.size() );
    }

    std::memcpy( &_data[offset], block.data(), block.size_bytes() );
    markDirty( offset, offset + blockSize - 1u );

    _blocks.push_back( Block{ ._hash = hash, ._offset = offset, ._size = blockSize, ._refCount = 1u } );
    return offset;
}

void MaterialExtensionPool::release( const U32 offset )
{
    if ( offset == 0u )
    {
        return;
    }

    LockGuard<Mutex> lock( _lock );
    const auto it = std::ranges::find_if( _blocks, [offset]( const Block& block ) noexcept
    {
        return block._offset == offset;
    } );

    if ( !DIVIDE_ASSERT( it != _blocks.end(), "MaterialExtensionPool::release: unknown block offset" ) )
    {
        return;
    }

    if ( --it->_refCount > 0u )
    {
        return;
    }

    FreeRange freed{ ._offset = it->_offset, ._size = it->_size };
    _blocks.erase( it );

    // Merge with free neighbours so released space can hold a larger block later
    for ( auto range = _freeRanges.begin(); range != _freeRanges.end(); )
    {
        if ( range->_offset + range->_size == freed._offset )
        {
            freed._offset = range->_offset;
            freed._size += range->_size;
            range = _freeRanges.erase( range );
        }
        else if ( freed._offset + freed._size == range->_offset )
        {
            freed._size += range->_size;
            range = _freeRanges.erase( range );
        }
        else
        {
            ++range;
        }
    }

    if ( freed._offset + freed._size == to_U32( _data.size() ) )
    {
        _data.resize( freed._offset );
    }
    else
    {
        _freeRanges.push_back( freed );
    }
}

bool MaterialExtensionPool::sync( vector<float4>& mirrorOut, U32& firstChangedOut, U32& lastChangedOut )
{
    LockGuard<Mutex> lock( _lock );

    if ( mirrorOut.size() < _data.size() )
    {
        mirrorOut.resize( _data.size() );
    }

    if ( _dirtyFirst > _dirtyLast )
    {
        return false;
    }

    // A tail that was released and trimmed has nothing left to copy
    const U32 last = std::min( _dirtyLast, to_U32( _data.size() ) - 1u );
    if ( _dirtyFirst <= last )
    {
        std::memcpy( &mirrorOut[_dirtyFirst], &_data[_dirtyFirst], (last - _dirtyFirst + 1u) * sizeof( float4 ) );
    }

    firstChangedOut = _dirtyFirst;
    lastChangedOut = last;
    _dirtyFirst = U32_MAX;
    _dirtyLast = 0u;
    return firstChangedOut <= lastChangedOut;
}

size_t MaterialExtensionPool::size() const
{
    LockGuard<Mutex> lock( _lock );
    return _data.size();
}

size_t MaterialExtensionPool::blockCount() const
{
    LockGuard<Mutex> lock( _lock );
    return _blocks.size();
}

void MaterialExtensionPool::clear()
{
    LockGuard<Mutex> lock( _lock );
    _blocks.clear();
    _freeRanges.clear();
    // Offset 0 is reserved: a material without a block points there
    _data.assign( 1u, float4{ 0.f, 0.f, 0.f, 0.f } );
    _dirtyFirst = 0u;
    _dirtyLast = 0u;
}

void MaterialExtensionPool::markDirty( const U32 first, const U32 last ) noexcept
{
    _dirtyFirst = std::min( _dirtyFirst, first );
    _dirtyLast = std::max( _dirtyLast, last );
}

} //namespace Divide
