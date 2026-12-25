

#include "Headers/SceneAnimator.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Headers/AnimationUtils.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/ByteBuffer.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    constexpr U16 BYTE_BUFFER_VERSION_ANIMATOR = 1u;
    constexpr U16 BYTE_BUFFER_VERSION_SKELETON = 2u;

namespace
{
    mat4<F32> GetBoneGlobalTransform(Bone& bone)
    {
        if (bone.parent() != nullptr)
        {
            return bone._localTransform * GetBoneGlobalTransform(*bone.parent());
        }

        return bone._localTransform;
    }

    I32 CreateSkeleton(const Bone_uptr& piNode,
                       const mat4<F32>& parent,
                       vector<Line>& lines)
    {
        static Line s_line
        {
            ._positionStart = VECTOR3_ZERO,
            ._positionEnd = VECTOR3_UNIT,
            ._colourStart = DefaultColours::RED_U8,
            ._colourEnd = DefaultColours::RED_U8,
            ._widthStart = 2.0f,
            ._widthEnd = 2.0f
        };

        const mat4<F32>& me = GetBoneGlobalTransform(*piNode);

        if (piNode->parent())
        {
            Line& line = lines.emplace_back(s_line);
            line._positionStart = parent.getRow(3).xyz;
            line._positionEnd = me.getRow(3).xyz;
        }

        for (const Bone_uptr& bone : piNode->children())
        {
            CreateSkeleton(bone, me, lines);
        }

        return 1;
    }

    /// Clip time of baked frame N. The bake and the skeleton lines share it so both land on the same keys at key boundaries.
    [[nodiscard]] D64 BakedFrameTime(const U32 frameIndex) noexcept
    {
        return (frameIndex + 1u) / to_D64(ANIMATION_TICKS_PER_SECOND);
    }

    void CollectLocalTransforms(const Bone& bone, vector<mat4<F32>>& transformsOut)
    {
        transformsOut.push_back(bone._localTransform);
        for (const Bone_uptr& child : bone.children())
        {
            CollectLocalTransforms(*child, transformsOut);
        }
    }

    void RestoreLocalTransforms(Bone& bone, const vector<mat4<F32>>& transforms, size_t& index)
    {
        DIVIDE_ASSERT(index < transforms.size(), "RestoreLocalTransforms: the bone tree changed after its bind pose was collected");
        bone._localTransform = transforms[index++];
        for (const Bone_uptr& child : bone.children())
        {
            RestoreLocalTransforms(*child, transforms, index);
        }
    }
}

SceneAnimator::SceneAnimator(const bool useDualQuaternion)
    : _useDualQuaternion(useDualQuaternion)
{
}

SceneAnimator::~SceneAnimator()
{
    release(true);
}

void SceneAnimator::release(const bool releaseAnimations)
{
    _skeleton.reset();

    _skeletonLines.clear();
    _skeletonLinesContainer.clear();
    _skeletonDepthCache = U8_ZERO;
    _maximumAnimationFrames = 0u;
    _flatSkeleton.clear();
    _clips.clear();
    _bindLocalTransforms.clear();
    _jointBounds = {};
    _skeletonBuildStats = {};

    if (releaseAnimations)
    {
        _animationNameToID.clear();
        _animations.clear();
    }
}

void UpdateTransformContainer(const Bone_uptr& node, BoneMatrices& containerOut)
{
    if ( node != nullptr)
    {
        if ( node->_boneID != Bone::INVALID_BONE_IDX)
        {
            containerOut[node->_boneID] = node->_offsetMatrix * GetBoneGlobalTransform(*node);
        }

        for (const Bone_uptr& child :  node->children())
        {
            UpdateTransformContainer(child, containerOut);
        }
    }
}

bool SceneAnimator::init([[maybe_unused]] PlatformContext& context)
{
    Console::d_printfn(LOCALE_STR("LOAD_ANIMATIONS_BEGIN"));

    buildFlatAnimationData();

    // The bake below evaluates clips into the bone tree. Each clip starts from the bind pose, so a joint one clip
    // animates and the next does not keeps its bind transform, like the flat clips; the bind pose is restored afterwards too.
    _bindLocalTransforms.clear();
    if (_skeleton != nullptr)
    {
        _bindLocalTransforms.reserve(_skeleton->hierarchyDepth() + 1u);
        CollectLocalTransforms(*_skeleton, _bindLocalTransforms);
    }

    const U32 animationCount = to_U32(_animations.size());
    _skeletonLines.resize(animationCount);

    // pre-calculate the animations
    for (U32 i = 0u; i < animationCount; ++i)
    {
        if (_skeleton != nullptr)
        {
            size_t transformIndex = 0u;
            RestoreLocalTransforms(*_skeleton, _bindLocalTransforms, transformIndex);
        }

        AnimEvaluator* crtAnimation = _animations[i].get();
        const D64 duration = crtAnimation->duration();
        const D64 tickStep = crtAnimation->ticksPerSecond() / ANIMATION_TICKS_PER_SECOND;
        U32 frameCount = 0u;
        for (D64 ticks = 0; ticks < duration; ticks += tickStep)
        {
            calculate(i, BakedFrameTime(frameCount));

            BoneMatrices& transformMatrices = crtAnimation->transformMatrices().emplace_back();
            transformMatrices.resize(_skeletonDepthCache, MAT4_IDENTITY);
            UpdateTransformContainer(_skeleton, transformMatrices);
            ++frameCount;
        }

        Attorney::AnimEvaluatorSceneAnimator::frameCount(*crtAnimation, frameCount);
        _maximumAnimationFrames = std::max(frameCount, _maximumAnimationFrames);
        _skeletonLines[i].resize(frameCount, -1);

        if ( useDualQuaternion() )
        {
            crtAnimation->transformQuaternions().reserve(crtAnimation->transformMatrices().size());

            for (const BoneMatrices& transformMatrices : crtAnimation->transformMatrices() )
            {
                BoneQuaternions& transformQuaternions = crtAnimation->transformQuaternions().emplace_back();
                transformQuaternions.resize(transformMatrices.size());

                size_t index = 0u;
                for ( const mat4<F32>& matrix : transformMatrices )
                {
                    DualQuaternion& dualQuat = transformQuaternions[index++];
                    Util::ToDualQuaternion(matrix, dualQuat.a, dualQuat.b);
                }
            }
        }
    }

    if (_skeleton != nullptr)
    {
        size_t transformIndex = 0u;
        RestoreLocalTransforms(*_skeleton, _bindLocalTransforms, transformIndex);
    }

    Console::d_printfn(LOCALE_STR("LOAD_ANIMATIONS_END"), _skeletonDepthCache);

    return _skeletonDepthCache > 0;
}

U32 SceneAnimator::bakedFrameNear( const U32 animationIndex, const D64 seconds ) const
{
    // Of a step. Far below any visible movement and far above rounding errors.
    constexpr D64 SAME_POSE = 1e-3;

    const AnimEvaluator& clip = animationByIndex( animationIndex );
    U32 lastFrame             = std::max( clip.frameCount(), 1u ) - 1u;
    U32 startFrame            = 0u;
    // Baked frames start one step into the clip, so the last one can lie past its end. In a clip of whole steps that is its
    // start again, which no other frame shows.
    while ( lastFrame > 0u && BakedFrameTime( lastFrame ) * clip.ticksPerSecond() >= clip.duration() )
    {
        const D64 past = BakedFrameTime( lastFrame ) - clip.duration() / clip.ticksPerSecond();
        if ( past * ANIMATION_TICKS_PER_SECOND < SAME_POSE )
        {
            startFrame = lastFrame;
        }
        --lastFrame;
    }

    const D64 step = std::round( seconds * ANIMATION_TICKS_PER_SECOND );
    return step >= 1.0 ? to_U32( std::min( step - 1.0, to_D64( lastFrame ) ) ) : startFrame;
}

void SceneAnimator::buildFlatAnimationData()
{
    _flatSkeleton.clear();
    _clips.clear();
    _jointBounds = {};

    if (_skeleton == nullptr)
    {
        return;
    }

    vector<U64> animatedNameHashes;
    for (const AnimEvaluator_uptr& animation : _animations)
    {
        for (const AnimationChannel& channel : animation->channels())
        {
            animatedNameHashes.push_back(channel._nameKey);
        }
    }

    if (!Animation::BuildSkeleton(*_skeleton, animatedNameHashes, _flatSkeleton, _skeletonBuildStats))
    {
        Console::errorfn("SceneAnimator: could not build a flat skeleton from '{}' ({} nodes)", _skeleton->name(), _skeleton->hierarchyDepth() + 1u);
        return;
    }

    if (_skeletonBuildStats._shearedJointCount > 0u)
    {
        Console::warnfn("SceneAnimator: {} joints under '{}' have shear or a zero scale in their bind pose, which joint transforms cannot hold",
                        _skeletonBuildStats._shearedJointCount, _skeleton->name());
    }

    _clips.resize(_animations.size());
    for (size_t i = 0u; i < _animations.size(); ++i)
    {
        DIVIDE_EXPECTED_CALL(Animation::BuildClip(_flatSkeleton, *_animations[i], _clips[i]));
    }
}

void SceneAnimator::buildBuffers(GFXDevice& gfxDevice)
{
    // pay the cost upfront
    for (AnimEvaluator_uptr& crtAnimation : _animations)
    {
        DIVIDE_EXPECTED_CALL( crtAnimation->initBuffers(gfxDevice, useDualQuaternion()) );
    }
}

/// This will build the skeleton based on the scene passed to it and CLEAR EVERYTHING
bool SceneAnimator::init( PlatformContext& context, Bone_uptr&& skeleton)
{
    release(false);


    _skeleton = MOV(skeleton);
    _skeletonDepthCache = _skeleton->hierarchyDepth();

    DIVIDE_ASSERT(_skeletonDepthCache < U8_MAX, "SceneAnimator::init error: Too many bones for current node!");

    return init(context);
}

// ------------------------------------------------------------------------------------------------
// Calculates the node transformations for the scene.
void SceneAnimator::calculate(const U32 animationIndex, const D64 pTime)
{
    DIVIDE_ASSERT(_skeleton != nullptr);

    if (animationIndex >= _animations.size())
    {
        return;
    }

    _animations[animationIndex]->evaluate(pTime, *_skeleton);
}

Bone* SceneAnimator::boneByNameHash(const U64 nameHash) const
{
    DIVIDE_ASSERT(_skeleton != nullptr);

    return _skeleton->find(nameHash);
}

U8 SceneAnimator::boneIndexByNameHash(const U64 nameHash) const
{
    const Bone* bone = boneByNameHash(nameHash);

    return bone != nullptr ? bone->_boneID : Bone::INVALID_BONE_IDX;
}

const vector<Line>& SceneAnimator::skeletonLines(const U32 animationIndex, const U32 frameIndex)
{
    DIVIDE_ASSERT( animationIndex < _animations.size() );

    static const vector<Line> s_noLines{};

    LineMap& frameSlots = _skeletonLines[animationIndex];
    if (frameIndex >= frameSlots.size())
    {
        return s_noLines;
    }

    I32& vecIndex = frameSlots[frameIndex];

    if (vecIndex == -1)
    {
        vecIndex = to_I32(_skeletonLinesContainer.size());
        _skeletonLinesContainer.emplace_back();
    }

    vector<Line>& lines = _skeletonLinesContainer[vecIndex];
    if (lines.empty() && _skeleton != nullptr)
    {
        lines.reserve(boneCount());
        // The pose baked into frame N, evaluated from the bind pose like the bake, so the lines match the skinned mesh
        size_t transformIndex = 0u;
        RestoreLocalTransforms(*_skeleton, _bindLocalTransforms, transformIndex);
        calculate(animationIndex, BakedFrameTime(frameIndex));
        CreateSkeleton(_skeleton, MAT4_IDENTITY, lines);
        transformIndex = 0u;
        RestoreLocalTransforms(*_skeleton, _bindLocalTransforms, transformIndex);
    }

    return lines;
}

void SceneAnimator::save([[maybe_unused]] PlatformContext& context, ByteBuffer& dataOut) const
{
    if (_skeleton != nullptr)
    {
        saveSkeleton(dataOut, *_skeleton);
    }

    dataOut << BYTE_BUFFER_VERSION_ANIMATOR;

    const U32 nsize = to_U32(_animations.size());
    dataOut << nsize;

    for (U32 i = 0u; i < nsize; i++)
    {
        AnimEvaluator::save(*_animations[i], dataOut);
    }
}

void SceneAnimator::load(PlatformContext& context, ByteBuffer& dataIn)
{
    // make sure to clear this before writing new data
    release(true);
    DIVIDE_ASSERT(_animations.empty());

    _skeleton.reset(loadSkeleton(dataIn, nullptr));
    _skeletonDepthCache = to_U8(std::min(_skeleton->hierarchyDepth(), to_size(U8_MAX)));

    auto tempVer = decltype(BYTE_BUFFER_VERSION_ANIMATOR){0};
    dataIn >> tempVer;
    DIVIDE_EXPECTED_CALL(tempVer == BYTE_BUFFER_VERSION_ANIMATOR);

    U32 nsize = 0u;
    dataIn >> nsize;
    _animations.resize(nsize);

    for (U32 idx = 0u; idx < nsize; ++idx)
    {
        _animations[idx] = std::make_unique<AnimEvaluator>();
        AnimEvaluator::load(*_animations[idx], dataIn);
        // get all the animation names so I can reference them by name and get the correct id
        insert(_animationNameToID, _ID(_animations[idx]->name().c_str()), idx);
    }

    init(context);
}

void SceneAnimator::saveSkeleton(ByteBuffer& dataOut, const Bone& parent) const
{
    dataOut << BYTE_BUFFER_VERSION_SKELETON;

    dataOut << parent.name();
    dataOut << parent._offsetMatrix;
    dataOut << parent._localTransform;
    dataOut << parent._boneID;

    const U32 nsize = to_U32(parent.children().size());
    dataOut << nsize;
    for (const Bone_uptr& child : parent.children())
    {
        saveSkeleton(dataOut, *child);
    }
}

Bone* SceneAnimator::loadSkeleton(ByteBuffer& dataIn, Bone* parentIn)
{
    auto tempVer = decltype(BYTE_BUFFER_VERSION_SKELETON){0};
    dataIn >> tempVer;
    DIVIDE_EXPECTED_CALL(tempVer == BYTE_BUFFER_VERSION_SKELETON);

    string tempString;
    dataIn >> tempString;
    // create a node and set the parent, in the case this is the root node, it will be null
    Bone* internalNode = new Bone(tempString, parentIn);

    dataIn >> internalNode->_offsetMatrix;

    dataIn >> internalNode->_localTransform;

    dataIn >> internalNode->_boneID;

    U32 nsize = 0u;
    dataIn >> nsize;

    for (U32 a = 0u; a < nsize; a++)
    {
        Bone* crtNode = loadSkeleton(dataIn, internalNode);
        DIVIDE_UNUSED(crtNode);
    }

    return internalNode;
}

} //namespace Divide
