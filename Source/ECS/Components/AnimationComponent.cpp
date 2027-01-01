// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/AnimationComponent.h"

#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Systems/Headers/AnimationSystem.h"
#include "ECS/Systems/Headers/ECSManager.h"
#include "Editor/Headers/Editor.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"
#include "Geometry/Animations/Headers/SkinBounds.h"
#include "Geometry/Animations/Headers/SkinPaletteTable.h"
#include "Geometry/Shapes/Headers/Object3D.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Scenes/Headers/Scene.h"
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

    /// Scripts can ask for a clip in every update, so most characters should need no allocation
    using PartVector = fixed_vector<AnimationComponent*, 32, true>;

    /// Parts with the same animator are next to each other, otherwise in the order of the scene graph
    [[nodiscard]] PartVector CharacterParts( SceneGraphNode* const node )
    {
        PartVector ret;
        ForEachCharacterComponent( node, [&ret]( AnimationComponent& part )
        {
            if ( part.animator() == nullptr )
            {
                return;
            }

            size_t position = ret.size();
            for ( size_t i = ret.size(); i > 0u; --i )
            {
                if ( ret[i - 1u]->animator() == part.animator() )
                {
                    position = i;
                    break;
                }
            }
            ret.insert( ret.begin() + position, &part );
        } );
        return ret;
    }

    /// Calls func once for each group of neighbours that share an animator. Returns true if any call did.
    template<typename Func>
    bool ForEachAnimator( const std::span<AnimationComponent* const> parts, Func&& func )
    {
        bool ret = false;
        for ( size_t begin = 0u; begin < parts.size(); )
        {
            size_t end = begin + 1u;
            while ( end < parts.size() && parts[end]->animator() == parts[begin]->animator() )
            {
                ++end;
            }
            ret   = func( parts.subspan( begin, end - begin ) ) || ret;
            begin = end;
        }
        return ret;
    }

    [[nodiscard]] const AnimationComponent* InheritedPlaybackSource( SceneGraphNode* const node )
    {
        SceneGraphNode* const root = AnimationComponent::CharacterRoot( node );
        const AnimationComponent* const settings = root != node ? root->get<AnimationComponent>() : nullptr;
        return settings != nullptr && settings->animator() == nullptr ? settings : nullptr;
    }
}

void AnimationComponent::capturePlayback()
{
    if ( !_characterSettingsApplied )
    {
        applyCharacterRootSettings();
    }

    _simulationStart = PlaybackState
    {
        ._clip    = _animationIndex,
        ._speed   = _animationSpeed,
        ._offset  = _timeOffset,
        ._playing = _playAnimations,
        ._reverse = _playInReverse
    };
}

void AnimationComponent::preparePlaybackWrite()
{
    // A persistent mesh part may receive its first write before its first simulation tick.
    if ( _simulationStart || _parentSGN == nullptr || _parentSGN->sceneGraph() == nullptr )
    {
        return;
    }
    // The scene baseline stays active while scripts restart, after playback has already been restored.
    ECSManager& ecs = _parentSGN->sceneGraph()->GetECSManager();
    const AnimationSystem* const animation = ecs.ecsEngine().GetSystemManager()->GetSystem<AnimationSystem>();
    if ( animation != nullptr && animation->simulating() )
    {
        capturePlayback();
    }
}

bool AnimationComponent::editingDefaults() const noexcept
{
    if constexpr ( Config::Build::ENABLE_EDITOR )
    {
        return _simulationStart && _context.hasEditor() && _context.editor().simulationPaused();
    }
    else
    {
        return false;
    }
}

template<typename T, typename Setter>
void AnimationComponent::bindPlaybackField( EditorComponentField& fieldInOut,
                                            T AnimationComponent::* const member,
                                            T PlaybackState::* const savedMember,
                                            const Setter& set,
                                            const PlaybackScope scope )
{
    const auto visit = [this, scope]( const auto& apply )
    {
        SceneGraphNode* const root = CharacterRoot( _parentSGN );
        const bool whole = scope == PlaybackScope::CLIP_SELECTION ? _applyAnimationChangeToAllMeshes
                           : scope == PlaybackScope::CHARACTER || ( _animator == nullptr && root == _parentSGN );
        if ( root != nullptr && whole )
        {
            ForEachAnimationComponent( root, apply );
        }
        else
        {
            apply( *this );
        }
    };

    fieldInOut._data = &( this->*member );
    fieldInOut._dataSetter = [this, member, savedMember, set, visit, scope]( const void* const data, void* )
    {
        const T value = *static_cast<const T*>( data );
        if ( _editorComponent.loading() )
        {
            set( *this, value );
            return;
        }
        // Reselecting the highlighted clip creates no undo entry, even when siblings use other clips.
        if ( scope == PlaybackScope::CLIP_SELECTION && value == this->*member )
        {
            return;
        }
        visit( [&]( AnimationComponent& partInOut )
        {
            partInOut.preparePlaybackWrite();
            set( partInOut, value );
            if ( partInOut.editingDefaults() )
            {
                ( *partInOut._simulationStart ).*savedMember = partInOut.*member;
            }
        } );
    };
    fieldInOut._captureBeforeEdit = std::is_same_v<T, F32>;
    fieldInOut._undoDataSetterFactory = [this, member, savedMember, set, visit]( const void*, const void* )
    {
        // Parts can disappear independently of the owner. A script may also have changed the live value.
        struct PartValue
        {
            I64 _id;
            T   _live;
            T   _authored;
        };
        vector<PartValue> parts;
        visit( [&]( AnimationComponent& partInOut )
        {
            partInOut.preparePlaybackWrite();
            const T live = partInOut.*member;
            const T authored = partInOut._simulationStart ? ( *partInOut._simulationStart ).*savedMember : live;
            parts.push_back( { partInOut.editorComponent().getGUID(), live, authored } );
        } );
        const auto run = [this]()
        {
            const SceneGraph* const graph = _parentSGN != nullptr ? _parentSGN->sceneGraph() : nullptr;
            return graph != nullptr ? graph->parentScene().simulationRun() : 0u;
        };
        return [visit, member, savedMember, set, original = this->*member, parts = MOV( parts ), run, started = run()]( const void* const data )
        {
            const T value = *static_cast<const T*>( data );
            const bool undo = value == original;
            visit( [&]( AnimationComponent& partInOut )
            {
                const auto found = std::ranges::find( parts, partInOut.editorComponent().getGUID(), &PartValue::_id );
                if ( found == parts.end() )
                {
                    return;
                }
                partInOut.preparePlaybackWrite();
                const bool sameRun = partInOut._simulationStart && run() == started;
                const T previous = sameRun ? found->_live : found->_authored;
                set( partInOut, undo ? previous : value );
                if ( partInOut.editingDefaults() )
                {
                    ( *partInOut._simulationStart ).*savedMember = undo ? found->_authored : partInOut.*member;
                }
            } );
        };
    };
}

bool AnimationComponent::s_globalAnimationState = true;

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
    bindPlaybackField( playAnimationsField, &AnimationComponent::_playAnimations, &PlaybackState::_playing,
                       []( AnimationComponent& partInOut, const bool value )
    {
        partInOut.playAnimations( value );
    } );
    playAnimationsField._type = EditorComponentFieldType::PUSH_TYPE;
    playAnimationsField._basicType = PushConstantType::BOOL;
    playAnimationsField._readOnly = false;
    _editorComponent.registerField(MOV(playAnimationsField));

    EditorComponentField playAnimationsReverseField = {};
    playAnimationsReverseField._name = "Play Animations In Reverse";
    bindPlaybackField( playAnimationsReverseField, &AnimationComponent::_playInReverse, &PlaybackState::_reverse,
                       []( AnimationComponent& partInOut, const bool value )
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
    bindPlaybackField( animationSpeedField, &AnimationComponent::_animationSpeed, &PlaybackState::_speed,
                       []( AnimationComponent& partInOut, const F32 speed )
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
    bindPlaybackField( timeOffsetField, &AnimationComponent::_timeOffset, &PlaybackState::_offset,
                       []( AnimationComponent& partInOut, const F32 seconds )
    {
        partInOut.timeOffset( std::isfinite( seconds ) && seconds >= 0.f ? seconds : 0.f );
    }, PlaybackScope::CHARACTER );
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

AnimationComponent::~AnimationComponent()
{
    leaveBlendedPose();
}

void AnimationComponent::leaveBlendedPose() noexcept
{
    if ( _blendedPose != nullptr && _blendedPose->leader() == this )
    {
        _blendedPose->leader( nullptr );
    }
    _blendedPose.reset();
}

void AnimationComponent::leaveSuppliedPoses() noexcept
{
    leaveBlendedPose();
    _livePose.reset();
    _joinedLivePose = true;
}

void AnimationComponent::setAnimator(SceneAnimator* animator)
{
    if ( _animator != animator )
    {
        _pose         = {};
        _observedPose = {};
        _holdingFrame = false;
        leaveSuppliedPoses();
        _joinedLivePose = false;
    }

    if ( _simulationStart && _animator == nullptr && animator != nullptr &&
         !_characterSettingsApplied && InheritedPlaybackSource( _parentSGN ) != nullptr )
    {
        // Play captured the part before it could inherit the mesh settings. Capture again after loading its overrides.
        _simulationStart.reset();
    }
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
            bindPlaybackField( updateTypeField, &AnimationComponent::_animationIndex, &PlaybackState::_clip,
                               []( AnimationComponent& partInOut, const U32 clip )
            {
                if ( partInOut.playAnimation( clip ) )
                {
                    partInOut.markLocalChange();
                }
            }, PlaybackScope::CLIP_SELECTION );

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

    // Skinning shaders expect a pose from the first draw, which can come before the first fixed tick
    if ( _animator != nullptr && _animationIndex == U32_MAX )
    {
        if ( playAnimation( 0u ) )
        {
            markLocalChange();
        }
    }

    enabled(_animator != nullptr);
}

void AnimationComponent::resetTimers(const D64 parentTimeStamp) noexcept
{
    _holdingFrame = false;
    _currentTimeStamp = -1.0;
    _parentTimeStamp = parentTimeStamp;
    _frameIndex = {};
    _frameTicked = false;
}

void AnimationComponent::holdAnimationAt( const F32 seconds ) noexcept
{
    leaveSuppliedPoses();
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
    _holdingFrame   = true;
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

    const AnimationComponent* const rootComp = InheritedPlaybackSource( _parentSGN );
    if ( rootComp == nullptr )
    {
        return;
    }

    // Parts added during Play inherit authored values even when a script has changed the root.
    const auto& start = rootComp->_simulationStart;
    timeOffset( start ? start->_offset : rootComp->_timeOffset );
    _animationSpeed = start ? start->_speed : rootComp->_animationSpeed;
    _playAnimations = start ? start->_playing : rootComp->_playAnimations;
    setPlaybackDirection( start ? start->_reverse : rootComp->_playInReverse );
}

void AnimationComponent::joinLivePose()
{
    if ( _animator == nullptr || std::exchange( _joinedLivePose, true ) )
    {
        return;
    }

    ForEachCharacterComponent( _parentSGN, [this]( const AnimationComponent& part )
    {
        if ( _livePose == nullptr && part._animator == _animator )
        {
            _livePose = part._livePose;
        }
    } );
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
        partInOut.preparePlaybackWrite();
        partInOut.timeOffset( seconds );
    } );
}

void AnimationComponent::SetCharacterSpeed( SceneGraphNode* const node, const F32 speed )
{
    ForEachCharacterComponent( node, [speed]( AnimationComponent& partInOut )
    {
        partInOut.preparePlaybackWrite();
        partInOut.animationSpeed( speed );
    } );
}

void AnimationComponent::SetCharacterPlaying( SceneGraphNode* const node, const bool state )
{
    ForEachCharacterComponent( node, [state]( AnimationComponent& partInOut )
    {
        partInOut.preparePlaybackWrite();
        partInOut.playAnimations( state );
    } );
}

void AnimationComponent::SetCharacterReverse( SceneGraphNode* const node, const bool state )
{
    ForEachCharacterComponent( node, [state]( AnimationComponent& partInOut )
    {
        partInOut.preparePlaybackWrite();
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
        part->preparePlaybackWrite();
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
        partInOut.preparePlaybackWrite();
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

bool AnimationComponent::CrossfadeCharacterAnimation( SceneGraphNode* const node, const std::string_view name, const F32 seconds )
{
    const PartVector parts = CharacterParts( node );
    return CrossfadeParts( { parts.data(), parts.size() }, name, seconds );
}

bool AnimationComponent::PlayCharacterLayer( SceneGraphNode* const node,
                                             const U8 layer,
                                             const std::string_view name,
                                             const LayerSettings& settings )
{
    const PartVector parts = CharacterParts( node );
    return PlayLayerOnParts( { parts.data(), parts.size() }, layer, name, settings );
}

void AnimationComponent::StopCharacterLayer( SceneGraphNode* const node, const U8 layer, const F32 fadeSeconds )
{
    const PartVector parts = CharacterParts( node );
    StopLayerOnParts( { parts.data(), parts.size() }, layer, fadeSeconds );
}

bool AnimationComponent::SetCharacterPose( SceneGraphNode* const node, const std::span<const Animation::JointTransform> localPose )
{
    const PartVector parts = CharacterParts( node );
    return SetPoseOnParts( { parts.data(), parts.size() }, localPose );
}

void AnimationComponent::ClearCharacterPose( SceneGraphNode* const node )
{
    ForEachCharacterComponent( node, []( AnimationComponent& partInOut )
    {
        partInOut._livePose.reset();
    } );
}

bool AnimationComponent::SetPoseOnParts( const PartList parts, const std::span<const Animation::JointTransform> localPose )
{
    return ForEachAnimator( parts, [localPose]( const PartList group )
    {
        if ( localPose.size() != group.front()->_animator->skeleton().jointCount() )
        {
            return false;
        }

        const auto holder = std::find_if( group.begin(), group.end(), []( const AnimationComponent* const part )
        {
            return part->_livePose != nullptr;
        } );
        const std::shared_ptr<Animation::LivePose> live = holder != group.end()
                                                              ? (*holder)->_livePose
                                                              : std::make_shared<Animation::LivePose>( group.front()->_animator->skeleton() );
        if ( !live->set( localPose ) )
        {
            return false;
        }
        for ( AnimationComponent* const part : group )
        {
            part->_livePose = live;
        }
        return true;
    } );
}

bool AnimationComponent::CrossfadeParts( const PartList parts, const std::string_view name, const F32 seconds )
{
    return ForEachAnimator( parts, [name, seconds]( const PartList group )
    {
        AnimationComponent& first = *group.front();
        const U32 target          = first._animator->animationID( name );
        if ( target == U32_MAX )
        {
            return false;
        }

        for ( AnimationComponent* const part : group )
        {
            part->preparePlaybackWrite();
        }
        const bool fades                   = seconds > 0.f && first._animationIndex != U32_MAX && first._animationIndex != target;
        Animation::BlendedPose* const pose = fades ? ShareBlendedPose( group ) : nullptr;
        D64 startMilliseconds              = 0.0;
        if ( pose != nullptr )
        {
            const Animation::BlendedPose::Playback from
            {
                ._baseSeconds = first.clipSeconds(),
                ._baseClip    = first._animationIndex,
                ._reverse     = first._playInReverse
            };
            const D64 startSeconds = pose->crossfadeBase( from, target, first._timeOffset, seconds );
            startMilliseconds      = Time::SecondsToMilliseconds<D64>( std::max( startSeconds - first._timeOffset, 0.0 ) );
        }

        bool changed = false;
        for ( AnimationComponent* const part : group )
        {
            if ( part->playAnimation( target ) )
            {
                part->resetTimers( startMilliseconds );
                part->markLocalChange();
                changed = true;
            }
        }
        return changed;
    } );
}

bool AnimationComponent::PlayLayerOnParts( const PartList parts,
                                           const U8 layer,
                                           const std::string_view name,
                                           const LayerSettings& settings )
{
    return ForEachAnimator( parts, [layer, name, &settings]( const PartList group )
    {
        AnimationComponent& first = *group.front();
        const U32 clip            = first._animator->animationID( name );
        if ( clip == U32_MAX )
        {
            return false;
        }

        const Animation::BlendedPose::LayerClip request
        {
            ._maskID      = settings._joint.empty() ? 0u : _ID( settings._joint ),
            ._clip        = clip,
            ._fadeSeconds = settings._fadeSeconds,
            ._loop        = settings._loop
        };
        // Scripts can ask for the same layer in every update
        const bool playsAlready = std::all_of( group.begin(), group.end(), [&first]( const AnimationComponent* const part )
        {
            return part->_blendedPose != nullptr && part->_blendedPose == first._blendedPose;
        } ) && first._blendedPose->playsRequest( layer, request );
        if ( playsAlready )
        {
            return true;
        }

        vector<F32> jointWeights;
        if ( (!settings._loop && (clip >= first._animator->clips().size() || first._animator->clips()[clip].duration() <= 0.0)) ||
             (!settings._joint.empty() &&
              !Animation::MaskFromJoint( first._animator->skeleton(), request._maskID, jointWeights )) )
        {
            return false;
        }

        Animation::BlendedPose* const pose = ShareBlendedPose( group );
        if ( pose == nullptr )
        {
            return false;
        }

        pose->playLayer( layer, request, { jointWeights.data(), jointWeights.size() } );
        pose->advance
        ( {
            ._baseSeconds = first.clipSeconds(),
            ._speed       = first._animationSpeed,
            ._baseClip    = first._animationIndex,
            ._reverse     = first._playInReverse
        } );
        return true;
    } );
}

void AnimationComponent::StopLayerOnParts( const PartList parts, const U8 layer, const F32 fadeSeconds )
{
    for ( AnimationComponent* const part : parts )
    {
        if ( part->_blendedPose != nullptr )
        {
            part->_blendedPose->stopLayer( layer, fadeSeconds );
        }
    }
}

Animation::BlendedPose* AnimationComponent::ShareBlendedPose( const PartList parts )
{
    const SceneAnimator& animator                   = *parts.front()->_animator;
    const vector<Animation::AnimationClip>& clips   = animator.clips();
    std::shared_ptr<Animation::BlendedPose> pose    = parts.front()->_blendedPose;
    if ( pose == nullptr )
    {
        if ( animator.skeleton().empty() || clips.size() != animator.animations().size() )
        {
            return nullptr;
        }
        pose = std::make_shared<Animation::BlendedPose>( animator.skeleton(),
                                                         std::span<const Animation::AnimationClip>{ clips.data(), clips.size() } );
    }

    for ( AnimationComponent* const part : parts )
    {
        if ( part->_blendedPose != pose )
        {
            part->leaveBlendedPose();
            part->_blendedPose = pose;
        }
    }
    pose->leader( parts.front() );
    return pose.get();
}

Animation::BlendedPose* AnimationComponent::activeBlend() const noexcept
{
    return _blendedPose != nullptr && _blendedPose->active() ? _blendedPose.get() : nullptr;
}

D64 AnimationComponent::clipSeconds() const noexcept
{
    return Time::MillisecondsToSeconds<D64>( _parentTimeStamp ) + _timeOffset;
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

const Animation::AnimationClip* AnimationComponent::sampledClip() const noexcept
{
    if ( _holdingFrame || _animator == nullptr || _animationIndex >= _animator->animations().size() )
    {
        return nullptr;
    }

    const vector<Animation::AnimationClip>& clips = _animator->clips();
    return !_animator->skeleton().empty() && clips.size() == _animator->animations().size() ? &clips[_animationIndex] : nullptr;
}

F32 AnimationComponent::secondsInClip( const Animation::AnimationClip& clip ) const noexcept
{
    return to_F32( Animation::TimeInClip( clip, _playInReverse ? clip.duration() - clipSeconds() : clipSeconds(), true ) );
}

bool AnimationComponent::hasBakedFrame() const noexcept
{
    return _animator != nullptr && _animationIndex < _animator->animations().size() && renderedFrameIndex() < _animator->frameCount( _animationIndex );
}

Animation::PoseKey AnimationComponent::renderedPose() const noexcept
{
    constexpr U64 BIND_POSE = U64_MAX;

    if ( _livePose != nullptr )
    {
        return _livePose->key();
    }
    if ( const Animation::BlendedPose* const blend = activeBlend() )
    {
        return blend->key();
    }
    if ( _animator == nullptr )
    {
        return {};
    }

    const U64 clipBits = to_U64( _animationIndex ) << 32u;
    if ( const Animation::AnimationClip* const clip = sampledClip() )
    {
        return { ._source = _animator->poseSourceID(), ._pose = clipBits | std::bit_cast<U32>( secondsInClip( *clip ) ) };
    }
    // A held frame and a sampled time can share the same bits, in particular frame zero and time zero.
    constexpr U64 BAKED_FRAME = U64{ 1 } << 63u;
    return { ._source = _animator->poseSourceID(), ._pose = hasBakedFrame() ? BAKED_FRAME | clipBits | renderedFrameIndex() : BIND_POSE };
}

size_t AnimationComponent::describePose( const std::span<Animation::PoseLayer, Animation::BlendedPose::MAX_LAYERS> layersOut ) const noexcept
{
    if ( const Animation::BlendedPose* const blend = activeBlend() )
    {
        return blend->describe( layersOut );
    }

    const Animation::AnimationClip* const clip = sampledClip();
    if ( clip == nullptr )
    {
        return 0u;
    }

    // Located from the time in the key, so that characters with the same key show exactly the same pose. It is already inside the
    // clip, and rounding must not wrap its end around to the start.
    layersOut[0] =
    {
        ._current =
        {
            ._clip   = clip,
            ._cursor = Animation::LocateTime( *clip, secondsInClip( *clip ), false ),
            ._weight = 1.f
        }
    };
    return 1u;
}

const Animation::PoseEvaluator* AnimationComponent::evaluatePose() const
{
    if ( _livePose != nullptr )
    {
        return &_livePose->current();
    }

    struct EvaluatedPose
    {
        Animation::PoseEvaluator _evaluator{};
        Animation::PoseKey _pose{};
    };
    // Ray queries can come from any thread, and often ask for the same pose several times
    static thread_local EvaluatedPose s_evaluated{};

    std::array<Animation::PoseLayer, Animation::BlendedPose::MAX_LAYERS> layers{};
    const size_t layerCount = describePose( layers );
    if ( layerCount == 0u )
    {
        return nullptr;
    }

    const Animation::PoseKey pose = renderedPose();
    if ( s_evaluated._pose != pose )
    {
        s_evaluated._evaluator.evaluate( _animator->skeleton(), { layers.data(), layerCount } );
        s_evaluated._pose = pose;
    }
    return &s_evaluated._evaluator;
}

void AnimationComponent::skeletonLines( vector<Line>& linesOut ) const
{
    linesOut.clear();

    const Animation::PoseEvaluator* const pose = evaluatePose();
    if ( pose == nullptr )
    {
        if ( hasBakedFrame() )
        {
            linesOut = _animator->skeletonLines( _animationIndex, renderedFrameIndex() );
        }
        return;
    }

    const std::span<const mat4<F32>> model               = pose->model();
    const std::span<const Animation::JointIndex> parents = _animator->skeleton().parents();
    for ( size_t joint = 0u; joint < parents.size(); ++joint )
    {
        if ( parents[joint] != Animation::INVALID_JOINT )
        {
            linesOut.push_back
            ( {
                ._positionStart = model[parents[joint]].getRow( 3 ).xyz,
                ._positionEnd   = model[joint].getRow( 3 ).xyz,
                ._colourStart   = DefaultColours::RED_U8,
                ._colourEnd     = DefaultColours::RED_U8,
                ._widthStart    = 2.f,
                ._widthEnd      = 2.f
            } );
        }
    }
}

void AnimationComponent::setSkinBounds( const Animation::SkinBounds* const bounds ) noexcept
{
    _skinBounds = bounds;
    resetPoseBounds();
}

void AnimationComponent::resetPoseBounds() noexcept
{
    _boundsSource = NO_BOUNDS;
}

bool AnimationComponent::takePoseBounds( BoundingBox& boundsOut ) noexcept
{
    if ( _skinBounds == nullptr || _skinBounds->empty() )
    {
        return false;
    }

    if ( _livePose != nullptr )
    {
        const Animation::PoseKey pose = _livePose->key();
        if ( _boundsSource == LIVE_BOUNDS && _liveBounds == pose )
        {
            return false;
        }

        _boundsSource = LIVE_BOUNDS;
        _liveBounds   = pose;
        boundsOut     = _livePose->skinBounds( *_skinBounds );
        return true;
    }

    const U32 source = activeBlend() != nullptr ? BLENDED_BOUNDS : _animationIndex;
    if ( _boundsSource == source || (source != BLENDED_BOUNDS && source >= _skinBounds->_clipBounds.size()) )
    {
        return false;
    }

    boundsOut     = source == BLENDED_BOUNDS ? _skinBounds->_blendBounds : _skinBounds->_clipBounds[source];
    _boundsSource = source;
    return true;
}

std::span<const mat4<F32>> AnimationComponent::renderedPalette() const
{
    if ( const Animation::PoseEvaluator* const pose = evaluatePose() )
    {
        return pose->palette();
    }
    if ( !hasBakedFrame() )
    {
        return {};
    }

    const BoneMatrices& palette = _animator->transformMatrices( _animationIndex, renderedFrameIndex() );
    return { palette.data(), palette.size() };
}

bool AnimationComponent::hasHitVolumes() const noexcept
{
    const bool hasPose = _livePose != nullptr || activeBlend() != nullptr || sampledClip() != nullptr || hasBakedFrame();
    return hasPose && _skinBounds != nullptr && _skinBounds->hasHitVolumes();
}

bool AnimationComponent::intersectHitVolumes( const IntersectionRay& ray,
                                              const mat4<F32>& worldMatrix,
                                              const float2 range,
                                              SGNRayResult& hitOut ) const
{
    IntersectionRay meshRay{};
    if ( !hasHitVolumes() || !Animation::ToLocalRay( ray, worldMatrix, meshRay ) )
    {
        return false;
    }

    const std::optional<Animation::HitVolumeHit> hit = Animation::IntersectHitVolumes( *_skinBounds, renderedPalette(), meshRay, range );
    if ( !hit.has_value() )
    {
        return false;
    }

    hitOut.dist   = hit->_ray.dist;
    hitOut.inside = hit->_ray.inside;
    hitOut.hitTag = hit->_tag;
    hitOut.joint  = _animator->skeleton().paletteJoints()[hit->_paletteIndex];
    return true;
}

void AnimationComponent::requestSkinPalette( Animation::SkinPaletteTable& tableInOut )
{
    DIVIDE_ASSERT( _animator != nullptr );

    _poseReported = false;
    if ( activeBlend() == nullptr )
    {
        leaveBlendedPose();
    }

    const F32 tickShare               = to_F32( GFXDevice::FrameInterpolationFactor() );
    const Animation::PoseKey lastPose = std::exchange( _pose, _livePose != nullptr ? _livePose->key( tickShare ) : renderedPose() );
    _previousPose                     = lastPose.valid() ? lastPose : _pose;
    _previousSkinPaletteOffset        = _previousPose != _pose ? tableInOut.findPrevious( _previousPose ) : Animation::SkinPaletteTable::INVALID_OFFSET;
    _skinPaletteOffset                = tableInOut.find( _pose );
    if ( _skinPaletteOffset != Animation::SkinPaletteTable::INVALID_OFFSET )
    {
        return;
    }

    if ( _livePose != nullptr )
    {
        _skinPaletteOffset = tableInOut.add( _pose, *_animator, _livePose->between( tickShare ).palette() );
        return;
    }

    std::array<Animation::PoseLayer, Animation::BlendedPose::MAX_LAYERS> layers{};
    if ( const size_t layerCount = describePose( layers ); layerCount > 0u )
    {
        _skinPaletteOffset = tableInOut.add( _pose, *_animator, std::span<const Animation::PoseLayer>{ layers.data(), layerCount } );
    }
    else if ( hasBakedFrame() )
    {
        const BoneMatrices& palette = _animator->transformMatrices( _animationIndex, renderedFrameIndex() );
        _skinPaletteOffset          = tableInOut.add( _pose, *_animator, std::span<const mat4<F32>>{ palette.data(), palette.size() } );
    }
    else
    {
        _skinPaletteOffset = tableInOut.addBindPose( _pose, *_animator );
    }
}

void AnimationComponent::placeSkinPalettes( const U32 currentBase, const U32 previousBase ) noexcept
{
    constexpr U32 INVALID_OFFSET = Animation::SkinPaletteTable::INVALID_OFFSET;

    _skinPaletteOffset        += currentBase;
    _previousSkinPaletteOffset = _previousSkinPaletteOffset == INVALID_OFFSET || previousBase == INVALID_OFFSET ? _skinPaletteOffset
                                                                                                                : _previousSkinPaletteOffset + previousBase;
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
