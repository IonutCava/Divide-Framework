/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

/*Code references:
    http://nolimitsdesigns.com/game-design/open-asset-import-library-animation-loader/
*/

#pragma once
#ifndef SCENE_ANIMATOR_H_
#define SCENE_ANIMATOR_H_

#include "AnimationEvaluator.h"
#include "AnimationClip.h"
#include "JointBounds.h"
#include "Core/Math/Headers/Line.h"

struct aiMesh;
struct aiNode;
struct aiScene;

namespace Divide
{

namespace Attorney
{
    class SceneAnimatorMeshImporter;
    class SceneAnimatorTestAccess;
};

class Mesh;
class ByteBuffer;
class MeshImporter;
class PlatformContext;

FWD_DECLARE_MANAGED_CLASS( AnimEvaluator );

class SceneAnimator
{
    friend class Attorney::SceneAnimatorMeshImporter;
    friend class Attorney::SceneAnimatorTestAccess;

  public:
    // index = frameIndex; entry = vectorIndex;
    using LineMap = vector<I32>;

    // index = animationID;
    using LineCollection = vector<LineMap>;

   public:
    explicit SceneAnimator(bool useDualQuat);

    ~SceneAnimator();

    /// This must be called to fill the SceneAnimator with valid data
    [[nodiscard]] bool init(PlatformContext& context, Bone_uptr&& skeleton);

    void release(bool releaseAnimations);
    void save(PlatformContext& context, ByteBuffer& dataOut) const;
    void load(PlatformContext& context, ByteBuffer& dataIn);

    [[nodiscard]] bool hasSkeleton() const noexcept;

    /// This function will adjust the current animations speed by a percentage.
    /// So, passing 100, would do nothing, passing 50, would decrease the speed
    /// by half, and 150 increase it by 50%
    void adjustAnimationSpeedBy(const U32 animationIndex, const D64 percent);
    void adjustAnimationSpeedTo(const U32 animationIndex, const D64 ticksPerSecond);

    /// Get the animation speed... in ticks per second
    [[nodiscard]] D64 animationSpeed(const U32 animationIndex) const;

    /// The frame index of the animation at time dt.
    /// This will wrap the dt value passed, so it is safe to pass 50000000 as a valid number
    [[nodiscard]] AnimEvaluator::FrameIndex frameIndexForTimeStamp(const U32 animationIndex, const D64 dt, const bool forward) const;

    [[nodiscard]] const BoneMatrices& transformMatrices(const U32 animationIndex, const U32 index) const;

    [[nodiscard]] const AnimEvaluator& animationByIndex(const U32 animationIndex) const;

    [[nodiscard]] AnimEvaluator& animationByIndex(const U32 animationIndex);

    [[nodiscard]] U32 frameCount(const U32 animationIndex) const;
    /// The nearest baked frame inside the clip, for a time at the speed the clip was baked with
    [[nodiscard]] U32 bakedFrameNear( U32 animationIndex, D64 seconds ) const;

    [[nodiscard]] const vector<std::unique_ptr<AnimEvaluator>>& animations() const noexcept;

    [[nodiscard]] const string& animationName(const U32 animationIndex) const;

    [[nodiscard]] U32 animationID( std::string_view animationName ) const;
    
    /// Returns the matrix of the bone given its name hash and the time.
    /// Be careful with this to make sure and send the correct dt. If the dt is
    /// different from what the model is currently at, the transform will be off
    [[nodiscard]] const mat4<F32>& boneTransform(const U32 animationIndex, const D64 dt, const bool forward, const U64 boneNameHash);

    [[nodiscard]] const mat4<F32>& boneTransform(const U32 animationIndex, const D64 dt, const bool forward, const U8 bIndex);

    [[nodiscard]] const mat4<F32>& boneOffsetTransform(const U64 boneNameHash);

    [[nodiscard]] Bone* boneByNameHash(U64 nameHash) const;
    [[nodiscard]] U8 boneIndexByNameHash(U64 nameHash) const;
    [[nodiscard]] const vector<Line>& skeletonLines(U32 animationIndex, U32 frameIndex);

    /// Returns the frame count of the longest registered animation
    [[nodiscard]] U32 getMaxAnimationFrames() const noexcept;

    [[nodiscard]] U8 boneCount() const noexcept;

    /// The bind transform of the skeleton's root bone. Every skinned pose already includes it.
    [[nodiscard]] const mat4<F32>& rootBindTransform() const noexcept;

    /// The flat skeleton and sampled clips of decision 0012. Not used for rendering yet.
    [[nodiscard]] const Animation::Skeleton& skeleton() const noexcept { return _flatSkeleton; }
    [[nodiscard]] const vector<Animation::AnimationClip>& clips() const noexcept { return _clips; }
    [[nodiscard]] const Animation::JointBounds& jointBounds() const noexcept { return _jointBounds; }
    [[nodiscard]] size_t skeletonSourceNodeCount() const noexcept { return _skeletonBuildStats._sourceNodeCount; }

    /// Mesh-space distance by which dual-quaternion skinning can move a vertex outside the posed joint boxes in any baked
    /// frame. Zero for matrix skinning.
    PROPERTY_R_IW( F32, skinBoundsPadding, 0.f );
    PROPERTY_R(bool, useDualQuaternion, true);

   private:
    bool init(PlatformContext& context);
    void buildBuffers(GFXDevice& gfxDevice);

    /// I/O operations
    void  saveSkeleton(ByteBuffer& dataOut, const Bone& parentIn) const;
    [[nodiscard]] Bone* loadSkeleton(ByteBuffer& dataIn,  Bone* parentIn);

    void calculate(U32 animationIndex, D64 ticks);
    void buildFlatAnimationData();

   private:
    Animation::Skeleton _flatSkeleton;
    Animation::JointBounds _jointBounds;
    vector<Animation::AnimationClip> _clips;
    /// Bone tree local transforms in the bind pose, depth first. Every evaluation into the tree starts from them.
    vector<mat4<F32>> _bindLocalTransforms;
    Animation::SkeletonBuildStats _skeletonBuildStats;
    /// Frame count of the longest registered animation
    U32 _maximumAnimationFrames = 0u;
    Bone_uptr _skeleton = nullptr;
    U8        _skeletonDepthCache = 0u;
    vector<AnimEvaluator_uptr> _animations;
    hashMap<U64, U32> _animationNameToID;
    mat4<F32> _boneTransformCache;
    LineCollection _skeletonLines;
    vector<vector<Line>> _skeletonLinesContainer;
};

namespace Attorney
{
    class SceneAnimatorMeshImporter
    {
        /// PASS OWNERSHIP OF ANIMATIONS TO THE ANIMATOR!!!
        static void registerAnimations(Divide::SceneAnimator& animator, vector<std::unique_ptr<AnimEvaluator>>& animations)
        {
            const size_t animationCount = animations.size();
            animator._animations.reserve(animationCount);
            for (size_t i = 0; i < animationCount; ++i)
            {
                animator._animations.emplace_back(std::move(animations[i]));
                insert(animator._animationNameToID, _ID(animator._animations[i]->name().c_str()), to_U32(i));
            }
            animations.clear();
        }

        static void buildBuffers(Divide::SceneAnimator& animator, GFXDevice& gfxDevice)
        {
            animator.buildBuffers(gfxDevice);
        }

        static void jointBounds(Divide::SceneAnimator& animator, Animation::JointBounds&& bounds)
        {
            animator._jointBounds = MOV(bounds);
        }

        static void skinBoundsPadding( Divide::SceneAnimator& animatorInOut, const F32 padding ) noexcept
        {
            animatorInOut.skinBoundsPadding( padding );
        }

        friend class Divide::Mesh;
        friend class Divide::MeshImporter;
        friend class SceneAnimatorTestAccess;
    };
};

};  // namespace Divide

#endif // SCENE_ANIMATOR_H_

#include "SceneAnimator.inl"
