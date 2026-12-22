// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/glMemoryManager.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/GLWrapper.h"

#include "Platform/Headers/PlatformRuntime.h"

namespace Divide {
namespace GLUtil {

namespace GLMemory {

namespace
{
    std::atomic_uint g_bufferCount{0u};
    std::atomic_bool g_allocationFailureReported{false};
}

U32 TotalBufferCount()
{
    return g_bufferCount.load();
}

void ReportAllocationFailure(const size_t sizeInBytes)
{
    if ( !g_allocationFailureReported.exchange( true ) )
    {
        Console::errorfn( "OpenGL: out of buffer memory, failed to allocate {} bytes. Rendering continues without the missing buffers.", sizeInBytes );
    }
}

Chunk::Chunk(const std::string_view chunkName,
             const size_t alignedSize,
             const gl46core::BufferStorageMask storageMask,
             const gl46core::MapBufferAccessMask accessMask,
             const U32 flags)
    : _storageMask(storageMask),
      _accessMask(accessMask),
      _flags(flags)
{
    gl::GLuint bufferHandle = GL_NULL_HANDLE;
    _memory = createAndAllocateMappedBuffer( bufferHandle,
                                             chunkName,
                                             storageMask,
                                             alignedSize,
                                             { nullptr, 0u },
                                             accessMask,
                                             true );
    if ( _memory == nullptr ) [[unlikely]]
    {
        return;
    }

    const Block firstBlock = 
    {
        ._ptr = _memory,
        ._offset = 0u,
        ._size = alignedSize,
        ._bufferHandle = bufferHandle,
        ._free = true,
        ._pooled = true,
    };

    _blocks.push_back(firstBlock);
}

Chunk::~Chunk()
{
    if ( _memory == nullptr ) [[unlikely]]
    {
        return;
    }

    DIVIDE_GPU_ASSERT( _blocks.front()._bufferHandle > 0u && _blocks.front()._ptr != nullptr );
    
    const gl46core::GLboolean result = gl46core::glUnmapNamedBuffer(_blocks.front()._bufferHandle);

    DIVIDE_GPU_ASSERT(result != gl46core::GL_FALSE && "GLUtil::freeBuffer error: buffer unmapping failed");
    freeBuffer(_blocks.front()._bufferHandle);
}

void Chunk::deallocate(const Block &block)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    auto it = eastl::find(begin(_blocks), end(_blocks), block);
    DIVIDE_GPU_ASSERT(it != cend(_blocks));

    Block& crt = *it;
    crt._free = true;
    
    it = it.next();
    while (it != cend(_blocks) && it->_free)
    {
        crt._size += it->_size;

        it = _blocks.erase(it);
    }
}

bool Chunk::allocate(const size_t alignedSize, const std::pair<bufferPtr, size_t> initialData, Block &blockOut)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    for (auto it = _blocks.begin(); it != _blocks.end(); ++it)
    {
        Block& block = *it;

        const size_t blockSize = block._size;
        if (!block._free || blockSize < alignedSize)
        {
            continue;
        }

        memcpy(block._ptr, initialData.first, initialData.second);

        block._size = alignedSize;
        block._free = false;
        block._pooled = true;

        blockOut = block;

        if (blockSize > alignedSize)
        {
            const Block nextBlock
            {
                ._ptr = &_memory[block._offset + block._size],
                ._offset = block._offset + block._size,
                ._size = blockSize - block._size,
                ._bufferHandle = block._bufferHandle,
                ._free = true,
                ._pooled = true
            };

            _blocks.insert(++it, nextBlock);
        }
        return true;
    }

    return false;
}

bool Chunk::containsBlock(const Block &block) const
{
    return eastl::find(begin(_blocks), end(_blocks), block) != cend(_blocks);
}

ChunkAllocator::ChunkAllocator(const size_t size) noexcept
    : _size(size)
{
    DIVIDE_ASSERT(size > 0u && isPowerOfTwo(size));
}

std::unique_ptr<Chunk> ChunkAllocator::allocate(const size_t alignedSize,
                                                const gl46core::BufferStorageMask storageMask,
                                                const gl46core::MapBufferAccessMask accessMask,
                                                const U32 flags) const
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    static U32 g_bufferIndex = 0u;

    const size_t overflowSize = to_size(1) << to_size(std::log2(alignedSize) + 1);

    auto chunk = std::make_unique<Chunk>(Util::StringFormat("DVD_BUFFER_CHUNK_{}", g_bufferIndex++), (alignedSize > _size ? overflowSize : _size), storageMask, accessMask, flags );
    if ( !chunk->isMapped() && overflowSize < _size ) [[unlikely]]
    {
        // There may still be room for a chunk that only holds this allocation
        chunk = std::make_unique<Chunk>( Util::StringFormat( "DVD_BUFFER_CHUNK_{}", g_bufferIndex++ ), overflowSize, storageMask, accessMask, flags );
    }
    if ( !chunk->isMapped() ) [[unlikely]]
    {
        return nullptr;
    }
    return chunk;
}

DeviceAllocator::DeviceAllocator(const GLMemoryType memoryType) noexcept
    : _memoryType(memoryType)
{
}

void DeviceAllocator::init(const size_t size)
{
    deallocate();
    _chunkAllocator = std::make_unique<ChunkAllocator>(size);

    LockGuard<Mutex> w_lock(_chunkAllocatorLock);
    _retiredBlocks.reserve(Config::OpenGL::RETIRED_BLOCK_RESERVE);
}

Block DeviceAllocator::allocate(const bool poolAllocations,
                                const size_t alignedSize,
                                const gl46core::BufferStorageMask storageMask,
                                const gl46core::MapBufferAccessMask accessMask,
                                const U32 flags,
                                const std::pair<bufferPtr, size_t> initialData,
                                const bool zeroRemainingData)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    if ( poolAllocations )
    {
        // The chunk lock must be free while waiting, because completed fences release retired blocks through it
        Block block{};
        const auto tryAllocate = [this, alignedSize, storageMask, accessMask, flags, &initialData, &block]()
        {
            return allocatePooled( alignedSize,  //alignedSize
                                   storageMask,  //storageMask
                                   accessMask,   //accessMask
                                   flags,        //flags
                                   initialData,  //initialData
                                   block );      //blockOut
        };
        if ( !AllocateOrReclaim( tryAllocate, GL_API::WaitForEndFrameFences ) ) [[unlikely]]
        {
            ReportAllocationFailure( alignedSize );
        }

        return block;
    }

    static U32 g_bufferIndex = 0u;

    LockGuard<Mutex> w_lock(_blockAllocatorLock);
    Block block{};
    block._free = false;
    block._pooled = false;
    block._size = alignedSize;
    block._ptr = createAndAllocateMappedBuffer( block._bufferHandle,
                                                Util::StringFormat("DVD_BUFFER_STATIC_{}", g_bufferIndex++),
                                                storageMask,
                                                block._size,
                                                initialData,
                                                accessMask,
                                                zeroRemainingData );
    if ( block._ptr == nullptr ) [[unlikely]]
    {
        ReportAllocationFailure( alignedSize );
        return {};
    }

    _blocks.push_back( block );
    return block;
}

bool DeviceAllocator::allocatePooled( const size_t alignedSize,
                                      const gl46core::BufferStorageMask storageMask,
                                      const gl46core::MapBufferAccessMask accessMask,
                                      const U32 flags,
                                      const std::pair<bufferPtr, size_t> initialData,
                                      Block& blockOut )
{
    LockGuard<Mutex> w_lock( _chunkAllocatorLock );

    for ( auto& chunk : _chunks )
    {
        if ( chunk->storageMask() == storageMask &&
             chunk->accessMask() == accessMask &&
             chunk->flags() == flags &&
             chunk->allocate( alignedSize, initialData, blockOut ) )
        {
            return true;
        }
    }

    std::unique_ptr<Chunk> newChunk = _chunkAllocator->allocate( alignedSize, storageMask, accessMask, flags );
    if ( newChunk == nullptr ) [[unlikely]]
    {
        return false;
    }

    return _chunks.emplace_back( MOV( newChunk ) )->allocate( alignedSize, initialData, blockOut );
}

void DeviceAllocator::deallocate(Block &block)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    if ( block._ptr == nullptr ) [[unlikely]]
    {
        // The allocation failed, so there is nothing to free
        block = {};
        return;
    }

    if ( block._pooled )
    {
        LockGuard<Mutex> w_lock(_chunkAllocatorLock);

        DIVIDE_GPU_ASSERT(!_chunks.empty(), "DeviceAllocator::deallocate error: the block outlived its memory");
        _retiredBlocks.retire(block, GL_API::GetStateTracker()._endFrameFencesCreated.load(std::memory_order_relaxed) + 1u);
    }
    else
    {
        {
            LockGuard<Mutex> w_lock(_blockAllocatorLock);
            auto it = eastl::find(begin(_blocks), end(_blocks), block);
            DIVIDE_GPU_ASSERT( it != cend(_blocks) );
            _blocks.erase(it);
        }

        const gl46core::GLboolean result = gl46core::glUnmapNamedBuffer(block._bufferHandle);
        DIVIDE_GPU_ASSERT(result != gl46core::GL_FALSE && "GLUtil::freeBuffer error: buffer unmapping failed");

        GLUtil::freeBuffer(block._bufferHandle);
    }

    block = {};
}

void DeviceAllocator::deallocate()
{
    LockGuard<Mutex> w_lock(_chunkAllocatorLock);
    _retiredBlocks.clear();
    _chunks.clear();
}

void DeviceAllocator::releaseRetired(const U64 completedFence)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    LockGuard<Mutex> w_lock(_chunkAllocatorLock);
    _retiredBlocks.releaseCompleted(completedFence, [this](const Block& block)
    {
        bool found = false;
        for (auto& chunk : _chunks)
        {
            if (chunk->containsBlock(block))
            {
                chunk->deallocate(block);
                found = true;
                break;
            }
        }
        DIVIDE_GPU_ASSERT(found, "DeviceAllocator::releaseRetired error: unable to release the block");
    });
}

} // namespace GLMemory

void freeBuffer(gl46core::GLuint& bufferId)
{
    PROFILE_SCOPE_AUTO(Profiler::Category::Graphics);

    if (bufferId != GL_NULL_HANDLE && bufferId != 0u)
    {
        DIVIDE_EXPECTED_CALL( GL_API::DeleteBuffers(1, &bufferId) );

        bufferId = GL_NULL_HANDLE;
        GLMemory::g_bufferCount.fetch_sub(1u);
    }
}

void createBuffer( gl46core::GLuint& bufferIdOut,
                   const std::string_view name )
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    GLUtil::freeBuffer(bufferIdOut);
    gl46core::glCreateBuffers(1, &bufferIdOut);

    if constexpr (Config::ENABLE_GPU_VALIDATION)
    {
        if ( name.empty() )
        {
            GLUtil::SetObjectLabel( gl46core::GL_BUFFER, bufferIdOut, Util::StringFormat( "DVD_GENERIC_BUFFER_{}", bufferIdOut ).c_str() );
        }
        else
        {
            GLUtil::SetObjectLabel( gl46core::GL_BUFFER, bufferIdOut, name );
        }
    }

    GLMemory::g_bufferCount.fetch_add(1u);
}

void createAndAllocateBuffer( gl46core::GLuint& bufferIdOut,
                              const std::string_view name,
                              const gl46core::BufferStorageMask storageMask,
                              const size_t alignedSize,
                              const std::pair<bufferPtr, size_t> initialData,
                              const bool zeroRemainingData)
{
    PROFILE_SCOPE_AUTO(Profiler::Category::Graphics);

    createBuffer(bufferIdOut, name);

    DIVIDE_GPU_ASSERT(bufferIdOut != 0 && "GLUtil::allocPersistentBuffer error: buffer creation failed");
    
    gl46core::glNamedBufferStorage(bufferIdOut, alignedSize, initialData.second == alignedSize ? initialData.first : nullptr, storageMask);
    if (initialData.second > 0u && initialData.first != nullptr && initialData.second != alignedSize)
    {
        DIVIDE_GPU_ASSERT(initialData.second < alignedSize);
        gl46core::glNamedBufferSubData(bufferIdOut, 0u, initialData.second, initialData.first);
        if ( zeroRemainingData )
        {
            gl46core::GLuint zero = 0;
            gl46core::glClearNamedBufferSubData(bufferIdOut, gl46core::GL_R8, initialData.second, alignedSize - initialData.second, gl46core::GL_RED, gl46core::GL_UNSIGNED_BYTE, &zero);
        }
    }
}

Byte* createAndAllocateMappedBuffer( gl46core::GLuint& bufferIdOut,
                                     const std::string_view name,
                                     const gl46core::BufferStorageMask storageMask,
                                     const size_t alignedSize,
                                     const std::pair<bufferPtr, size_t> initialData,
                                     const gl46core::MapBufferAccessMask accessMask,
                                     const bool zeroRemainingData )
{
    PROFILE_SCOPE_AUTO(Profiler::Category::Graphics);
    createAndAllocateBuffer(bufferIdOut,
                            name,
                            storageMask,
                            alignedSize,
                            initialData,
                            zeroRemainingData);

    Byte* ptrOut = (Byte*)gl46core::glMapNamedBufferRange(bufferIdOut, 0, alignedSize, accessMask);
    if ( ptrOut == nullptr ) [[unlikely]]
    {
        // Mapping also fails if the driver could not back the storage
        freeBuffer( bufferIdOut );
        return nullptr;
    }

    GLMemory::g_allocationFailureReported.store( false );
    return ptrOut;
}
}  // namespace GLUtil
}  // namespace Divide
