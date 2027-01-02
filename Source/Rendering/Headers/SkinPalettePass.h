// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_RENDERING_SKIN_PALETTE_PASS_H_
#define DVD_RENDERING_SKIN_PALETTE_PASS_H_

#include "Geometry/Animations/Headers/SkinPaletteTable.h"
#include "Platform/Video/Buffers/ShaderBuffer/Headers/ShaderBuffer.h"

namespace Divide
{
    class GFXDevice;
    class Pipeline;
    class SceneAnimator;
    class ShaderProgram;

    namespace GFX
    {
        class CommandBuffer;
        struct MemoryBarrierCommand;
    } // namespace GFX

    /// Turns the poses of a frame into skin palettes in a compute pass (decision 0012, D2). The CPU only sends clips, times and
    /// weights. The palettes of the previous frame stay in the buffer, because motion vectors read them.
    /// Main thread only, before any render worker of the frame starts.
    class SkinPalettePass
    {
    public:
        explicit SkinPalettePass( GFXDevice& context );
        ~SkinPalettePass();

        /// Finds a place for this frame's palettes and uploads what they are built from. Call it once per frame, after the last
        /// pose was added to the table. The poses can change again afterwards.
        void prepare( Animation::SkinPaletteTable& tableInOut );
        /// Builds the palettes that the last prepare call placed. Has to run on the GPU before anything reads them.
        /// Call it for every view of the frame, because each one reads them.
        void record( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );

        /// Never null, because draws bind it even if nothing is animated
        [[nodiscard]] ShaderBuffer* buffer() const noexcept { return _uploadBuffer != nullptr ? _uploadBuffer.get() : _paletteBuffer.get(); }
        /// Where the offsets in this frame's table start
        [[nodiscard]] U32 currentBase() const noexcept { return _currentBase; }
        /// The same for the previous frame, or SkinPaletteTable::INVALID_OFFSET if the buffer does not hold it
        [[nodiscard]] U32 previousBase() const noexcept { return _previousBase; }

    private:
        /// The skeleton and every clip of one animator, in the layout that buildSkinPalettes.glsl reads
        struct PoseData
        {
            /// Null if the shader cannot build these poses
            ShaderBuffer_uptr _buffer;
            /// Position of each clip's first sample
            vector<U32> _firstSamples;
            U64 _lastUsedFrame{ 0u };
        };

        struct SortedJob
        {
            /// Null if the palette is already known
            const PoseData* _poseData{ nullptr };
            U32 _index{ 0u };
        };

        /// Neighbouring jobs that read the same pose data
        struct Dispatch
        {
            ShaderBuffer* _poseData{ nullptr };
            U32 _firstJob{ 0u };
            U32 _jobCount{ 0u };
            U32 _jointCount{ 0u };
            U32 _paletteSize{ 0u };
            bool _useDualQuaternions{ false };
        };

        void upload( Animation::SkinPaletteTable& tableInOut );
        void createPaletteBuffer( size_t capacity );
        void sortJobs( const Animation::SkinPaletteTable& table );
        void writeJobs( Animation::SkinPaletteTable& tableInOut );
        void writeLayers( const SceneAnimator& animator, const PoseData& poseData, std::span<const Animation::PoseLayer> layers );
        [[nodiscard]] const PoseData* findPoseData( const SceneAnimator& animator );
        void createPoseData( const SceneAnimator& animator, PoseData& dataOut );
        void releaseUnusedPoseData();

        /// Indexed by SceneAnimator::poseSourceID
        hashMap<U64, PoseData> _poseData;
        vector<SortedJob> _sortedJobs;
        vector<Dispatch> _dispatches;
        vector<U32> _jobWords;
        vector<float4> _builtPalette;
        /// Two halves that take turns, so that one always holds the previous frame
        ShaderBuffer_uptr _paletteBuffer;
        /// Holds palettes that were built on the CPU. Only exists while the shader is not available.
        ShaderBuffer_uptr _uploadBuffer;
        ShaderBuffer_uptr _jobBuffer;
        BufferLock _uploadLock{};
        BufferLock _jobLock{};
        GFXDevice& _context;
        Pipeline* _pipeline{ nullptr };
        Handle<ShaderProgram> _program{ INVALID_HANDLE<ShaderProgram> };
        /// Values in one half of the palette buffer
        size_t _capacity{ 0u };
        U64 _frame{ 0u };
        U32 _currentBase{ 0u };
        U32 _previousBase{ Animation::SkinPaletteTable::INVALID_OFFSET };
        /// The current half holds the palettes of the last frame
        bool _hasPalettes{ false };
    };

} // namespace Divide

#endif //DVD_RENDERING_SKIN_PALETTE_PASS_H_
