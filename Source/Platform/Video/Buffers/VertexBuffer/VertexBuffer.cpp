

#include "Headers/VertexBuffer.h"

#include "Core/Headers/ByteBuffer.h"
#include "Platform/Headers/PlatformRuntime.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/LockManager.h"
#include "Utility/Headers/Localization.h"

namespace Divide {

constexpr U16 BYTE_BUFFER_VERSION = 4u;
static_assert(sizeof(VertexBuffer::Colour) == 4u * sizeof(U16));

namespace {
// Once vertex buffers reach a certain size, the for loop grows really really fast up to millions of iterations.
// Multiple if-checks per loop are not an option, so do some template hacks to speed this function up
// Side streams (colours, the second UV set) sit between the tangent and the bones and are written by FillSideStream
template<bool TexCoords, bool Normals, bool Tangents, bool Bones>
void FillSmallData4(const vector<VertexBuffer::Vertex>& dataIn, Byte* dataOut, const size_t sideStreamBytes) noexcept
{
    for (const VertexBuffer::Vertex& data : dataIn)
    {
        std::memcpy(dataOut, data._position._v, sizeof data._position);
        dataOut += sizeof data._position;

        if constexpr (TexCoords)
        {
            std::memcpy(dataOut, data._texcoord._v, sizeof data._texcoord);
            dataOut += sizeof data._texcoord;
        }

        if constexpr(Normals)
        {
            std::memcpy(dataOut, &data._normal, sizeof data._normal);
            dataOut += sizeof data._normal;
        }

        if constexpr(Tangents)
        {
            std::memcpy(dataOut, &data._tangent, sizeof data._tangent);
            dataOut += sizeof data._tangent;
        }

        dataOut += sideStreamBytes;

        if constexpr(Bones)
        {
            std::memcpy(dataOut, data._weights._v, sizeof data._weights);
            dataOut += sizeof data._weights;

            std::memcpy(dataOut, data._indices._v, sizeof data._indices );
            dataOut += sizeof data._indices;
        }
    }
}

template <bool TexCoords, bool Normals, bool Tangents>
void FillSmallData3(const vector<VertexBuffer::Vertex>& dataIn, Byte* dataOut, const size_t sideStreamBytes, const bool bones) noexcept
{
    if (bones)
    {
        FillSmallData4<TexCoords, Normals, Tangents, true>(dataIn, dataOut, sideStreamBytes);
    }
    else
    {
        FillSmallData4<TexCoords, Normals, Tangents, false>(dataIn, dataOut, sideStreamBytes);
    }
}

template <bool TexCoords, bool Normals>
void FillSmallData2(const vector<VertexBuffer::Vertex>& dataIn, Byte* dataOut, const bool tangents, const size_t sideStreamBytes, const bool bones) noexcept
{
    if (tangents)
    {
        FillSmallData3<TexCoords, Normals, true>(dataIn, dataOut, sideStreamBytes, bones);
    }
    else
    {
        FillSmallData3<TexCoords, Normals, false>(dataIn, dataOut, sideStreamBytes, bones);
    }
}

template <bool TexCoords>
void FillSmallData1(const vector<VertexBuffer::Vertex>& dataIn, Byte* dataOut, const bool normals, const bool tangents, const size_t sideStreamBytes, const bool bones) noexcept
{
    if (normals)
    {
        FillSmallData2<TexCoords, true>(dataIn, dataOut, tangents, sideStreamBytes, bones);
    }
    else
    {
        FillSmallData2<TexCoords, false>(dataIn, dataOut, tangents, sideStreamBytes, bones);
    }
}

void FillSmallData(const vector<VertexBuffer::Vertex>& dataIn, Byte* dataOut, const bool texCoords, const bool normals, const bool tangents, const size_t sideStreamBytes, const bool bones) noexcept
{
    if (texCoords)
    {
        FillSmallData1<true>(dataIn, dataOut, normals, tangents, sideStreamBytes, bones);
    }
    else
    {
        FillSmallData1<false>(dataIn, dataOut, normals, tangents, sideStreamBytes, bones);
    }
}

template<typename T>
void FillSideStream(const vector<T>& valuesIn, Byte* dataOut, const size_t offset, const size_t stride) noexcept
{
    dataOut += offset;
    for (const T& value : valuesIn)
    {
        std::memcpy(dataOut, value._v, sizeof value);
        dataOut += stride;
    }
}

} //namespace

VertexBuffer::VertexBuffer(GFXDevice& context, const Descriptor& descriptor )
    : GraphicsResource(context, Type::BUFFER, getGUID(), descriptor._name.empty() ? 0 : _ID(descriptor._name.c_str()))
    , _descriptor(descriptor)
{
    _internalVB = context.newGPUBuffer( 1u, _descriptor._name );
    _internalIB = context.newGPUBuffer( 1u, _descriptor._name );
    _handles[0] = _internalVB->_handle;
    _handles[1] = _internalIB->_handle;
}

void VertexBuffer::setVertexCount(const size_t size)
{
    resizeVertexCount(size, {});
}

size_t VertexBuffer::getVertexCount() const noexcept
{
    return _data.size();
}


const vector<VertexBuffer::Vertex>& VertexBuffer::getVertices() const noexcept
{
    return _data;
}

void VertexBuffer::reserveIndexCount(const size_t size)
{
    _indices.reserve(size);
}

void VertexBuffer::resizeVertexCount(const size_t size, const Vertex& defaultValue)
{
    _dataLayoutChanged = true;
    _data.resize(size, defaultValue);
    if (!_colours.empty())
    {
        _colours.resize(size, Colour{ U16_MAX });
    }
    if (_useAttribute[to_base(AttribLocation::TEXCOORD1)])
    {
        _texCoords1.resize(size, float2{ 0.f, 0.f });
    }
    _refreshQueued = true;
}

const float3& VertexBuffer::getPosition(const U32 index) const
{
    return _data[index]._position;
}

float2 VertexBuffer::getTexCoord(const U32 index) const
{
    return _data[index]._texcoord;
}

F32 VertexBuffer::getNormal(const U32 index) const
{
    return _data[index]._normal;
}

F32 VertexBuffer::getNormal(const U32 index, float3& normalOut) const
{
    const F32 normal = getNormal(index);
    Util::UNPACK_VEC3(normal, normalOut.x, normalOut.y, normalOut.z);
    return normal;
}

F32 VertexBuffer::getTangent(const U32 index) const
{
    return _data[index]._tangent;
}

F32 VertexBuffer::getTangent(const U32 index, float3& tangentOut) const
{
    const F32 tangent = getTangent(index);
    UnpackTangent(tangent, tangentOut);
    return tangent;
}

vec4<U8> VertexBuffer::getBoneIndices(const U32 index) const
{
    return _data[index]._indices;
}

vec4<U8> VertexBuffer::getBoneWeightsPacked(const U32 index) const
{
    return _data[index]._weights;
}

float4 VertexBuffer::getBoneWeights(const U32 index) const
{
    const vec4<U8>& weight = _data[index]._weights;
    return float4(UNORM_CHAR_TO_FLOAT(weight.x),
                  UNORM_CHAR_TO_FLOAT(weight.y),
                  UNORM_CHAR_TO_FLOAT(weight.z),
                  UNORM_CHAR_TO_FLOAT(weight.w));
}

size_t VertexBuffer::getIndexCount() const noexcept
{
    return _indices.size();
}

U32 VertexBuffer::getIndex(const size_t index) const
{
    DIVIDE_ASSERT(index < getIndexCount());
    return _indices[index];
}

const vector<U32>& VertexBuffer::getIndices() const noexcept
{
    return _indices;
}

void VertexBuffer::addIndex(const U32 index)
{
    DIVIDE_ASSERT( !_descriptor._smallIndices || index <= U16_MAX);
    _indices.push_back(index);
    _indicesChanged = true;
}

void VertexBuffer::addIndices(const vector<U16>& indices)
{
    eastl::transform(eastl::cbegin(indices),
                     eastl::cend(indices),
                     back_inserter(_indices),
                     [](const U16 val) noexcept { return static_cast<U32>(val); });

    _indicesChanged = true;
}

void VertexBuffer::addIndices(const vector<U32>& indices)
{
    _indices.insert(eastl::cend(_indices), eastl::cbegin(indices), eastl::cend(_indices));
    _indicesChanged = true;
}

void VertexBuffer::addRestartIndex()
{
    addIndex( _descriptor._smallIndices ? PRIMITIVE_RESTART_INDEX_S : PRIMITIVE_RESTART_INDEX_L );
}

void VertexBuffer::modifyPositionValues(const U32 indexOffset, const vector<float3>& newValues)
{
    DIVIDE_ASSERT(indexOffset + newValues.size() - 1 < _data.size());
    DIVIDE_ASSERT( _refreshQueued || _descriptor._allowDynamicUpdates || _data.empty(), "VertexBuffer error: Modifying static buffers after creation is not allowed!");

    vector<Vertex>::iterator it = _data.begin() + indexOffset;
    for (const float3& value : newValues)
    {
        it++->_position.set(value);
    }

    _dataLayoutChanged = _dataLayoutChanged || !_useAttribute[to_base(AttribLocation::POSITION)];
    _useAttribute[to_base(AttribLocation::POSITION)] = true;
    _refreshQueued = true;
}

void VertexBuffer::modifyPositionValue(const U32 index, const float3& newValue)
{
    modifyPositionValue(index, newValue.x, newValue.y, newValue.z);
}

void VertexBuffer::modifyPositionValue(const U32 index, const F32 x, const F32 y, const F32 z)
{
    DIVIDE_ASSERT(index < _data.size());
    DIVIDE_ASSERT( _refreshQueued || _descriptor._allowDynamicUpdates || _data.empty(), "VertexBuffer error: Modifying static buffers after creation is not allowed!" );

    _data[index]._position.set(x, y, z);
    _dataLayoutChanged = _dataLayoutChanged || !_useAttribute[to_base(AttribLocation::POSITION)];
    _useAttribute[to_base(AttribLocation::POSITION)] = true;
    _refreshQueued = true;
}

VertexBuffer::Colour VertexBuffer::PackColour(const float4& colour) noexcept
{
    const auto channel = [](const F32 value) noexcept
    {
        return to_U16(std::lround(CLAMPED_01(value) * to_F32(U16_MAX)));
    };
    return Colour{ channel(colour.r), channel(colour.g), channel(colour.b), channel(colour.a) };
}

const vector<VertexBuffer::Colour>& VertexBuffer::getColours() const noexcept
{
    return _colours;
}

void VertexBuffer::modifyColourValue(const U32 index, const Colour newValue)
{
    DIVIDE_ASSERT(index < _data.size());
    DIVIDE_ASSERT( _refreshQueued || _descriptor._allowDynamicUpdates || _data.empty(), "VertexBuffer error: Modifying static buffers after creation is not allowed!");

    if (_colours.empty())
    {
        _colours.resize(_data.size(), Colour{ U16_MAX });
    }
    _colours[index] = newValue;
    _dataLayoutChanged = _dataLayoutChanged || !_useAttribute[to_base(AttribLocation::COLOR)];
    _useAttribute[to_base(AttribLocation::COLOR)] = true;
    _refreshQueued = true;
}

const vector<float2>& VertexBuffer::getTexCoords1() const noexcept
{
    return _texCoords1;
}

void VertexBuffer::modifyTexCoord1Value(const U32 index, const float2 newValue)
{
    DIVIDE_ASSERT(index < _data.size());
    DIVIDE_ASSERT( _refreshQueued || _descriptor._allowDynamicUpdates || _data.empty(), "VertexBuffer error: Modifying static buffers after creation is not allowed!");

    if (_texCoords1.empty())
    {
        _texCoords1.resize(_data.size(), float2{ 0.f, 0.f });
    }
    _texCoords1[index] = newValue;
    _dataLayoutChanged = _dataLayoutChanged || !_useAttribute[to_base(AttribLocation::TEXCOORD1)];
    _useAttribute[to_base(AttribLocation::TEXCOORD1)] = true;
    _refreshQueued = true;
}

void VertexBuffer::modifyNormalValue(const U32 index, const float3& newValue)
{
    modifyNormalValue(index, newValue.x, newValue.y, newValue.z);
}

void VertexBuffer::modifyNormalValue(const U32 index, const F32 x, const F32 y, const F32 z)
{
    DIVIDE_ASSERT(index < _data.size());
    DIVIDE_ASSERT( _refreshQueued || _descriptor._allowDynamicUpdates || _data.empty(), "VertexBuffer error: Modifying static buffers after creation is not allowed!");

    _data[index]._normal = Util::PACK_VEC3(x, y, z);
    _dataLayoutChanged = _dataLayoutChanged || !_useAttribute[to_base(AttribLocation::NORMAL)];
    _useAttribute[to_base(AttribLocation::NORMAL)] = true;
    _refreshQueued = true;
}

void VertexBuffer::modifyTangentValue(const U32 index, const float3& newValue)
{
    modifyTangentValue(index, newValue.x, newValue.y, newValue.z);
}

void VertexBuffer::modifyTangentValue(const U32 index, const F32 x, const F32 y, const F32 z)
{
    DIVIDE_ASSERT(index < _data.size());
    DIVIDE_ASSERT( _refreshQueued || _descriptor._allowDynamicUpdates || _data.empty(), "VertexBuffer error: Modifying static buffers after creation is not allowed!");

    _data[index]._tangent = Util::PACK_VEC3(x, y, z);
    _dataLayoutChanged = _dataLayoutChanged || !_useAttribute[to_base(AttribLocation::TANGENT)];
    _useAttribute[to_base(AttribLocation::TANGENT)] = true;
    _refreshQueued = true;
}

void VertexBuffer::modifyTangentValue(const U32 index, const float3& newValue, const F32 handedness)
{
    modifyTangentValue(index, newValue.x, newValue.y, newValue.z);
    _data[index]._tangent = PackTangent(newValue, handedness);
}

F32 VertexBuffer::PackTangent(const float3& tangent, const F32 handedness) noexcept
{
    return std::copysign(Util::PACK_VEC3(tangent.x, tangent.y, tangent.z), handedness < 0.f ? -1.f : 1.f);
}

F32 VertexBuffer::UnpackTangent(const F32 packed, float3& tangentOut) noexcept
{
    Util::UNPACK_VEC3(std::abs(packed), tangentOut.x, tangentOut.y, tangentOut.z);
    return std::signbit(packed) ? -1.f : 1.f;
}

void VertexBuffer::modifyTexCoordValue(const U32 index, const float2 newValue)
{
    modifyTexCoordValue(index, newValue.s, newValue.t);
}

void VertexBuffer::modifyTexCoordValue(const U32 index, const F32 s, const F32 t)
{
    DIVIDE_ASSERT(index < _data.size());
    DIVIDE_ASSERT( _refreshQueued || _descriptor._allowDynamicUpdates || _data.empty(), "VertexBuffer error: Modifying static buffers after creation is not allowed!");

    _data[index]._texcoord.set(s, t);
    _dataLayoutChanged = _dataLayoutChanged || !_useAttribute[to_base(AttribLocation::TEXCOORD)];
    _useAttribute[to_base(AttribLocation::TEXCOORD)] = true;
    _refreshQueued = true;
}

void VertexBuffer::modifyBoneIndices(const U32 index, const vec4<U8> indices)
{
    DIVIDE_ASSERT(index < _data.size());
    DIVIDE_ASSERT( _refreshQueued || _descriptor._allowDynamicUpdates || _data.empty(), "VertexBuffer error: Modifying static buffers after creation is not allowed!");

    _data[index]._indices = indices;
    _dataLayoutChanged = _dataLayoutChanged || !_useAttribute[to_base(AttribLocation::BONE_INDICE)];
    _useAttribute[to_base(AttribLocation::BONE_INDICE)] = true;
    _refreshQueued = true;
}

vec4<U8> VertexBuffer::PackBoneWeights(const FColour4& weights) noexcept
{
    const F32 values[4] = { std::max(weights.x, 0.f), std::max(weights.y, 0.f), std::max(weights.z, 0.f), std::max(weights.w, 0.f) };
    const F32 sum = values[0] + values[1] + values[2] + values[3];
    if (sum <= 0.f)
    {
        return vec4<U8>{ U8_ZERO };
    }

    // Largest remainder rounding: floor every scaled weight, then hand the missing units to the largest fractions.
    U32 packed[4] = {};
    F32 remainders[4] = {};
    U32 total = 0u;
    for (U8 i = 0u; i < 4u; ++i)
    {
        const F32 scaled = values[i] / sum * 255.f;
        packed[i] = std::min(to_U32(scaled), 255u);
        remainders[i] = values[i] > 0.f ? scaled - to_F32(packed[i]) : -1.f;
        total += packed[i];
    }

    while (total < 255u)
    {
        U8 best = 0u;
        for (U8 i = 1u; i < 4u; ++i)
        {
            if (remainders[i] > remainders[best])
            {
                best = i;
            }
        }
        if (remainders[best] < 0.f)
        {
            break;
        }
        ++packed[best];
        remainders[best] = -1.f;
        ++total;
    }

    return vec4<U8>{ to_U8(packed[0]), to_U8(packed[1]), to_U8(packed[2]), to_U8(packed[3]) };
}

void VertexBuffer::modifyBoneWeights(const U32 index, const FColour4& weights)
{
    modifyBoneWeights(index, PackBoneWeights(weights));
}

void VertexBuffer::modifyBoneWeights( const U32 index, const vec4<U8> packedWeights )
{
    DIVIDE_ASSERT( index < _data.size() );
    DIVIDE_ASSERT( _refreshQueued || _descriptor._allowDynamicUpdates || _data.empty(), "VertexBuffer error: Modifying static buffers after creation is not allowed!");

    _data[index]._weights = packedWeights;
    _dataLayoutChanged = _dataLayoutChanged || !_useAttribute[to_base( AttribLocation::BONE_WEIGHT )];
    _useAttribute[to_base( AttribLocation::BONE_WEIGHT )] = true;
    _refreshQueued = true;
}

size_t VertexBuffer::partitionCount() const noexcept
{
    return _partitions.size();
}

U16 VertexBuffer::partitionBuffer()
{
    const size_t previousIndexCount = _partitions.empty() ? 0 : _partitions.back().second;
    const size_t previousOffset = _partitions.empty() ? 0 : _partitions.back().first;
    size_t partitionedIndexCount = previousIndexCount + previousOffset;
    _partitions.emplace_back(partitionedIndexCount, getIndexCount() - partitionedIndexCount);
    return to_U16(_partitions.size() - 1);
}

size_t VertexBuffer::getPartitionIndexCount(const U16 partitionID)
{
    if (_partitions.empty())
    {
        return getIndexCount();
    }

    DIVIDE_ASSERT(partitionID < _partitions.size() && "VertexBuffer error: Invalid partition offset!");
    return _partitions[partitionID].second;
}

size_t VertexBuffer::getPartitionOffset(const U16 partitionID) const
{
    if (_partitions.empty())
    {
        return 0u;
    }

    DIVIDE_ASSERT(partitionID < _partitions.size() && "VertexBuffer error: Invalid partition offset!");
    return _partitions[partitionID].first;
}

size_t VertexBuffer::lastPartitionOffset() const
{
    if (_partitions.empty())
    {
        return 0u;
    }

    return getPartitionOffset(to_U16(_partitions.size() - 1));
}

bool VertexBuffer::PackVertices(const vector<Vertex>& dataIn, const vector<Colour>& coloursIn, const vector<float2>& texCoords1In, const AttributeFlags& usedAttributes, Byte* dataOut, const size_t dataOutBufferLength)
{
    DIVIDE_ASSERT(dataOut != nullptr);

    if (dataOutBufferLength >= dataIn.size() * GetTotalDataSize(usedAttributes))
    {
        const bool useColour = usedAttributes[to_base(AttribLocation::COLOR)];
        const bool useTexCoord1 = usedAttributes[to_base(AttribLocation::TEXCOORD1)];
        const size_t sideStreamBytes = (useColour ? sizeof(Colour) : 0u) + (useTexCoord1 ? sizeof(float2) : 0u);

        FillSmallData(dataIn,
                     dataOut,
                     usedAttributes[to_base(AttribLocation::TEXCOORD)],
                     usedAttributes[to_base(AttribLocation::NORMAL)],
                     usedAttributes[to_base(AttribLocation::TANGENT)],
                     sideStreamBytes,
                     usedAttributes[to_base(AttribLocation::BONE_INDICE)]);

        if (sideStreamBytes > 0u)
        {
            size_t stride = 0u;
            const AttributeOffsets offsets = GetAttributeOffsets(usedAttributes, stride);
            if (useColour)
            {
                DIVIDE_ASSERT(coloursIn.size() == dataIn.size());
                FillSideStream(coloursIn, dataOut, offsets[to_base(AttribLocation::COLOR)], stride);
            }
            if (useTexCoord1)
            {
                DIVIDE_ASSERT(texCoords1In.size() == dataIn.size());
                FillSideStream(texCoords1In, dataOut, offsets[to_base(AttribLocation::TEXCOORD1)], stride);
            }
        }
        return true;
    }

    return false;
}

bool VertexBuffer::commitData( GFX::MemoryBarrierCommand& memCmdInOut )
{
    if ( !_refreshQueued.load( std::memory_order_acquire ) )
    {
        return false;
    }

    LockGuard<Mutex> commitLock( _commitLock );
    // Another pass committed this buffer while we waited, and its upload is complete
    if ( !_refreshQueued.load( std::memory_order_relaxed ) )
    {
        return false;
    }

    DIVIDE_ASSERT(!_indices.empty() && "glVertexArray::refresh error: Invalid index data on Refresh()!");
    {
        const size_t effectiveEntrySize = GetTotalDataSize( _useAttribute );

        vector<Byte> smallData(_data.size() * effectiveEntrySize);
        DIVIDE_EXPECTED_CALL( PackVertices(_data, _colours, _texCoords1, _useAttribute, smallData.data(), smallData.size()) );

        if (_dataLayoutChanged)
        {
            GPUBuffer::SetBufferParams setBufferParams{};
            setBufferParams._usageType = BufferUsageType::VERTEX_BUFFER;
            setBufferParams._elementSize = effectiveEntrySize;
            setBufferParams._elementCount = to_U32(_data.size());
            setBufferParams._updateFrequency = _descriptor._allowDynamicUpdates ? BufferUpdateFrequency::OFTEN : BufferUpdateFrequency::ONCE;
            setBufferParams._bindIdx = 0u;
            setBufferParams._initialData = { smallData.data(), smallData.size() };
            memCmdInOut._bufferLocks.emplace_back( _internalVB->setBuffer(setBufferParams) );
        }
        else
        {
            DIVIDE_ASSERT( _descriptor._allowDynamicUpdates );

            memCmdInOut._bufferLocks.emplace_back( _internalVB->updateBuffer(0u, to_U32(_data.size()), smallData.data()) );
        }

        if (!_descriptor._keepCPUData && !_descriptor._allowDynamicUpdates)
        {
            _data.clear();
            _colours.clear();
            _texCoords1.clear();
        }
        else
        {
            // EASTL's shrink_to_fit always reallocates, and kept CPU data is read by worker tasks (animated bounds) while
            // the first upload runs, so only shrink a vector that has spare capacity
            if ( _data.capacity() > _data.size() )
            {
                _data.shrink_to_fit();
            }
            if ( _colours.capacity() > _colours.size() )
            {
                _colours.shrink_to_fit();
            }
            if ( _texCoords1.capacity() > _texCoords1.size() )
            {
                _texCoords1.shrink_to_fit();
            }
        }
    }

    if (_indicesChanged)
    {
        _indicesChanged = false;

        GPUBuffer::SetBufferParams ibParams = {};
        ibParams._usageType = BufferUsageType::INDEX_BUFFER;
        ibParams._updateFrequency = _descriptor._allowDynamicUpdates ? BufferUpdateFrequency::OFTEN : BufferUpdateFrequency::ONCE;
        ibParams._elementCount = to_U32(_indices.size());
        ibParams._updateFrequency = BufferUpdateFrequency::ONCE;

        if ( _indices.empty() )
        {
            ibParams._initialData = {nullptr, 0u };
        }
        else
        {
            if ( _descriptor._smallIndices )
            {
                _smallIndicesBuffer.resize(_indices.size());
                for (size_t i = 0u; i < _indices.size(); ++i)
                {
                    _smallIndicesBuffer[i] = to_U16(_indices[i]);
                }
            
                ibParams._elementSize =  sizeof(U16);
                ibParams._initialData = { (bufferPtr)_smallIndicesBuffer.data(), _smallIndicesBuffer.size() * ibParams._elementSize };
            }
            else
            {
                ibParams._elementSize = sizeof(U32);
                ibParams._initialData = { (bufferPtr)_indices.data(), _indices.size() * ibParams._elementSize };
            }
        }

        memCmdInOut._bufferLocks.emplace_back( _internalIB->setBuffer(ibParams) );
    }

    // Cleared only once both buffers exist, so a pass that skips the lock never sees a half-built buffer
    _refreshQueued.store( false, std::memory_order_release );
    return true;
}

U32 VertexBuffer::firstIndexOffsetCount() const
{
    return _internalIB ? _internalIB->firstIndexOffsetCount() : 0u;
}

/// Activate and set all of the required vertex attributes.
AttributeMap VertexBuffer::generateAttributeMap() const
{
    return GenerateAttributeMap(_useAttribute);
}

AttributeMap VertexBuffer::GenerateAttributeMap(const AttributeFlags& usedAttributes)
{
    AttributeMap retMap{};

    constexpr U32 positionLoc   = to_base(AttribLocation::POSITION);
    constexpr U32 texCoordLoc   = to_base(AttribLocation::TEXCOORD);
    constexpr U32 normalLoc     = to_base(AttribLocation::NORMAL);
    constexpr U32 tangentLoc    = to_base(AttribLocation::TANGENT);
    constexpr U32 colourLoc     = to_base(AttribLocation::COLOR);
    constexpr U32 texCoord1Loc  = to_base(AttribLocation::TEXCOORD1);
    constexpr U32 boneWeightLoc = to_base(AttribLocation::BONE_WEIGHT);
    constexpr U32 boneIndiceLoc = to_base(AttribLocation::BONE_INDICE);

    VertexBinding& vertBinding = retMap._vertexBindings.emplace_back();
    vertBinding._bufferBindIndex = 0u;
    const AttributeOffsets offsets = GetAttributeOffsets(usedAttributes, vertBinding._strideInBytes );

    for ( AttributeDescriptor& desc : retMap._attributes )
    {
        desc._vertexBindingIndex = vertBinding._bufferBindIndex;
        desc._dataType = GFXDataFormat::COUNT;
    }
    {
        AttributeDescriptor& desc = retMap._attributes[to_base(AttribLocation::POSITION)];
        desc._componentsPerElement = 3;
        desc._dataType = GFXDataFormat::FLOAT_32;
        desc._normalized = false;
        desc._strideInBytes = offsets[positionLoc];
    }

    if (usedAttributes[texCoordLoc])
    {
        AttributeDescriptor& desc = retMap._attributes[to_base(AttribLocation::TEXCOORD)];
        desc._componentsPerElement = 2;
        desc._dataType = GFXDataFormat::FLOAT_32;
        desc._normalized = false;
        desc._strideInBytes = offsets[texCoordLoc];
    }

    if (usedAttributes[normalLoc])
    {
        AttributeDescriptor& desc = retMap._attributes[to_base(AttribLocation::NORMAL)];
        desc._componentsPerElement = 1;
        desc._dataType = GFXDataFormat::FLOAT_32;
        desc._normalized = false;
        desc._strideInBytes = offsets[normalLoc];
    }

    if (usedAttributes[tangentLoc])
    {
        AttributeDescriptor& desc = retMap._attributes[to_base(AttribLocation::TANGENT)];
        desc._componentsPerElement = 1;
        desc._dataType = GFXDataFormat::FLOAT_32;
        desc._normalized = false;
        desc._strideInBytes = offsets[tangentLoc];
    }

    if (usedAttributes[colourLoc])
    {
        AttributeDescriptor& desc = retMap._attributes[to_base(AttribLocation::COLOR)];
        desc._componentsPerElement = 4;
        desc._dataType = GFXDataFormat::UNSIGNED_SHORT;
        desc._normalized = true;
        desc._strideInBytes = offsets[colourLoc];
    }

    if (usedAttributes[texCoord1Loc])
    {
        AttributeDescriptor& desc = retMap._attributes[texCoord1Loc];
        desc._componentsPerElement = 2;
        desc._dataType = GFXDataFormat::FLOAT_32;
        desc._normalized = false;
        desc._strideInBytes = offsets[texCoord1Loc];
    }

    if (usedAttributes[boneWeightLoc])
    {
        DIVIDE_ASSERT( usedAttributes[boneIndiceLoc]);
        {
            AttributeDescriptor& desc = retMap._attributes[to_base(AttribLocation::BONE_WEIGHT)];
            desc._componentsPerElement = 4;
            desc._dataType = GFXDataFormat::UNSIGNED_BYTE;
            desc._normalized = true;
            desc._strideInBytes = offsets[boneWeightLoc];
        }
        {
            AttributeDescriptor& desc = retMap._attributes[to_base(AttribLocation::BONE_INDICE)];
            desc._componentsPerElement = 4;
            desc._dataType = GFXDataFormat::UNSIGNED_BYTE;
            desc._normalized = false;
            desc._strideInBytes = offsets[boneIndiceLoc];
        }
    }

    return retMap;
}

//ref: https://www.iquilezles.org/www/articles/normals/normals.htm
void VertexBuffer::computeNormals()
{
    const size_t vertCount = getVertexCount();
    const size_t indexCount = getIndexCount();

    vector<float3> normalBuffer(vertCount, 0.0f);
    for (size_t i = 0u; i < indexCount; i += 3u)
    {

        const U32 idx0 = getIndex(i + 0);

        if (idx0 == PRIMITIVE_RESTART_INDEX_L || idx0 == PRIMITIVE_RESTART_INDEX_S)
        {
            DIVIDE_ASSERT( i > 2);
            i -= 2;
            continue;
        }

        const U32 idx1 = getIndex(i + 1);
        const U32 idx2 = getIndex(i + 2);

        // get the three vertices that make the faces
        const float3& ia = getPosition(idx0);
        const float3& ib = getPosition(idx1);
        const float3& ic = getPosition(idx2);

        const float3 no = Cross(ia - ib, ic - ib);

        // Store the face's normal for each of the vertices that make up the face.
        normalBuffer[idx0] += no;
        normalBuffer[idx1] += no;
        normalBuffer[idx2] += no;
    }

    for (U32 i = 0u; i < vertCount; ++i)
    {
        modifyNormalValue(i, Normalized(normalBuffer[i]));
    }
}

void VertexBuffer::computeTangents()
{
    const size_t indexCount = getIndexCount();

    // Code from:
    // http://www.opengl-tutorial.org/intermediate-tutorials/tutorial-13-normal-mapping/#header-1

    float3 deltaPos1, deltaPos2;
    float2 deltaUV1, deltaUV2;
    float3 tangent;

    for (U32 i = 0u; i < indexCount; i += 3)
    {
        // get the three vertices that make the faces
        const U32 idx0 = getIndex(i + 0);
        if (idx0 == PRIMITIVE_RESTART_INDEX_L || idx0 == PRIMITIVE_RESTART_INDEX_S)
        {
            DIVIDE_ASSERT( i > 2);
            i -= 2;
            continue;
        }

        const U32 idx1 = getIndex(to_size(i) + 1);
        const U32 idx2 = getIndex(to_size(i) + 2);

        const float3& v0 = getPosition(idx0);
        const float3& v1 = getPosition(idx1);
        const float3& v2 = getPosition(idx2);

        // Shortcuts for UVs
        const float2 uv0 = getTexCoord(idx0);
        const float2 uv1 = getTexCoord(idx1);
        const float2 uv2 = getTexCoord(idx2);

        // Edges of the triangle : position delta
        deltaPos1.set(v1 - v0);
        deltaPos2.set(v2 - v0);

        // UV delta
        deltaUV1.set(uv1 - uv0);
        deltaUV2.set(uv2 - uv0);

        const F32 r = 1.0f / (deltaUV1.x * deltaUV2.y - deltaUV1.y * deltaUV2.x);
        tangent.set((deltaPos1 * deltaUV2.y - deltaPos2 * deltaUV1.y) * r);
        tangent.normalize();
        // Set the same tangent for all three vertices of the triangle.
        // They will be merged later, in vbindexer.cpp
        modifyTangentValue(idx0, tangent);
        modifyTangentValue(idx1, tangent);
        modifyTangentValue(idx2, tangent);
    }
}

void VertexBuffer::reset()
{
    _partitions.clear();
    _data.clear();
    _colours.clear();
    _texCoords1.clear();
    _indices.clear();
    _useAttribute.fill(false);
}

void VertexBuffer::fromBuffer(const VertexBuffer& other)
{
    reset();

    _descriptor = other._descriptor;
    _partitions = other._partitions;
    _useAttribute = other._useAttribute;
    _refreshQueued = true;

    {
        unchecked_copy(_indices, other._indices);
        _indicesChanged = true;
    }
    {
        unchecked_copy(_data, other._data);
        unchecked_copy(_colours, other._colours);
        unchecked_copy(_texCoords1, other._texCoords1);
        _dataLayoutChanged = true;
    }
}

bool VertexBuffer::deserialize(ByteBuffer& dataIn)
{
    DIVIDE_ASSERT( !dataIn.bufferEmpty());

    auto tempVer = decltype(BYTE_BUFFER_VERSION){0};
    dataIn >> tempVer;

    if (tempVer == BYTE_BUFFER_VERSION)
    {
        U64 idString = 0u;
        dataIn >> idString;
        if (idString == _ID("VB"))
        {
            reset();
            dataIn >> _descriptor._allowDynamicUpdates;
            dataIn >> _descriptor._keepCPUData;
            dataIn >> _descriptor._smallIndices;
            dataIn >> _partitions;
            dataIn >> _indices;
            dataIn >> _data;
            dataIn >> _colours;
            dataIn >> _texCoords1;
            dataIn >> _useAttribute;
            _refreshQueued = _indicesChanged = _dataLayoutChanged = true;
            
            return true;
        }
    }

    return false;
}

bool VertexBuffer::serialize(ByteBuffer& dataOut) const
{
    if (_data.empty())
    {
        return false;
    }

    dataOut << BYTE_BUFFER_VERSION;
    dataOut << _ID("VB");
    dataOut << _descriptor._allowDynamicUpdates;
    dataOut << _descriptor._keepCPUData;
    dataOut << _descriptor._smallIndices;
    dataOut << _partitions;
    dataOut << _indices;
    dataOut << _data;
    dataOut << _colours;
    dataOut << _texCoords1;
    dataOut << _useAttribute;

    return true;
}

size_t VertexBuffer::GetTotalDataSize( const AttributeFlags& usedAttributes )
{
    size_t ret = sizeof( float3 );

    ret += usedAttributes[to_base( AttribLocation::TEXCOORD )]    ? sizeof( float2 )    : 0u;
    ret += usedAttributes[to_base( AttribLocation::NORMAL )]      ? sizeof( F32 )          : 0u;
    ret += usedAttributes[to_base( AttribLocation::TANGENT )]     ? sizeof( F32 )          : 0u;
    ret += usedAttributes[to_base( AttribLocation::COLOR )]       ? sizeof( Colour )       : 0u;
    ret += usedAttributes[to_base( AttribLocation::TEXCOORD1 )]   ? sizeof( float2 )       : 0u;
    ret += usedAttributes[to_base( AttribLocation::BONE_INDICE )] ? 2 * sizeof( vec4<U8> ) : 0u;

    return ret;
}

AttributeOffsets VertexBuffer::GetAttributeOffsets(const AttributeFlags& usedAttributes, size_t& totalDataSizeOut)
{
    AttributeOffsets offsets{};

    totalDataSizeOut = sizeof(float3);

    if (usedAttributes[to_base(AttribLocation::TEXCOORD)])
    {
        offsets[to_base(AttribLocation::TEXCOORD)] = to_U32(totalDataSizeOut);
        totalDataSizeOut += sizeof(float2);
    }

    if (usedAttributes[to_base(AttribLocation::NORMAL)])
    {
        offsets[to_base(AttribLocation::NORMAL)] = to_U32(totalDataSizeOut);
        totalDataSizeOut += sizeof(F32);
    }

    if (usedAttributes[to_base(AttribLocation::TANGENT)])
    {
        offsets[to_base(AttribLocation::TANGENT)] = to_U32(totalDataSizeOut);
        totalDataSizeOut += sizeof(F32);
    }

    if (usedAttributes[to_base(AttribLocation::COLOR)])
    {
        offsets[to_base(AttribLocation::COLOR)] = to_U32(totalDataSizeOut);
        totalDataSizeOut += sizeof(Colour);
    }

    if (usedAttributes[to_base(AttribLocation::TEXCOORD1)])
    {
        offsets[to_base(AttribLocation::TEXCOORD1)] = to_U32(totalDataSizeOut);
        totalDataSizeOut += sizeof(float2);
    }

    if (usedAttributes[to_base(AttribLocation::BONE_INDICE)])
    {
        offsets[to_base(AttribLocation::BONE_WEIGHT)] = to_U32(totalDataSizeOut);
        totalDataSizeOut += sizeof(vec4<U8>);

        offsets[to_base(AttribLocation::BONE_INDICE)] = to_U32(totalDataSizeOut);
        totalDataSizeOut += sizeof( vec4<U8> );
    }

    return offsets;
}

};
