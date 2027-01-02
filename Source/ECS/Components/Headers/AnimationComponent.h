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

namespace Divide {

class ShaderBuffer;
class AnimEvaluator;
class BoundingBox;
class SceneGraphNode;
struct IntersectionRay;
struct SGNRayResult;

namespace Animation
{
    struct SkinBounds;
}

FWD_DECLARE_MANAGED_CLASS(SceneAnimator);
namespace Attorney
{
    class AnimationSystemTestAccess;
}

/// The baked pose a node was last drawn with. Motion vectors measure the pose change from here, not from the clip's neighbouring frame.
class DrawnPoseHistory
{
   public:
    /// Records the pose drawn in this render frame and returns the animation frame drawn in the previous one.
    /// Every local player's view in the same render frame gets the same answer.
    /// Returns the current frame, so no pose change, if the node was not drawn then or drew another clip, whose frames live in a different buffer.
    [[nodiscard]] U32 advance( U32 clip, U32 frame, U64 renderFrame ) noexcept;

   private:
    static constexpr U64 NEVER_DRAWN = U64_MAX;

    U64 _renderFrame   = NEVER_DRAWN;
    U32 _clip          = 0u;
    U32 _frame         = 0u;
    U32 _previousFrame = 0u;
};

BEGIN_COMPONENT(Animation, ComponentType::ANIMATION)
    friend class Attorney::AnimationSystemTestAccess;
   public:
    explicit AnimationComponent(SceneGraphNode* parentSGN, PlatformContext& context);

    void setAnimator(SceneAnimator* animator);
    void loadFromXML( const XML::Node& pt ) override;

    /// Returns false, leaving the current clip playing, if no clip has this name
    bool playAnimation( std::string_view name );
    bool playAnimation(U32 pAnimIndex);
    bool playNextAnimation() noexcept;
    bool playPreviousAnimation() noexcept;

    [[nodiscard]] I32 frameCount(U32 animationID) const;

    [[nodiscard]] U8 boneCount() const;
    [[nodiscard]] bool frameTicked() const noexcept;

    [[nodiscard]] const vector<Line>& skeletonLines() const;
    [[nodiscard]] ShaderBuffer* getBoneBuffer() const;
    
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
    /// The baked frame skinning and skeleton lines draw. Pausing holds it; selecting a clip restarts it at 0.
    [[nodiscard]] U32 renderedFrameIndex() const noexcept { return to_U32(std::max(_frameIndex._curr, 0)); }

    /// The baked frame drawn in the previous render frame. Call it when the node is prepared for drawing, never from two threads at once.
    [[nodiscard]] U32 advanceDrawnPose( const U64 renderFrame ) noexcept { return _drawnPose.advance( animationIndex(), renderedFrameIndex(), renderFrame ); }

    [[nodiscard]] I32 frameCount() const { return frameCount( animationIndex() ); }

    [[nodiscard]] AnimEvaluator& getCurrentAnimation() const { return getAnimationByIndex(animationIndex()); }

    /// The boxes that bound this node's geometry in any pose. Owned by the scene node; null leaves the node's bounds alone.
    void setSkinBounds( const Animation::SkinBounds* bounds ) noexcept;
    /// Writes the local-space bounds of the rendered frame. Returns false if they have not changed since the last call.
    [[nodiscard]] bool takePoseBounds( BoundingBox& boundsOut ) noexcept;
    /// Makes the next takePoseBounds call write the bounds even if the frame has not changed
    void resetPoseBounds() noexcept;
    /// True if ray queries can test the rendered pose instead of this node's bounds
    [[nodiscard]] bool hasHitVolumes() const noexcept;
    /// Tests a world-space ray against the hit volumes of the rendered pose. Fills everything but the node's identity.
    [[nodiscard]] bool intersectHitVolumes( const IntersectionRay& ray, const mat4<F32>& worldMatrix, float2 range, SGNRayResult& hitOut ) const noexcept;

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
    /// Current animation index for the current SGN
    PROPERTY_R(U32, animationIndex, U32_MAX);

    PROPERTY_RW(bool, applyAnimationChangeToAllMeshes, true);

                  void playAnimations(const bool state)       noexcept { _playAnimations = state;}
    [[nodiscard]] bool playAnimations()                 const noexcept { return _playAnimations && s_globalAnimationState; }

   protected:
    static void GlobalAnimationState(const bool state) noexcept { s_globalAnimationState = state; }
    [[nodiscard]] static bool GlobalAnimationState() noexcept { return s_globalAnimationState; }

   protected:
    /// The skin palette of the rendered frame, or an empty span if there is none
    [[nodiscard]] std::span<const mat4<F32>> renderedPalette() const noexcept;

    void applyCharacterRootSettings();
    template<typename SelectClip>
    static bool ChangeCharacterClips( SceneGraphNode* node, const SelectClip& selectClip );

    void markLocalChange() noexcept;
    void setPlaybackDirection( bool reverse ) noexcept;
    [[nodiscard]] std::optional<ECS::CustomEvent> takeAnimationChange() noexcept;

    template<typename Emit>
    void emitAnimationEvents( const Emit& emit )
    {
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
    U32 _lastObservedFrameIndex = 0u;
    /// Clip and frame of the last pose bounds
    U32 _boundsClipIndex  = U32_MAX;
    U32 _boundsFrameIndex = U32_MAX;
    DrawnPoseHistory _drawnPose = {};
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
    bool _clipChanged              = false;
    bool _localPoseChanged         = false;
    bool _resyncAllSiblings        = false;
    bool _characterSettingsApplied = false;

    static bool s_globalAnimationState;
END_COMPONENT(Animation)

}  // namespace Divide

#endif //DVD_ANIMATION_COMPONENT_H_
