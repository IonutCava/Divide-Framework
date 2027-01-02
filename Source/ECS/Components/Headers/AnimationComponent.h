/*
Copyright (c) 2018-2026 DIVIDE-Studio
Copyright (c) 2009-2026 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the Software
is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_ANIMATION_COMPONENT_H_
#define DVD_ANIMATION_COMPONENT_H_

#include "EditorComponent.h"
#include "SGNComponent.h"
#include "Core/Math/Headers/Line.h"
#include "Geometry/Animations/Headers/AnimationEvaluator.h"
#include "Geometry/Animations/Headers/BlendedPose.h"
#include "Geometry/Animations/Headers/LivePose.h"

namespace Divide {

class AnimEvaluator;
class BoundingBox;
class SceneGraphNode;
struct IntersectionRay;
struct SGNRayResult;

namespace Animation
{
    class BlendedPose;
    class SkinPaletteTable;
    struct SkinBounds;
}

FWD_DECLARE_MANAGED_CLASS(SceneAnimator);
namespace Attorney
{
    class AnimationSystemTestAccess;
}

BEGIN_COMPONENT(Animation, ComponentType::ANIMATION)
    friend class Attorney::AnimationSystemTestAccess;
   public:
    struct LayerSettings
    {
        /// The layer covers this joint and everything below it, or the whole skeleton if there is no name
        std::string_view _joint{};
        F32  _fadeSeconds{ 0.f };
        /// A clip that does not loop fades its layer out at its end
        bool _loop{ true };
    };

    explicit AnimationComponent(SceneGraphNode* parentSGN, PlatformContext& context);
    ~AnimationComponent() override;

    void setAnimator(SceneAnimator* animator);
    void onSimulationRemoved() noexcept { leaveSuppliedPoses(); }
    void loadFromXML( const XML::Node& pt ) override;

    /// Returns false, leaving the current clip playing, if no clip has this name
    bool playAnimation( std::string_view name );
    bool playAnimation(U32 pAnimIndex);
    bool playNextAnimation() noexcept;
    bool playPreviousAnimation() noexcept;

    [[nodiscard]] I32 frameCount(U32 animationID) const;

    [[nodiscard]] U8 boneCount() const;
    [[nodiscard]] bool frameTicked() const noexcept;

    /// Replaces the lines with one from each joint of the rendered pose to its parent
    void skeletonLines( vector<Line>& linesOut ) const;
    /// Adds the rendered pose to this frame's table and looks up the one that was rendered in the previous frame. Needs an animator.
    /// Call it once per frame: a second call would take the pose of this frame for the previous one.
    void requestSkinPalette( Animation::SkinPaletteTable& tableInOut );
    /// Turns the offsets that requestSkinPalette found into places in the GPU buffer. The second base is
    /// SkinPaletteTable::INVALID_OFFSET if the buffer does not hold the previous frame.
    void placeSkinPalettes( U32 currentBase, U32 previousBase ) noexcept;

    [[nodiscard]] AnimEvaluator& getAnimationByIndex(U32 animationID) const;

    void resetTimers(D64 parentTimeStamp) noexcept;

    /// Stops playing and shows the baked pose nearest to this time of the current clip, from the next drawn frame on.
    /// The time counts at the clip's imported speed, whatever its playback speed is now.
    /// Never wraps: a time after the clip shows its last baked pose, a time before it or NaN its first.
    /// Before setAnimator it only stops the playback, and the time is not remembered.
    /// Selecting another clip drops the hold: the new clip waits at its first frame until something plays or holds it.
    /// Only for this component: every submesh needs its own call. Shadow maps follow with the next scene update.
    /// playAnimations( true ) goes on from where the clock stood before the hold, not from the held pose.
    /// Call it from the thread that updates the scene.
    void holdAnimationAt( F32 seconds ) noexcept;

    [[nodiscard]] AnimEvaluator::FrameIndex frameIndex() const noexcept { return _frameIndex; }
    /// The baked frame at the current clip time. Pausing holds it; selecting a clip restarts it at 0.
    /// It is drawn only if the model has no sampled clips.
    [[nodiscard]] U32 renderedFrameIndex() const noexcept { return to_U32(std::max(_frameIndex._curr, 0)); }

    [[nodiscard]] I32 frameCount() const { return frameCount( animationIndex() ); }

    [[nodiscard]] AnimEvaluator& getCurrentAnimation() const { return getAnimationByIndex(animationIndex()); }

    /// The boxes that bound this node's geometry in any pose. Owned by the scene node; null leaves the node's bounds alone.
    void setSkinBounds( const Animation::SkinBounds* bounds ) noexcept;
    /// Writes local-space bounds that hold the rendered pose. They stay the same while one clip plays, and while clips blend.
    /// Returns false if they have not changed since the last call.
    [[nodiscard]] bool takePoseBounds( BoundingBox& boundsOut ) noexcept;
    /// Makes the next takePoseBounds call write the bounds even if they have not changed
    void resetPoseBounds() noexcept;
    /// True if ray queries can test the rendered pose instead of this node's bounds
    [[nodiscard]] bool hasHitVolumes() const noexcept;
    /// Tests a world-space ray against the hit volumes of the rendered pose. Fills everything but the node's identity.
    [[nodiscard]] bool intersectHitVolumes( const IntersectionRay& ray, const mat4<F32>& worldMatrix, float2 range, SGNRayResult& hitOut ) const;

    /// Seconds added to the clip time, so that copies of one character need not move in step.
    /// Must be finite and non-negative.
    PROPERTY_R( F32, timeOffset, 0.f );
    void timeOffset( F32 seconds ) noexcept;

    /// The mesh node that owns this node's character, or the node itself if no mesh owns it.
    /// A character's root may carry an animation component without an animator; its settings
    /// (time offset, speed, playing, reverse) then apply to the whole character.
    [[nodiscard]] static SceneGraphNode* CharacterRoot( SceneGraphNode* node ) noexcept;
    /// Each of these changes every animation component in the character that owns node,
    /// so a character's submeshes stay in step
    static void SetCharacterTimeOffset( SceneGraphNode* node, F32 seconds );
    static void SetCharacterSpeed( SceneGraphNode* node, F32 speed );
    static void SetCharacterPlaying( SceneGraphNode* node, bool state );
    static void SetCharacterReverse( SceneGraphNode* node, bool state );
    static bool PlayCharacterAnimation( SceneGraphNode* node, U32 index );
    static bool PlayCharacterAnimation( SceneGraphNode* node, std::string_view name );
    static void PlayCharacterNextAnimation( SceneGraphNode* node );
    static void PlayCharacterPreviousAnimation( SceneGraphNode* node );
    /// Like PlayCharacterAnimation, but blends from the current clip into the new one over some seconds of simulation time.
    /// All parts with the same animator follow the first of them.
    static bool CrossfadeCharacterAnimation( SceneGraphNode* node, std::string_view name, F32 seconds );
    /// Plays a clip over the character's current one, on a layer from 1 up to BlendedPose::MAX_LAYERS - 1. Higher layers cover lower ones.
    /// All parts with the same animator follow the first of them, in scene graph order, until no layer plays. Returns false if the character does not have the
    /// clip or the joint, or if the clip has no length and does not loop.
    static bool PlayCharacterLayer( SceneGraphNode* node, U8 layer, std::string_view name, const LayerSettings& settings );
    static void StopCharacterLayer( SceneGraphNode* node, U8 layer, F32 fadeSeconds );
    /// Shows this pose instead of the character's clips, which keep playing unseen. Call it from the scene's update, in every tick
    /// that moves the pose: frames blend from one tick to the next. Holds one parent-relative transform per joint of the animator's
    /// skeleton. Returns false if no part has a skeleton with that many joints. Vertices skinned with dual quaternions can stick out
    /// of the culling bounds, so use matrix skinning. Lasts until ClearCharacterPose, holdAnimationAt or the end of the simulation.
    static bool SetCharacterPose( SceneGraphNode* node, std::span<const Animation::JointTransform> localPose );
    static void ClearCharacterPose( SceneGraphNode* node );

    /// Collect clip selections during a synchronous load. The graph and its animators
    /// must stay alive and unchanged until apply() or destruction.
    class PendingClips
    {
    public:
        [[nodiscard]] bool select( SceneGraphNode* node, std::string_view name );
        void apply();

    private:
        vector<std::pair<AnimationComponent*, U32>> _parts;
    };

    PROPERTY_R(bool, showSkeleton, false);
    /// Must be finite and non-negative. Zero holds the clip; XML keeps values outside the editor slider.
    PROPERTY_R( F32, animationSpeed, 1.f );
    void animationSpeed( F32 speed ) noexcept;
    PROPERTY_RW(bool, playInReverse, false);

    /// Pointer to the mesh's animator. Owned by the mesh!
    POINTER_R(SceneAnimator, animator, nullptr);
    /// Where the skinning shaders find the rendered pose in the GPU buffer. U32_MAX until the first requestSkinPalette call.
    PROPERTY_R(U32, skinPaletteOffset, U32_MAX);
    /// The same for the pose of the previous frame, which motion vectors compare against
    PROPERTY_R(U32, previousSkinPaletteOffset, U32_MAX);
    /// What the two palettes hold, so that vertices skinned with them can be kept
    PROPERTY_R(Animation::PoseKey, pose);
    PROPERTY_R(Animation::PoseKey, previousPose);
    /// Where the SkinnedVertexPool keeps this mesh in the two poses this frame, or SkinnedVertexCache::INVALID_BASE
    PROPERTY_RW(U32, skinnedVertexBase, U32_MAX);
    PROPERTY_RW(U32, previousSkinnedVertexBase, U32_MAX);
    /// The last frame in which any view drew this node
    PROPERTY_RW(U64, lastDrawnFrame, 0u);
    /// Current animation index for the current SGN
    PROPERTY_R(U32, animationIndex, U32_MAX);

    PROPERTY_RW(bool, applyAnimationChangeToAllMeshes, true);

    void playAnimations( const bool state ) noexcept
    {
        _playAnimations = state;
        if ( state )
        {
            _holdingFrame = false;
        }
    }
    [[nodiscard]] bool playAnimations()                 const noexcept { return _playAnimations && s_globalAnimationState; }

   protected:
    static void GlobalAnimationState(const bool state) noexcept { s_globalAnimationState = state; }
    [[nodiscard]] static bool GlobalAnimationState() noexcept { return s_globalAnimationState; }

   protected:
    /// Everything that decides the rendered pose. Never invalid with an animator.
    [[nodiscard]] Animation::PoseKey renderedPose() const noexcept;
    /// Returns the number of layers in the rendered pose, or zero if it does not come from sampled clips
    [[nodiscard]] size_t describePose( std::span<Animation::PoseLayer, Animation::BlendedPose::MAX_LAYERS> layersOut ) const noexcept;
    /// The rendered pose, or null if it does not come from sampled clips. Valid until this thread asks for the next one.
    [[nodiscard]] const Animation::PoseEvaluator* evaluatePose() const;
    /// The skin palette of the rendered pose, or an empty span if there is none. Valid as long as the result of evaluatePose.
    [[nodiscard]] std::span<const mat4<F32>> renderedPalette() const;

    using PartList = std::span<AnimationComponent* const>;
    static bool CrossfadeParts( PartList parts, std::string_view name, F32 seconds );
    static bool PlayLayerOnParts( PartList parts, U8 layer, std::string_view name, const LayerSettings& settings );
    static void StopLayerOnParts( PartList parts, U8 layer, F32 fadeSeconds );
    static bool SetPoseOnParts( PartList parts, std::span<const Animation::JointTransform> localPose );
    /// The pose that parts with the animator of the first one share from now on. Null if the animator's clips cannot be blended.
    [[nodiscard]] static Animation::BlendedPose* ShareBlendedPose( PartList parts );
    /// Another part leads the pose if this one did
    void leaveBlendedPose() noexcept;
    void leaveSuppliedPoses() noexcept; ///< Back to the current clip, from blends and live poses
    /// The pose to draw instead of the current clip, or null while the character is not blending
    [[nodiscard]] Animation::BlendedPose* activeBlend() const noexcept;
    [[nodiscard]] D64 clipSeconds() const noexcept;

    /// The sampled form of the current clip. Null if there is no clip, or if the animator could not sample its clips.
    [[nodiscard]] const Animation::AnimationClip* sampledClip() const noexcept;
    /// Where the playback is in that clip
    [[nodiscard]] F32 secondsInClip( const Animation::AnimationClip& clip ) const noexcept;
    [[nodiscard]] bool hasBakedFrame() const noexcept;

    void applyCharacterRootSettings();
    void joinLivePose(); ///< A part added later takes the other parts' live pose. Visits them, so never call it from such a visit.
    template<typename SelectClip>
    static bool ChangeCharacterClips( SceneGraphNode* node, const SelectClip& selectClip );

    void markLocalChange() noexcept;
    void setPlaybackDirection( bool reverse ) noexcept;
    [[nodiscard]] std::optional<ECS::CustomEvent> takeAnimationChange() noexcept;

    template<typename Emit>
    void emitAnimationEvents( const Emit& emit )
    {
        // Once per drawn frame, however many updates there were before it. Shadows forget in every tick which poses still move.
        const bool interpolates = _livePose != nullptr && _livePose->movesBetweenTicks();
        if ( (_frameTicked && !std::exchange( _poseReported, true )) || interpolates )
        {
            emit( ECS::CustomEvent
            {
                ._type      = ECS::CustomEvent::Type::AnimationUpdated,
                ._sourceCmp = this,
                ._flag      = interpolates ? 1u : 0u
            } );
        }
        if ( std::optional<ECS::CustomEvent> change = takeAnimationChange() )
        {
            emit( MOV( *change ) );
        }
        if ( std::exchange( _resyncAllSiblings, false ) )
        {
            emit( ECS::CustomEvent
            {
                ._type      = ECS::CustomEvent::Type::AnimationReSync,
                ._sourceCmp = this,
                ._flag      = _animationIndex,
                ._data      = _playInReverse ? 1u : 0u
            } );
        }
    }

    AnimEvaluator::FrameIndex _frameIndex = {};
    const Animation::SkinBounds* _skinBounds = nullptr;
    /// Shared by every part of the character that has the same animator. Kept for one frame after blending ends, for motion vectors.
    std::shared_ptr<Animation::BlendedPose> _blendedPose;
    std::shared_ptr<Animation::LivePose> _livePose; ///< Shared in the same way. Null while the character shows its clips.
    Animation::PoseKey _liveBounds{};               ///< The live pose of the last pose bounds
    /// The pose in the last update, to find out if it moved
    Animation::PoseKey _observedPose{};
    static constexpr U32 NO_BOUNDS      = U32_MAX;
    static constexpr U32 BLENDED_BOUNDS = U32_MAX - 1u;
    static constexpr U32 LIVE_BOUNDS    = U32_MAX - 2u;
    /// The clip of the last pose bounds, or one of the values above
    U32 _boundsSource = NO_BOUNDS;
    /// Current animation timestamp for the current SGN
    D64 _currentTimeStamp = -1.0;
    /// Parent time stamp (e.g. Mesh). 
    /// Should be identical for all nodes of the same level with the same parent
    PROPERTY_R(D64, parentTimeStamp, 0.);

    struct PlaybackState
    {
        U32  _clip    = U32_MAX;
        F32  _speed   = 1.f;
        F32  _offset  = 0.f;
        bool _playing = true;
        bool _reverse = false;
    };

    enum class PlaybackScope : U8
    {
        ROOT_OR_PART,
        CHARACTER,
        CLIP_SELECTION
    };

    template<typename T, typename Setter>
    void bindPlaybackField( EditorComponentField& fieldInOut,
                            T AnimationComponent::* member,
                            T PlaybackState::* savedMember,
                            const Setter& set,
                            PlaybackScope scope = PlaybackScope::ROOT_OR_PART );

    void capturePlayback();
    void preparePlaybackWrite();
    [[nodiscard]] bool editingDefaults() const noexcept;

    std::optional<PlaybackState> _simulationStart;

    bool _sampledReverse           = false;
    bool _playAnimations           = true;
    bool _frameTicked              = false;
    bool _holdingFrame             = false;
    bool _poseReported             = false; ///< The scene knows the pose changed since it was last drawn
    bool _clipChanged              = false;
    bool _localPoseChanged         = false;
    bool _resyncAllSiblings        = false;
    bool _characterSettingsApplied = false;
    bool _joinedLivePose           = false;

    static bool s_globalAnimationState;
END_COMPONENT(Animation)

}  // namespace Divide

#endif //DVD_ANIMATION_COMPONENT_H_
