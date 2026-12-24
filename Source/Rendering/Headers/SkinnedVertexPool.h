// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_RENDERING_SKINNED_VERTEX_POOL_H_
#define DVD_RENDERING_SKINNED_VERTEX_POOL_H_

#include "Geometry/Animations/Headers/SkinnedVertexCache.h"
#include "Platform/Video/Buffers/ShaderBuffer/Headers/ShaderBuffer.h"

namespace Divide
{
    class AnimationComponent;
    class GFXDevice;
    class Pipeline;
    class ShaderProgram;
    class VertexBuffer;

    namespace GFX
    {
        class CommandBuffer;
        struct MemoryBarrierCommand;
    } // namespace GFX

    /// Skins characters in a compute pass, so that every pass that draws them reads the same finished vertices (decision 0012, D7).
    /// The pool grows with demand up to a limit. Whatever does not fit is skinned in the vertex shader, from the same palettes.
    /// Main thread only, before any render worker of the frame starts.
    class SkinnedVertexPool
    {
    public:
        explicit SkinnedVertexPool( GFXDevice& context );
        ~SkinnedVertexPool();

        /// Gives every component that was drawn in the previous frame its place in the pool. Call it once per frame, after the
        /// components have written their skin palettes. A limit of zero turns the pool off.
        void prepare( std::span<AnimationComponent* const> components, size_t maxBytes );
        /// Skins whatever the last prepare call found missing. Has to run on the GPU before the first draw of the frame.
        void record( ShaderBuffer& skinPalettes, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );

        /// Never null, because draws bind it even if nothing is animated
        [[nodiscard]] ShaderBuffer* buffer() const noexcept { return _vertexBuffer.get(); }

    private:
        /// Bind pose vertices of one mesh, in the layout that skinVertices.glsl reads
        struct MeshSource
        {
            ShaderBuffer_uptr _buffer;
            U64 _lastUsedFrame{ 0u };
        };

        /// One mesh to skin into one pose. The shader reads only the first two members.
        struct Job
        {
            U32 _paletteOffset{ 0u };
            U32 _vertexBase{ 0u };
        };

        struct PendingJob
        {
            const VertexBuffer* _mesh{ nullptr };
            Job _job{};
            bool _useDualQuaternions{ false };
        };

        void placeComponents( std::span<AnimationComponent* const> components );
        void resize( U32 vertexCapacity );
        void uploadJobs();
        void createMeshSource( const VertexBuffer& mesh, MeshSource& sourceOut );
        void releaseUnusedMeshSources();

        Animation::SkinnedVertexCache _cache;
        hashMap<I64, MeshSource> _meshSources;
        vector<PendingJob> _pendingJobs;
        vector<Job> _jobs;
        ShaderBuffer_uptr _vertexBuffer;
        ShaderBuffer_uptr _jobBuffer;
        BufferLock _jobLock{};
        GFXDevice& _context;
        U64 _frame{ 0u };
        U64 _lastUsedFrame{ 0u };
        /// Vertices of the poses that this frame's new poses replace. Motion vectors read them, so the pool grows to hold both.
        U64 _previousPoseDemand{ 0u };
        /// Indexed by whether the palettes hold dual quaternions
        std::array<Handle<ShaderProgram>, 2u> _programs{ INVALID_HANDLE<ShaderProgram>, INVALID_HANDLE<ShaderProgram> };
        std::array<Pipeline*, 2u> _pipelines{};
    };

} // namespace Divide

#endif //DVD_RENDERING_SKINNED_VERTEX_POOL_H_
