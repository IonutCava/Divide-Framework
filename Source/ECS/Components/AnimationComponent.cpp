// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/AnimationComponent.h"

#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"
#include "Geometry/Shapes/Headers/Object3D.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/ProjectManager.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{

DVD_INSTANTIATE_SGN_COMPONENT_NODE_OPS(AnimationComponent);

namespace
{
    template<typename Func>
    void ForEachAnimationComponent( SceneGraphNode* const node, Func&& func )
    {
        if ( AnimationComponent* const comp = node->get<AnimationComponent>() )
        {
            func( *comp );
        }

        const SceneGraphNode::ChildContainer& children = node->getChildren();
        SharedLock<SharedMutex> childLock( children._lock );
        const U32 childCount = children._count;
        for ( U32 i = 0u; i < childCount; ++i )
        {
            SceneGraphNode* const child = children._data[i];
            if ( child->getNode().type() != SceneNodeType::TYPE_MESH )
            {
                ForEachAnimationComponent( child, func );
            }
        }
    }

    template<typename Func>
    void ForEachCharacterComponent( SceneGraphNode* const node, Func&& func )
    {
        if ( node != nullptr )
        {
            ForEachAnimationComponent( AnimationComponent::CharacterRoot( node ), func );
        }
    }

    template<typename T, typename Setter>
    void BindPlaybackField( EditorComponentField& fieldInOut,
                            AnimationComponent& ownerInOut,
                            T AnimationComponent::* const member,
                            const Setter& set,
                            const bool editFromAnyPart = false )
    {
        const auto visit = [&ownerInOut, editFromAnyPart]( const auto& apply )
        {
            SceneGraphNode* const node = ownerInOut.parentSGN();
            SceneGraphNode* const root = AnimationComponent::CharacterRoot( node );
            if ( root != nullptr && ( editFromAnyPart || ( ownerInOut.animator() == nullptr && root == node ) ) )
            {
                ForEachAnimationComponent( root, apply );
            }
            else
            {
                apply( ownerInOut );
            }
        };

        fieldInOut._data = &( ownerInOut.*member );
        fieldInOut._dataSetter = [&ownerInOut, set, visit]( const void* const data, void* )
        {
            const T value = *static_cast<const T*>( data );
            if ( ownerInOut.editorComponent().loading() )
            {
                set( ownerInOut, value );
                return;
            }
            visit( [set, value]( AnimationComponent& partInOut )
            {
                set( partInOut, value );
            } );
        };
        fieldInOut._captureBeforeEdit = std::is_same_v<T, F32>;
        fieldInOut._undoDataSetterFactory = [&ownerInOut, member, set, visit]( const void*, const void* )
        {
            // The editor removes history with the owner. Other parts can disappear independently.
            using PartValue = std::pair<I64, T>;
            vector<PartValue> parts;
            visit( [&parts, member]( const AnimationComponent& part )
            {
                parts.emplace_back( part.editorComponent().getGUID(), part.*member );
            } );
            return [visit, set, original = ownerInOut.*member, parts = MOV( parts )]( const void* const data )
            {
                const T value = *static_cast<const T*>( data );
                visit( [&]( AnimationComponent& partInOut )
                {
                    const auto found = std::ranges::find( parts, partInOut.editorComponent().getGUID(), &PartValue::first );
                    if ( found != parts.end() )
                    {
                        set( partInOut, value == original ? found->second : value );
                    }
                } );
            };
        };
    }
}

bool AnimationComponent::s_globalAnimationState = true;

U32 DrawnPoseHistory::advance( const U32 clip, const U32 frame, const U64 renderFrame ) noexcept
{
    const bool isSameClip = _renderFrame != NEVER_DRAWN && _clip == clip;
    if ( isSameClip && _renderFrame == renderFrame )
    {
        return _previousFrame;
    }

    _previousFrame = isSameClip && _renderFrame + 1u == renderFrame ? _frame : frame;
    _renderFrame   = renderFrame;
    _clip          = clip;
    _frame         = frame;

    return _previousFrame;
}

AnimationComponent::AnimationComponent(SceneGraphNode* parentSGN, PlatformContext& context)
    : BaseComponentType<AnimationComponent, ComponentType::ANIMATION>(parentSGN, context)
{
    EditorComponentField vskelField = {};
    vskelField._name = "Show Skeleton";
    vskelField._data = &_showSkeleton;
    vskelField._type = EditorComponentFieldType::SWITCH_TYPE;
    vskelField._basicType = PushConstantType::BOOL;
    vskelField._readOnly = false;
    _editorComponent.registerField(MOV(vskelField));

    EditorComponentField playAnimationsField = {};
    playAnimationsField._name = "Play Animations";
    BindPlaybackField( playAnimationsField, *this, &AnimationComponent::_playAnimations, []( AnimationComponent& partInOut, const bool value )
    {
        partInOut.playAnimations( value );
    } );
    playAnimationsField._type = EditorComponentFieldType::PUSH_TYPE;
    playAnimationsField._basicType = PushConstantType::BOOL;
    playAnimationsField._readOnly = false;
    _editorComponent.registerField(MOV(playAnimationsField));

    EditorComponentField playAnimationsReverseField = {};
    playAnimationsReverseField._name = "Play Animations In Reverse";
    BindPlaybackField( playAnimationsReverseField, *this, &AnimationComponent::_playInReverse, []( AnimationComponent& partInOut, const bool value )
    {
        partInOut.setPlaybackDirection( value );
    } );
    playAnimationsReverseField._type = EditorComponentFieldType::PUSH_TYPE;
    playAnimationsReverseField._basicType = PushConstantType::BOOL;
    playAnimationsReverseField._readOnly = false;
    _editorComponent.registerField(MOV(playAnimationsReverseField));

    EditorComponentField animationSpeedField = {};
    animationSpeedField._name                  = "Animation Speed";
    animationSpeedField._labelKey              = _ID( "EDITOR_ANIMATION_SPEED" );
    BindPlaybackField( animationSpeedField, *this, &AnimationComponent::_animationSpeed, []( AnimationComponent& partInOut, const F32 speed )
    {
        partInOut.animationSpeed( std::isfinite( speed ) && speed >= 0.f ? speed : 1.f );
    } );
    animationSpeedField._type                  = EditorComponentFieldType::PUSH_TYPE;
    animationSpeedField._basicType             = PushConstantType::FLOAT;
    animationSpeedField._range                 = { 0.01f, 100.0f };
    animationSpeedField._readOnly              = false;
    animationSpeedField._clampOnLoad           = false;
    _editorComponent.registerField( MOV( animationSpeedField ) );

    EditorComponentField timeOffsetField = {};
    timeOffsetField._name        = "Time Offset";
    timeOffsetField._labelKey    = _ID( "EDITOR_ANIMATION_TIME_OFFSET" );
    timeOffsetField._tooltip     = Locale::Get( _ID( "EDITOR_ANIMATION_TIME_OFFSET_TIP" ), false, "" );
    BindPlaybackField( timeOffsetField, *this, &AnimationComponent::_timeOffset, []( AnimationComponent& partInOut, const F32 seconds )
    {
        partInOut.timeOffset( std::isfinite( seconds ) && seconds >= 0.f ? seconds : 0.f );
    }, true );
    timeOffsetField._type        = EditorComponentFieldType::PUSH_TYPE;
    timeOffsetField._basicType   = PushConstantType::FLOAT;
    timeOffsetField._range       = { 0.0f, 600.0f };
    timeOffsetField._readOnly    = false;
    timeOffsetField._clampOnLoad = false;
    _editorComponent.registerField( MOV( timeOffsetField ) );

    EditorComponentField animationFrameIndexInfoField = {};
    animationFrameIndexInfoField._name = "Animation Frame Index";
    animationFrameIndexInfoField._tooltip = " [Curr - Prev - Next - Total]";
    animationFrameIndexInfoField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data) noexcept { *static_cast<int4*>(dataOut) = int4{ _frameIndex._curr, _frameIndex._prev, _frameIndex._next, frameCount() }; };
    animationFrameIndexInfoField._type = EditorComponentFieldType::PUSH_TYPE;
    animationFrameIndexInfoField._basicType = PushConstantType::IVEC4;
    animationFrameIndexInfoField._readOnly = true;
    animationFrameIndexInfoField._serialise = false;
    _editorComponent.registerField(MOV(animationFrameIndexInfoField));

    EditorComponentField resyncTimersField = {};
    resyncTimersField._name = "Resync All Siblings";
    resyncTimersField._range = { to_F32(resyncTimersField._name.length()) * 10, 20.0f };//dimensions
    resyncTimersField._type = EditorComponentFieldType::BUTTON;
    resyncTimersField._readOnly = false;
    _editorComponent.registerField(MOV(resyncTimersField));

    _editorComponent.onChangedCbk( [this]( const std::string_view field )
    {
        if ( field == "Show Skeleton" && _parentSGN != nullptr )
        {
            if ( _parentSGN->HasComponents( ComponentType::RENDERING ) )
            {
                _parentSGN->get<RenderingComponent>()->toggleRenderOption(
                    RenderingComponent::RenderOptions::RENDER_SKELETON, showSkeleton() );
            }
        }
        else if ( field == "Apply animation to entire mesh" )
        {
            _clipChanged = true;
        }
        else if ( field == "Resync All Siblings" )
        {
            _resyncAllSiblings = true;
        }
    } );

    enabled(false);
}

void AnimationComponent::setAnimator(SceneAnimator* animator)
{
    _animator = animator;
    if ( _animator != nullptr )
    {
        EditorComponentField updateTypeField = {};
        updateTypeField._name = "Animation";
        updateTypeField._range = { 0u, to_U32(_animator->animations().size()) };

        bool found = false;
        for ( EditorComponentField& field : _editorComponent.fields())
        {
            if ( field._name == updateTypeField._name)
            {
                field._range = updateTypeField._range;
                found = true;
                break;
            }
        }

        if (!found)
        {
            updateTypeField._type = EditorComponentFieldType::DROPDOWN_TYPE;
            updateTypeField._readOnly = false;
            updateTypeField._userData = this;
            updateTypeField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data)
            {
                *static_cast<U32*>(dataOut) = animationIndex();
            };

            updateTypeField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data) noexcept
            {
                playAnimation(*static_cast<const U32*>(data));
            };

            updateTypeField._displayNameGetter = [&](const U32 index, void* user_data) noexcept
            {
                return static_cast<AnimationComponent*>(user_data)->getAnimationByIndex(index).name().c_str();
            };

            _editorComponent.registerField(MOV(updateTypeField));

            EditorComponentField playAnimationsField = {};
            playAnimationsField._name = "Apply animation to entire mesh";
            playAnimationsField._data = &_applyAnimationChangeToAllMeshes;
            playAnimationsField._type = EditorComponentFieldType::SWITCH_TYPE;
            playAnimationsField._basicType = PushConstantType::BOOL;
            playAnimationsField._readOnly = false;
            _editorComponent.registerField(MOV(playAnimationsField));
        }

    }

    // Skinning shaders expect a bone buffer from the first draw, which can come before the first fixed tick
    if ( _animator != nullptr && _animationIndex == U32_MAX )
    {
        if ( playAnimation( 0u ) )
        {
            // Initialisation must not replay this part's clip or direction on a sibling with saved overrides.
            markLocalChange();
        }
    }

    enabled(_animator != nullptr);
}

void AnimationComponent::resetTimers(const D64 parentTimeStamp) noexcept
{
    _currentTimeStamp = -1.0;
    _parentTimeStamp = parentTimeStamp;
    _frameIndex = {};
    _frameTicked = false;
}

void AnimationComponent::holdAnimationAt( const F32 seconds ) noexcept
{
    if ( !_characterSettingsApplied )
    {
        applyCharacterRootSettings();
    }
    // Neither a pending reversal nor the first tick should resample the held frame.
    _playAnimations   = false;
    _sampledReverse   = _playInReverse;
    _currentTimeStamp = _parentTimeStamp;

    if ( _animator == nullptr || _animationIndex >= _animator->animations().size() )
    {
        return;
    }

    const I32 frame = to_I32( _animator->bakedFrameNear( _animationIndex, seconds ) );
    _frameIndex     = { ._curr = frame, ._prev = frame, ._next = frame };
}

bool AnimationComponent::playAnimation( const std::string_view name )
{
    if ( _animator == nullptr )
    {
        return false;
    }

    const U32 animationID = _animator->animationID( name );
    return animationID != U32_MAX && playAnimation( animationID );
}

void AnimationComponent::timeOffset( const F32 seconds ) noexcept
{
    DIVIDE_ASSERT( std::isfinite( seconds ) && seconds >= 0.f,
                   "Animation time offsets must be finite and non-negative" );

    _timeOffset = seconds;
    // Re-evaluate the frame on the next update, even if the parent time stamp has not moved
    _currentTimeStamp = -1.0;
}

void AnimationComponent::animationSpeed( const F32 speed ) noexcept
{
    DIVIDE_ASSERT( std::isfinite( speed ) && speed >= 0.f, "Animation speeds must be finite and non-negative" );

    _animationSpeed = speed;
}

void AnimationComponent::applyCharacterRootSettings()
{
    // A submesh can reach the animation system before its mesh hands it the animator; wait for it
    if ( _animator == nullptr || _parentSGN == nullptr )
    {
        return;
    }

    _characterSettingsApplied = true;

    SceneGraphNode* const           root     = CharacterRoot( _parentSGN );
    const AnimationComponent* const rootComp = root != _parentSGN ? root->get<AnimationComponent>() : nullptr;
    if ( rootComp == nullptr || rootComp->_animator != nullptr )
    {
        return;
    }

    timeOffset( rootComp->_timeOffset );
    _animationSpeed = rootComp->_animationSpeed;
    _playAnimations = rootComp->_playAnimations;
    setPlaybackDirection( rootComp->_playInReverse );
}

void AnimationComponent::loadFromXML( const XML::Node& pt )
{
    // The mesh loads before its parts. Inherit missing fields before reading a part's own overrides.
    if ( !_characterSettingsApplied )
    {
        applyCharacterRootSettings();
    }
    SGNComponent::loadFromXML( pt );
    if ( _clipChanged )
    {
        markLocalChange();
    }
}

void AnimationComponent::setPlaybackDirection( const bool reverse ) noexcept
{
    if ( _playInReverse != reverse )
    {
        _playInReverse    = reverse;
        _localPoseChanged = true;
    }
}

std::optional<ECS::CustomEvent> AnimationComponent::takeAnimationChange() noexcept
{
    if ( !_clipChanged && !_localPoseChanged )
    {
        return std::nullopt;
    }

    const bool propagate = _clipChanged && _applyAnimationChangeToAllMeshes;

    _clipChanged      = false;
    _localPoseChanged = false;
    return ECS::CustomEvent
    {
        ._type      = ECS::CustomEvent::Type::AnimationChanged,
        ._sourceCmp = this,
        ._flag      = _animationIndex,
        ._dataPair  =
        {
            ._first  = to_U16( propagate ? 1u : 0u ),
            ._second = to_U16( _playInReverse ? 1u : 0u )
        }
    };
}

SceneGraphNode* AnimationComponent::CharacterRoot( SceneGraphNode* const node ) noexcept
{
    for ( SceneGraphNode* it = node; it != nullptr; it = it->parent() )
    {
        if ( it->getNode().type() == SceneNodeType::TYPE_MESH )
        {
            return it;
        }
    }

    return node;
}

void AnimationComponent::SetCharacterTimeOffset( SceneGraphNode* const node, const F32 seconds )
{
    ForEachCharacterComponent( node, [seconds]( AnimationComponent& partInOut )
    {
        partInOut.timeOffset( seconds );
    } );
}

void AnimationComponent::SetCharacterSpeed( SceneGraphNode* const node, const F32 speed )
{
    ForEachCharacterComponent( node, [speed]( AnimationComponent& partInOut )
    {
        partInOut.animationSpeed( speed );
    } );
}

void AnimationComponent::SetCharacterPlaying( SceneGraphNode* const node, const bool state )
{
    ForEachCharacterComponent( node, [state]( AnimationComponent& partInOut )
    {
        partInOut.playAnimations( state );
    } );
}

void AnimationComponent::SetCharacterReverse( SceneGraphNode* const node, const bool state )
{
    ForEachCharacterComponent( node, [state]( AnimationComponent& partInOut )
    {
        partInOut.setPlaybackDirection( state );
    } );
}

void AnimationComponent::markLocalChange() noexcept
{
    // The character walk already visits every part. Replaying each part's clip on its
    // siblings would overwrite independent selections in event delivery order.
    _clipChanged      = false;
    _localPoseChanged = true;
}

bool AnimationComponent::PendingClips::select( SceneGraphNode* const node, const std::string_view name )
{
    bool changed = false;
    ForEachCharacterComponent( node, [this, name, &changed]( AnimationComponent& part )
    {
        const SceneAnimator* const animator = part.animator();
        const U32                  index    = animator != nullptr ? animator->animationID( name ) : U32_MAX;
        if ( index == U32_MAX )
        {
            return;
        }

        for ( auto& [component, pending] : _parts )
        {
            if ( component == &part )
            {
                changed |= std::exchange( pending, index ) != index;
                return;
            }
        }

        if ( part.animationIndex() != index )
        {
            _parts.emplace_back( &part, index );
            changed = true;
        }
    } );
    return changed;
}

void AnimationComponent::PendingClips::apply()
{
    for ( const auto& [part, index] : _parts )
    {
        if ( part->playAnimation( index ) )
        {
            part->markLocalChange();
        }
    }
    _parts.clear();
}

template<typename SelectClip>
bool AnimationComponent::ChangeCharacterClips( SceneGraphNode* const node, const SelectClip& selectClip )
{
    bool changed = false;
    ForEachCharacterComponent( node, [&selectClip, &changed]( AnimationComponent& partInOut )
    {
        if ( selectClip( partInOut ) )
        {
            partInOut.markLocalChange();
            changed = true;
        }
    } );
    return changed;
}

bool AnimationComponent::PlayCharacterAnimation( SceneGraphNode* const node, const U32 index )
{
    return ChangeCharacterClips( node, [index]( AnimationComponent& partInOut )
    {
        return partInOut.playAnimation( index );
    } );
}

bool AnimationComponent::PlayCharacterAnimation( SceneGraphNode* const node, const std::string_view name )
{
    return ChangeCharacterClips( node, [name]( AnimationComponent& partInOut )
    {
        return partInOut.playAnimation( name );
    } );
}

void AnimationComponent::PlayCharacterNextAnimation( SceneGraphNode* const node )
{
    ChangeCharacterClips( node, []( AnimationComponent& partInOut )
    {
        return partInOut.playNextAnimation();
    } );
}

void AnimationComponent::PlayCharacterPreviousAnimation( SceneGraphNode* const node )
{
    ChangeCharacterClips( node, []( AnimationComponent& partInOut )
    {
        return partInOut.playPreviousAnimation();
    } );
}

bool AnimationComponent::playAnimation(U32 pAnimIndex)
{
    if (!_animator || _animator->animations().empty())
    {
        return false;
    }

    if (pAnimIndex >= _animator->animations().size() )
    {
        pAnimIndex = _animator->animations().size() - 1u;
    }

    const U32 oldIndex = animationIndex();
    if ( oldIndex == pAnimIndex )
    {
        return false;
    }

    _animationIndex = pAnimIndex;  // only set this after the checks for good data and the object was actually inserted
    resetTimers(0.0);
    _clipChanged = true;
    return true;
}

bool AnimationComponent::playNextAnimation() noexcept
{
    if ( !_animator || _animator->animations().empty() )
    {
        return false;
    }

    return playAnimation( ( _animationIndex + 1u ) % to_U32( _animator->animations().size() ) );
}

bool AnimationComponent::playPreviousAnimation() noexcept
{
    if ( !_animator || _animator->animations().empty() )
    {
        return false;
    }

    U32 oldIndex = _animationIndex;
    if ( oldIndex == 0u || oldIndex == U32_MAX )
    {
        oldIndex = to_U32( _animator->animations().size() );
    }

    return playAnimation( oldIndex - 1u );
}

const vector<Line>& AnimationComponent::skeletonLines() const
{
    if ( _animator == nullptr || _animationIndex >= _animator->animations().size() )
    {
        static const vector<Line> s_noLines{};
        return s_noLines;
    }

    return _animator->skeletonLines( _animationIndex, renderedFrameIndex() );
}

ShaderBuffer* AnimationComponent::getBoneBuffer() const
{
    if ( _animator == nullptr || _animationIndex >= _animator->animations().size() )
    {
        return nullptr;
    }

    return _animator->animationByIndex( _animationIndex ).boneBuffer();
}

I32 AnimationComponent::frameCount(const U32 animationID) const
{
    if ( animationID == U32_MAX )
    {
        return 0;
    }
    DIVIDE_ASSERT(_animator != nullptr);

    return _animator->frameCount(animationID);
}

U8 AnimationComponent::boneCount() const
{
    DIVIDE_ASSERT(_animator != nullptr);

    return  _animator->boneCount();
}

bool AnimationComponent::frameTicked() const noexcept
{
    return _frameTicked;
}

AnimEvaluator& AnimationComponent::getAnimationByIndex(const U32 animationID) const
{
    DIVIDE_ASSERT(_animator != nullptr && animationID != U32_MAX);

    return _animator->animationByIndex(animationID);
}

} //namespace Divide
