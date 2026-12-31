// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/RenderingComponent.h"
#include "Headers/AnimationComponent.h"
#include "Headers/BoundsComponent.h"
#include "Headers/EnvironmentProbeComponent.h"
#include "Headers/TransformComponent.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Editor/Headers/Editor.h"

#include "Managers/Headers/ProjectManager.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"

#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Headers/IMPrimitive.h"
#include "Platform/Video/Headers/PlanarTargets.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

#include "Scenes/Headers/SceneState.h"
#include "Scenes/Headers/Scene.h"

#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Shapes/Headers/Mesh.h"

#include "Rendering/Camera/Headers/Camera.h"
#include "Core/Memory/Headers/AllocationTracker.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Rendering/Headers/Renderer.h"
#include "Rendering/RenderPass/Headers/NodeBufferedData.h"
#include "Rendering/RenderPass/Headers/PlanarReflectionFilter.h"
#include "Rendering/RenderPass/Headers/PlanarReflector.h"
#include "Rendering/RenderPass/Headers/RenderPassExecutor.h"

#include "Utility/Headers/Localization.h"

namespace Divide
{

    DVD_INSTANTIATE_SGN_COMPONENT_NODE_OPS(RenderingComponent);

    namespace
    {
        constexpr I16 g_renderRangeLimit = I16_MAX;

        using AtomicLoDCounts = std::array<std::atomic<U32>, RenderingComponent::MAX_LOD_LEVEL>;
        AtomicLoDCounts g_displayLoDNodes{};
        std::array<AtomicLoDCounts, RenderingComponent::MAX_LOD_COUNTER_GROUPS> g_displayLoDGroupNodes{};
        std::array<string, RenderingComponent::MAX_LOD_COUNTER_GROUPS> g_lodCounterGroupNames{};
        std::atomic<U8> g_lodCounterGroupCount{ 0u };
        std::atomic_bool g_countDisplayLoDs{ false };
        std::atomic<U32> g_displayLoDView{ 0u };
        Mutex g_lodCounterGroupLock;
        std::atomic<U32> g_renderPackageCount{ 0u };

        struct PlanarUsers
        {
            Mutex _lock; ///< Scenes register components from worker threads
            vector<RenderingComponent*> _components;
            std::atomic<U32> _reflectors{ 0u };
            std::atomic<U32> _refractors{ 0u };
        };

        PlanarUsers g_planarUsers;

        void SetInstanceBufferDefine( Material& material, const bool enabled )
        {
            const auto& bindings = material.shaderAttributes()._vertexBindings;
            if ( enabled && eastl::any_of( bindings.begin(), bindings.end(), []( const VertexBinding& binding )
            {
                return !binding._perVertexInputRate;
            } ) )
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "Storage-buffer instancing cannot offset per-instance vertex attributes" );
            }
            material.setShaderDefine( ShaderType::COUNT, "STORAGE_BUFFER_INSTANCING", enabled );
        }
    }

    void SetNodeIndirectionIndex( RenderPackage& package, const bool uniformIndirection, const U32 indirectionIndex ) noexcept
    {
        if ( uniformIndirection && indirectionIndex == NodeIndirectionData::INVALID_IDX )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "Instanced draw has no node indirection index" );
        }

        constexpr U64 INDEX_BINDING = _ID( "INDIRECT_DATA_IDX" );
        const U32 newIndex = uniformIndirection ? indirectionIndex : NodeIndirectionData::INVALID_IDX;
        if ( package.nodeIndirectionIndex() == newIndex )
        {
            // Every pass gets here for every node it draws, so only Debug builds read the uniforms again
            if constexpr ( Config::Build::IS_DEBUG_BUILD )
            {
                DIVIDE_ASSERT( package.pushConstantsCmd()._uniformData->contains( INDEX_BINDING ) == uniformIndirection,
                               "A render package lost its node index. Recorded commands must use a copy of its uniforms, because merging them clears the source" );
            }
            return;
        }

        if ( uniformIndirection )
        {
            package.pushConstantsCmd()._uniformData->set( INDEX_BINDING, PushConstantType::UINT, indirectionIndex );
        }
        else
        {
            package.pushConstantsCmd()._uniformData->remove( INDEX_BINDING );
        }
        package._nodeIndirectionIndex = newIndex;
    }

    RenderingComponent::RenderingComponent( SceneGraphNode* parentSGN, PlatformContext& context )
        : BaseComponentType<RenderingComponent, ComponentType::RENDERING>( parentSGN, context ),
        _gfxContext( context.gfx() ),
        _nodeType( parentSGN->getNode().type() )
    {
        _lodLevels.fill( 0u );
        _lodLockLevels.fill( { false, U8_ZERO } );
        _renderRange.min = 0.f;
        _renderRange.max = g_renderRangeLimit;

        instantiateMaterial( parentSGN->getNode().getMaterialTemplate() );

        toggleRenderOption( RenderOptions::RENDER_GEOMETRY, true );
        toggleRenderOption( RenderOptions::CAST_SHADOWS, true );
        toggleRenderOption( RenderOptions::RECEIVE_SHADOWS, true );
        toggleRenderOption( RenderOptions::IS_VISIBLE, true );

        _showAxis = renderOptionEnabled( RenderOptions::RENDER_AXIS );
        const auto registerRenderSwitch = [this]( const char* name, const char* tooltip, const RenderOptions option )
        {
            EditorComponentField field = {};
            field._name                  = name;
            field._tooltip               = tooltip;
            field._type                  = EditorComponentFieldType::PUSH_TYPE;
            field._basicType             = PushConstantType::BOOL;
            field._dataGetter            = [this, option]( void* dataOut, [[maybe_unused]] void* userData )
            {
                *static_cast<bool*>( dataOut ) = renderOptionEnabled( option );
            };
            field._dataSetter            = [this, option]( const void* data, [[maybe_unused]] void* userData )
            {
                const bool state = *static_cast<const bool*>( data );
                if ( _editorComponent.loading() )
                {
                    loadRenderOption( option, state );
                }
                else
                {
                    toggleRenderOption( option, state );
                }
            };
            field._undoDataSetterFactory = [this, option]( [[maybe_unused]] const void* oldValue, const void* newValue )
            {
                return makeRenderOptionUndoSetter( option, *static_cast<const bool*>( newValue ) );
            };
            _editorComponent.registerField( MOV( field ) );
        };
        {
            EditorComponentField occlusionCullField = {};
            occlusionCullField._name = "HiZ Occlusion Cull";
            occlusionCullField._data = &_occlusionCull;
            occlusionCullField._type = EditorComponentFieldType::PUSH_TYPE;
            occlusionCullField._basicType = PushConstantType::BOOL;
            occlusionCullField._readOnly = false;
            _editorComponent.registerField( MOV( occlusionCullField ) );
        }
        registerRenderSwitch( "Visible",
                              "Also applies to child nodes. A hidden node casts no shadow and keeps its collision.",
                              RenderOptions::IS_VISIBLE );
        {
            EditorComponentField vaxisField = {};
            vaxisField._name = "Show Debug Axis";
            vaxisField._data = &_showAxis;
            vaxisField._type = EditorComponentFieldType::SWITCH_TYPE;
            vaxisField._basicType = PushConstantType::BOOL;
            vaxisField._readOnly = false;
            _editorComponent.registerField( MOV( vaxisField ) );
        }
        registerRenderSwitch( "Receives Shadows", "Also applies to child nodes.", RenderOptions::RECEIVE_SHADOWS );
        if ( DrawsInWorldAO( _nodeType ) )
        {
            EditorComponentField worldAOField = {};
            worldAOField._name = "World AO Participation";
            worldAOField._tooltip = "This renderable node only. Automatic excludes terrain, animation, vegetation and translucent materials.";
            worldAOField._type = EditorComponentFieldType::DROPDOWN_TYPE;
            worldAOField._basicType = PushConstantType::UINT;
            worldAOField._range = {0.f, 3.f};
            worldAOField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* userData)
            {
                const std::optional<bool> state = drawStateOverride(ShadowMap::WorldAOStagePass());
                *static_cast<U32*>(dataOut) = state.has_value() ? (*state ? 1u : 2u) : 0u;
            };
            worldAOField._dataSetter = [this](const void* data, [[maybe_unused]] void* userData)
            {
                const U32 value = *static_cast<const U32*>(data);
                if (value == 0u)
                {
                    clearDrawStateOverride(ShadowMap::WorldAOStagePass());
                }
                else if (value < 3u)
                {
                    setDrawStateOverride(ShadowMap::WorldAOStagePass(), value == 1u);
                }
                else
                {
                    Console::errorfn(LOCALE_STR( "ERROR_ECS_INVALID_WORLD_AO_PARTICIPATION_VALUE" ), value);
                }
            };
            worldAOField._displayNameGetter = [](const U32 index, [[maybe_unused]] void* userData) noexcept
            {
                constexpr const char* names[] = {"Automatic", "Include", "Exclude"};
                return index < 3u ? names[index] : "Invalid";
            };
            _editorComponent.registerField(MOV(worldAOField));
        }
        registerRenderSwitch( "Casts Shadows", "Also applies to child nodes.", RenderOptions::CAST_SHADOWS );
        _editorComponent.onChangedCbk( [this]( const std::string_view field )
                                       {
                                           if ( field == "Show Debug Axis" )
                                           {
                                               toggleRenderOption( RenderOptions::RENDER_AXIS, _showAxis );
                                           }
                                       } );

        const SceneNode& node = _parentSGN->getNode();
        if ( Is3DObject (node.type()) )
        {
            // Do not cull the sky
            if ( static_cast<const Object3D&>(node).type() == SceneNodeType::TYPE_SKY )
            {
                occlusionCull( false );
            }
        }

        RenderPassExecutor::OnRenderingComponentCreation( this );
    }

    RenderingComponent::~RenderingComponent()
    {
        g_renderPackageCount.fetch_sub( to_U32( _renderPackages.size() ), std::memory_order_relaxed );

        updatePlanarUser( false, false );
        DestroyResource( _materialInstance );
        RenderPassExecutor::OnRenderingComponentDestruction( this );
    }

    bool RenderingComponent::isMirror() const
    {
        if ( _reflectionCallback || _materialInstance == INVALID_HANDLE<Material> || _parentSGN->isDetached() )
        {
            return false;
        }
        const Material* material = Get( _materialInstance );
        return material->isReflective() && material->properties().reflectorType() == ReflectorType::PLANAR;
    }

    void RenderingComponent::updateViewUse()
    {
        const bool mirror = isMirror();
        updatePlanarUser( _reflectionCallback || mirror, static_cast<bool>( _refractionCallback ) );

        const bool custom     = _reflectionCallback || _refractionCallback;
        const NodeViews views = custom ? NodeViews::CUSTOM : mirror ? NodeViews::DEFAULT : NodeViews::NONE;
        if ( views != _listedViews )
        {
            _listedViews = views;
            _parentSGN->sceneGraph()->setNodeDrawsViews( _parentSGN, views );
        }
    }

    void RenderingComponent::updatePlanarUser( const bool reflects, const bool refracts )
    {
        if ( reflects == _planarReflector && refracts == _planarRefractor )
        {
            return;
        }

        LockGuard<Mutex> w_lock( g_planarUsers._lock );
        const bool wasUser = _planarReflector || _planarRefractor;
        const bool isUser  = reflects || refracts;
        if ( isUser && !wasUser )
        {
            g_planarUsers._components.push_back( this );
        }
        else if ( !isUser && wasUser )
        {
            erase( g_planarUsers._components, this );
        }

        g_planarUsers._reflectors.fetch_add( to_U32( reflects ) - to_U32( _planarReflector ), std::memory_order_relaxed ); // May wrap to -1
        g_planarUsers._refractors.fetch_add( to_U32( refracts ) - to_U32( _planarRefractor ), std::memory_order_relaxed );
        dropPlanarTextures( _planarReflector && !reflects, _planarRefractor && !refracts ); // Another surface may take over the slot
        _planarReflector = reflects;
        _planarRefractor = refracts;
    }

    PlanarTargetDemand RenderingComponent::GetPlanarTargetDemand() noexcept
    {
        return
        {
            ._reflectors = g_planarUsers._reflectors.load( std::memory_order_relaxed ),
            ._refractors = g_planarUsers._refractors.load( std::memory_order_relaxed )
        };
    }

    void RenderingComponent::DropPlanarTextures()
    {
        LockGuard<Mutex> w_lock( g_planarUsers._lock );
        for ( RenderingComponent* const component : g_planarUsers._components )
        {
            component->dropPlanarTextures( true, true );
        }
    }

    void RenderingComponent::dropPlanarTextures( const bool reflection, const bool refraction )
    {
        LockGuard<SharedMutex> w_lock( _renderPackagesLock );
        const bool dropReflection = reflection && _reflectionPlanar.first != INVALID_HANDLE<Texture>;
        const bool dropRefraction = refraction && _refractionPlanar.first != INVALID_HANDLE<Texture>;
        if ( !dropReflection && !dropRefraction )
        {
            return;
        }

        if ( dropReflection )
        {
            _reflectionPlanar = { INVALID_HANDLE<Texture>, {} };
        }
        if ( dropRefraction )
        {
            _refractionPlanar = { INVALID_HANDLE<Texture>, {} };
        }
        clearDrawPackages(); // They copy the bindings. A surface not redrawn this frame shows the default texture until it is
    }

    void RenderingComponent::instantiateMaterial( const Handle<Material> material )
    {
        if ( material == INVALID_HANDLE<Material> )
        {
            return;
        }

        Handle<Material> newInstance = INVALID_HANDLE<Material>;
        const bool   allowXMLOverrides = _nodeType == SceneNodeType::TYPE_SUBMESH;
        const string suffix            = Util::StringFormat( "{}_instance_{}", _parentSGN->name(), _parentSGN->getGUID() );
        if ( Material::Clone( material, newInstance, suffix, allowXMLOverrides ) &&
             newInstance != INVALID_HANDLE<Material> )
        {
            if ( _materialInstance != INVALID_HANDLE<Material> )
            {
                if constexpr ( Config::Build::ENABLE_EDITOR )
                {
                    if ( context().hasEditor() )
                    {
                        // Drop material-capturing undo before the previous instance is freed.
                        Attorney::EditorEditorComponent::clearUndoForOwner( context().editor(),
                                                                            _editorComponent.getGUID() );
                    }
                }
            }
            const bool receivesShadows = renderOptionEnabled( RenderOptions::RECEIVE_SHADOWS );
            DestroyResource( _materialInstance );
            _materialInstance = newInstance;
            _emissiveOverride.reset();
            _materialCoverageRevision = U64_MAX;
            ResourcePtr<Material> mat = Get(_materialInstance);

            DIVIDE_ASSERT( !mat->resourceName().empty() );
            mat->properties().receivesShadows( receivesShadows );

            EditorComponentField materialField = {};
            materialField._name = "Material";
            materialField._data = mat;
            materialField._type = EditorComponentFieldType::MATERIAL;
            materialField._readOnly = false;
            // should override any existing entry
            _editorComponent.registerField( MOV( materialField ) );

            EditorComponentField lockLodField = {};
            lockLodField._name = "Rendered LOD Level";
            lockLodField._type = EditorComponentFieldType::PUSH_TYPE;
            lockLodField._basicTypeSize = PushConstantSize::BYTE;
            lockLodField._basicType = PushConstantType::UINT;
            lockLodField._data = &_lodLevels[to_base( RenderStage::DISPLAY )];
            lockLodField._readOnly = true;
            lockLodField._serialise = false;
            _editorComponent.registerField( MOV( lockLodField ) );

            EditorComponentField lockLodLevelField = {};
            lockLodLevelField._name = "Lock LoD Level";
            lockLodLevelField._type = EditorComponentFieldType::PUSH_TYPE;
            lockLodLevelField._range = { 0.0f, to_F32( MAX_LOD_LEVEL ) };
            lockLodLevelField._basicType = PushConstantType::UINT;
            lockLodLevelField._basicTypeSize = PushConstantSize::BYTE;
            lockLodLevelField._data = &_lodLockLevels[to_base( RenderStage::DISPLAY )].second;
            lockLodLevelField._readOnly = false;
            _editorComponent.registerField( MOV( lockLodLevelField ) );

            EditorComponentField renderLodField = {};
            renderLodField._name = "Lock LoD";
            renderLodField._type = EditorComponentFieldType::PUSH_TYPE;
            renderLodField._basicType = PushConstantType::BOOL;
            renderLodField._data = &_lodLockLevels[to_base( RenderStage::DISPLAY )].first;
            renderLodField._readOnly = false;
            _editorComponent.registerField( MOV( renderLodField ) );

            mat->properties().isStatic( _parentSGN->usageContext() == NodeUsageContext::NODE_STATIC );
            isInstanced( RequiresInstancedIndirection( isInstanced(), mat->properties().isInstanced(), _parentSGN->instanceCount() ) );
            mat->properties().isInstanced( isInstanced() );
            SetInstanceBufferDefine( *mat, _instanceShaderBuffer != nullptr );
        }
    }

    void RenderingComponent::onNodeReplaced()
    {
        instantiateMaterial( _parentSGN->getNode().getMaterialTemplate() );
        onRenderOptionChanged( RenderOptions::RECEIVE_SHADOWS, renderOptionEnabled( RenderOptions::RECEIVE_SHADOWS ) );
        _drawCommands.reset();
        clearDrawPackages();
    }

    void RenderingComponent::setMinRenderRange( const F32 minRange )
    {
        const F32 newMin = std::max( minRange, 0.f );
        if ( _renderRange.min != newMin )
        {
            _renderRange.min = newMin;
            invalidateShadows();
        }
    }

    void RenderingComponent::setMaxRenderRange( const F32 maxRange )
    {
        const F32 newMax = std::min( maxRange, 1.0f * g_renderRangeLimit );
        if ( _renderRange.max != newMax )
        {
            _renderRange.max = newMax;
            invalidateShadows();
        }
    }

    void RenderingComponent::lockLoD( const U8 level )
    {
        for ( U8 s = 0u; s < to_U8( RenderStage::COUNT ); ++s )
        {
            lockLoD( static_cast<RenderStage>( s ), level );
        }
    }

    void RenderingComponent::unlockLoD()
    {
        for ( U8 s = 0u; s < to_U8( RenderStage::COUNT ); ++s )
        {
            unlockLoD( static_cast<RenderStage>( s ) );
        }
    }

    void RenderingComponent::lockLoD( const RenderStage stage, const U8 level )
    {
        setLoDLock( stage, { true, level } );
    }

    void RenderingComponent::unlockLoD( const RenderStage stage )
    {
        setLoDLock( stage, { false, U8_ZERO } );
    }

    void RenderingComponent::setLoDLock( const RenderStage stage, const std::pair<bool, U8> lock )
    {
        std::pair<bool, U8>& current = _lodLockLevels[to_base( stage )];
        if ( current == lock )
        {
            return;
        }

        current = lock;
        if ( stage == RenderStage::SHADOW )
        {
            invalidateShadows();
        }
    }

    void RenderingComponent::clearDrawPackages( const RenderStage stage, const RenderPassType pass )
    {
        _renderPackages.forEach( [stage, pass]( const RenderStagePass stagePass, RenderPackage& package )
        {
            if ( stagePass._stage == stage && stagePass._passType == pass )
            {
                Clear( package );
            }
        });
    }

    void RenderingComponent::updateReflectRefractDescriptors(const bool reflectState, const bool refractState )
    {
        if ( _updateReflection == reflectState && _updateRefraction == refractState )
        {
            return;
        }

        LockGuard<SharedMutex> w_lock( _renderPackagesLock );
        _updateReflection = reflectState;
        _updateRefraction = refractState;
    }

    void RenderingComponent::clearDrawPackages()
    {
        _renderPackages.forEach( []( [[maybe_unused]] const RenderStagePass stagePass, RenderPackage& package )
        {
            Clear( package );
        });
    }

    bool RenderingComponent::canDraw( const RenderStagePass& renderStagePass )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );
        PROFILE_TAG( "Node", (_parentSGN->name().c_str()) );

        if (renderStagePass._stage == RenderStage::SHADOW &&
            !IsShadowCaster(_nodeType, renderOptionEnabled(RenderOptions::CAST_SHADOWS)))
        {
            return false;
        }

        bool shaderJustFinishedLoading = false;
        bool materialReady = true;
        if ( _materialInstance != INVALID_HANDLE<Material> )
        {
            materialReady = Get(_materialInstance)->canDraw( renderStagePass, shaderJustFinishedLoading );
        }

        if ( materialReady )
        {
            if ( shaderJustFinishedLoading )
            {
                _parentSGN->SendEvent(
                {
                    ._type = ECS::CustomEvent::Type::NewShaderReady,
                    ._sourceCmp = this
                });
            }

            return renderOptionEnabled( RenderOptions::IS_VISIBLE );
        }

        return false;
    }

    bool RenderingComponent::shaderPending( const RenderStagePass& renderStagePass ) const
    {
        return _materialInstance != INVALID_HANDLE<Material> && Get(_materialInstance)->shaderPending( renderStagePass );
    }

    void RenderingComponent::onParentUsageChanged( const NodeUsageContext context ) const
    {
        if ( _materialInstance != INVALID_HANDLE<Material> )
        {
            Get(_materialInstance)->properties().isStatic( context == NodeUsageContext::NODE_STATIC );
        }
    }

    void RenderingComponent::rebuildMaterial()
    {
        if ( _materialInstance != INVALID_HANDLE<Material> )
        {
            Get(_materialInstance)->rebuild();
            rebuildDrawCommands( true );
        }

        ForEachChildRenderable( *_parentSGN, []( RenderingComponent& child ) { child.rebuildMaterial(); } );
    }

    void RenderingComponent::setIndexBufferElementOffset(const size_t indexOffset) noexcept
    {
        _indexBufferOffsetCount.store( indexOffset, std::memory_order_relaxed );
    }

    void RenderingComponent::setLoDIndexOffset( const U8 lodIndex, size_t indexOffset, size_t indexCount ) noexcept
    {
        if ( lodIndex < _lodIndexOffsets.size() )
        {
            _lodIndexOffsets[lodIndex] = { indexOffset, indexCount };
        }
    }

    bool RenderingComponent::hasDrawCommands() const noexcept
    {
        return !_drawCommands.commands().empty();
    }

    FColour3 RenderingComponent::getEmissive() const
    {
        if ( _emissiveOverride )
        {
            return *_emissiveOverride;
        }
        return _materialInstance != INVALID_HANDLE<Material> ? Get( _materialInstance )->properties().emissive() : VECTOR3_ZERO;
    }

    void RenderingComponent::setEmissiveOverride( const FColour3& colour ) noexcept
    {
        _emissiveOverride = colour;
    }

    void RenderingComponent::getMaterialData( NodeMaterialData& dataOut ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( _materialInstance != INVALID_HANDLE<Material> )
        {
            Get(_materialInstance)->getData( SceneEnvironmentProbePool::SampleLayer( _reflectionProbePosition ), dataOut );
            if ( _emissiveOverride )
            {
                dataOut._emissiveAndParallax.set( *_emissiveOverride, dataOut._emissiveAndParallax.w );
            }
        }
    }

    /// Called after the current node was rendered
    void RenderingComponent::postRender( const SceneRenderState& sceneRenderState, const RenderStagePass& renderStagePass, GFX::CommandBuffer& bufferInOut )
    {
        if ( renderStagePass._stage != RenderStage::DISPLAY ||
             renderStagePass._passType != RenderPassType::MAIN_PASS )
        {
            return;
        }

        if ( renderOptionEnabled( RenderOptions::RENDER_AXIS ) ||
             (sceneRenderState.isEnabledOption( SceneRenderState::RenderOptions::SELECTION_GIZMO ) && _parentSGN->hasFlag( SceneGraphNode::Flags::SELECTED )) ||
             sceneRenderState.isEnabledOption( SceneRenderState::RenderOptions::ALL_GIZMOS ) )
        {
            drawDebugAxis();
        }

        if ( renderOptionEnabled( RenderOptions::RENDER_SKELETON ) ||
             sceneRenderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_SKELETONS ) )
        {
            drawSkeleton();
        }

        if ( renderOptionEnabled( RenderOptions::RENDER_SELECTION ) )
        {
            drawSelectionGizmo();
        }


        // Imported model hierarchies put transform-only nodes between a mesh and its submeshes: pass over them to the nearest ancestor that renders
        SceneGraphNode* ancestor = ClaimPostRenderAncestor( _parentSGN->parent(),
                                                            GFXDevice::FrameCount(),
                                                            []( const SceneGraphNode& node ) { return node.parent(); },
                                                            []( SceneGraphNode& node ) -> U64& { return Attorney::SceneGraphNodeComponent::postRenderFrame( &node ); },
                                                            []( const SceneGraphNode& node ) { return node.HasComponents( ComponentType::RENDERING ); } );
        if ( ancestor != nullptr )
        {
            ancestor->get<RenderingComponent>()->postRender( sceneRenderState, renderStagePass, bufferInOut );
        }
    }

    U8 RenderingComponent::getLoDLevel( const RenderStage renderStage ) const noexcept
    {
        const auto& [_, level] = _lodLockLevels[to_base( renderStage )];
        return CLAMPED( level, U8_ZERO, MAX_LOD_LEVEL );
    }

    U8 RenderingComponent::getLoDLevel( const F32 distSQtoCenter, const RenderStage renderStage, const vec4<U16> lodThresholds )
    {
        return getLoDLevelInternal( distSQtoCenter, renderStage, lodThresholds );
    }

    U8 RenderingComponent::getLoDLevelInternal( const F32 distSQtoCenter, const RenderStage renderStage, const vec4<U16> lodThresholds )
    {
        const auto& [state, level] = _lodLockLevels[to_base( renderStage )];

        if ( state )
        {
            return CLAMPED( level, U8_ZERO, MAX_LOD_LEVEL );
        }

        const F32 distSQtoCenterClamped = std::max( distSQtoCenter, EPSILON_F32 );
        for ( U8 i = 0u; i < MAX_LOD_LEVEL; ++i )
        {
            if ( distSQtoCenterClamped <= to_F32( SQUARED( lodThresholds[i] ) ) )
            {
                return i;
            }
        }

        return MAX_LOD_LEVEL;
    }

    U8 RenderingComponent::DrawnLoDLevel( const std::span<const std::pair<size_t, size_t>> lodIndexOffsets, const U8 lodLevel ) noexcept
    {
        if ( lodIndexOffsets.empty() )
        {
            return 0u;
        }

        const U8 clampedLevel = std::min( lodLevel, to_U8( lodIndexOffsets.size() - 1u ) );
        for ( U8 i = 0u; i < clampedLevel; ++i )
        {
            if ( lodIndexOffsets[i] == lodIndexOffsets[clampedLevel] )
            {
                return i;
            }
        }

        return clampedLevel;
    }

    bool RenderingComponent::CountingDisplayLoDs() noexcept
    {
        return g_countDisplayLoDs.load( std::memory_order_relaxed );
    }

    void RenderingComponent::countDisplayLoD( const U32 displayView ) noexcept
    {
        if ( _lodCountedView.exchange( displayView, std::memory_order_relaxed ) == displayView )
        {
            return;
        }

        const U8 drawnLevel = _displayLoDLevel.load( std::memory_order_relaxed );
        g_displayLoDNodes[drawnLevel].fetch_add( 1u, std::memory_order_relaxed );
        if ( _lodCounterGroup < MAX_LOD_COUNTER_GROUPS )
        {
            g_displayLoDGroupNodes[_lodCounterGroup][drawnLevel].fetch_add( 1u, std::memory_order_relaxed );
        }
    }

    U32 RenderingComponent::NextDisplayLoDView() noexcept
    {
        // Zero is the id a node starts with, so it is never handed out.
        U32 view = g_displayLoDView.fetch_add( 1u, std::memory_order_relaxed ) + 1u;
        while ( view == 0u )
        {
            view = g_displayLoDView.fetch_add( 1u, std::memory_order_relaxed ) + 1u;
        }
        return view;
    }

    void RenderingComponent::CountDisplayLoDs( const bool state ) noexcept
    {
        g_countDisplayLoDs.store( state, std::memory_order_relaxed );
    }

    RenderingComponent::DisplayLoDCounts RenderingComponent::ConsumeDisplayLoDCounts() noexcept
    {
        DisplayLoDCounts counts{};
        for ( U8 i = 0u; i < MAX_LOD_LEVEL; ++i )
        {
            counts._nodes[i] = g_displayLoDNodes[i].exchange( 0u, std::memory_order_relaxed );
            for ( U8 group = 0u; group < MAX_LOD_COUNTER_GROUPS; ++group )
            {
                counts._groups[group][i] = g_displayLoDGroupNodes[group][i].exchange( 0u, std::memory_order_relaxed );
            }
        }
        return counts;
    }

    U8 RenderingComponent::RegisterLoDCounterGroup( const std::string_view name )
    {
        LockGuard<Mutex> lock( g_lodCounterGroupLock );
        const U8 groupCount = g_lodCounterGroupCount.load( std::memory_order_relaxed );
        for ( U8 group = 0u; group < groupCount; ++group )
        {
            if ( g_lodCounterGroupNames[group] == name )
            {
                return group;
            }
        }
        if ( groupCount == MAX_LOD_COUNTER_GROUPS )
        {
            return NO_LOD_COUNTER_GROUP;
        }
        g_lodCounterGroupNames[groupCount] = string( name );
        g_lodCounterGroupCount.store( groupCount + 1u, std::memory_order_release );
        return groupCount;
    }

    U8 RenderingComponent::LoDCounterGroupCount() noexcept
    {
        return g_lodCounterGroupCount.load( std::memory_order_acquire );
    }

    std::string_view RenderingComponent::LoDCounterGroupName( const U8 group ) noexcept
    {
        return group < LoDCounterGroupCount() ? std::string_view( g_lodCounterGroupNames[group] ) : std::string_view{};
    }

    U32 RenderingComponent::RenderPackageCount() noexcept
    {
        return g_renderPackageCount.load( std::memory_order_relaxed );
    }

    size_t RenderingComponent::RenderPackageBytes() noexcept
    {
        return sizeof( RenderPackage );
    }

    void RenderingComponent::setInstanceShaderBuffer( ShaderBuffer* buffer, const U32 dataIndex ) noexcept
    {
        _instanceShaderBuffer = buffer;
        _indirectionData.setInstanceDataOffset( buffer != nullptr ? dataIndex : 0u );
        if ( _materialInstance != INVALID_HANDLE<Material> )
        {
            SetInstanceBufferDefine( *Get( _materialInstance ), buffer != nullptr );
        }
    }

    void RenderingComponent::ConfigureOITBlendStates( RTBlendStates& states )
    {
        BlendingSettings& accumulation = states._settings[to_base( GFXDevice::ScreenTargets::ACCUMULATION )];
        accumulation.enabled( true );
        accumulation.blendSrc( BlendProperty::ONE );
        accumulation.blendDest( BlendProperty::ONE );
        accumulation.blendOp( BlendOperation::ADD );

        BlendingSettings& normalsRevealage = states._settings[to_base( GFXDevice::ScreenTargets::NORMALS )];
        normalsRevealage.enabled( true );
        normalsRevealage.blendSrc( BlendProperty::ONE );
        normalsRevealage.blendDest( BlendProperty::ONE );
        normalsRevealage.blendOp( BlendOperation::ADD );
        // RGB sums coverage-weighted normals; alpha retains the product of uncovered fractions.
        normalsRevealage.blendSrcAlpha( BlendProperty::ZERO );
        normalsRevealage.blendDestAlpha( BlendProperty::INV_SRC_ALPHA );
        normalsRevealage.blendOpAlpha( BlendOperation::ADD );

        BlendingSettings& modulate = states._settings[to_base( GFXDevice::ScreenTargets::MODULATE )];
        modulate.enabled( true );
        modulate.blendSrc( BlendProperty::ZERO );
        modulate.blendDest( BlendProperty::INV_SRC_COLOR );
        modulate.blendOp( BlendOperation::ADD );
        modulate.blendSrcAlpha( BlendProperty::ZERO );
        modulate.blendDestAlpha( BlendProperty::ONE );
        modulate.blendOpAlpha( BlendOperation::ADD );
    }

    bool RenderingComponent::prepareDrawPackage( const CameraSnapshot& cameraSnapshot,
                                                 const SceneRenderState& sceneRenderState,
                                                 const RenderStagePass& renderStagePass,
                                                 GFX::MemoryBarrierCommand& postDrawMemCmd,
                                                 const bool refreshData )
    {
        const Memory::ScopedAllocationTag allocationTag{ Memory::AllocationPhase::DRAW_PACKAGES };
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        bool hasCommands = false;
        bool needsNewShader = false;
        U8 lodLevel = 0u;
        ResourcePtr<Material> material = nullptr;

        if ( refreshData )
        {
            const bool drawGeometry = renderOptionEnabled( RenderOptions::RENDER_GEOMETRY ) &&
                                      sceneRenderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_GEOMETRY );
            const bool drawWireframe = renderOptionEnabled( RenderOptions::RENDER_WIREFRAME ) &&
                                       sceneRenderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_WIREFRAME );
            _drawCommands.setRenderOptions( drawGeometry, drawWireframe );
            hasCommands = _drawCommands.buildOnce( [this]( GenericDrawCommandContainer& commandsOut )
            {
                _parentSGN->getNode().buildDrawCommands( _parentSGN, commandsOut );
                for ( const GenericDrawCommand& cmd : commandsOut )
                {
                    isInstanced( RequiresInstancedIndirection( isInstanced(), false, cmd._cmd.instanceCount ) );
                }

                // Before other passes can see the commands
                if ( isInstanced() && _materialInstance != INVALID_HANDLE<Material> )
                {
                    ResourcePtr<Material> materialInstance = Get( _materialInstance );
                    if ( materialInstance != nullptr )
                    {
                        materialInstance->properties().isInstanced( true );
                    }
                }
            } );

            if ( hasCommands && _materialInstance != INVALID_HANDLE<Material> )
            {
                material = Get( _materialInstance );
                if ( material == nullptr )
                {
                    return false;
                }

                needsNewShader = material->properties().needsNewShader();
            }

            if ( needsNewShader )
            {
                return false;
            }

            if ( hasCommands )
            {
                const BoundsComponent* bComp = _parentSGN->get<BoundsComponent>();
                const float3& cameraEye = renderStagePass._stage == RenderStage::NODE_PREVIEW
                                              ? cameraSnapshot._eye
                                              : sceneRenderState.parentScene().displayCamera()->snapshot()._eye;
                const SceneNodeRenderState& renderState = _parentSGN->getNode<>().renderState();
                // An attached node is held in front of the camera, and its bounds are in view space
                if ( _viewAttachment.attached() || (renderState.lod0OnCollision() && bComp->getBoundingBox().containsPoint( cameraEye )) )
                {
                    lodLevel = 0u;
                }
                else
                {
                    const BoundingBox& aabb = bComp->getBoundingBox();
                    const float3 LoDtarget = renderState.useBoundsCenterForLoD() ? aabb.getCenter() : aabb.nearestPoint( cameraEye );
                    const F32 distanceSQToCenter = LoDtarget.distanceSquared( cameraEye );
                    lodLevel = getLoDLevelInternal( distanceSQToCenter, renderStagePass._stage, sceneRenderState.lodThresholds( renderStagePass._stage ) );
                }
            }
        }
        else
        {
            hasCommands = hasDrawCommands();
            if ( hasCommands && _materialInstance != INVALID_HANDLE<Material> )
            {
                material = Get( _materialInstance );
                needsNewShader = material != nullptr && material->properties().needsNewShader();
            }
        }

        if ( hasCommands && !needsNewShader )
        {
            RenderPackage& pkg = getDrawPackage( renderStagePass );
            if ( refreshData )
            {
                pkg.lodLevel( lodLevel );
                if ( renderStagePass._stage == RenderStage::DISPLAY || renderStagePass._stage == RenderStage::NODE_PREVIEW )
                {
                    const U8 drawnLevel = DrawnLoDLevel( _lodIndexOffsets, lodLevel );
                    _lodLevels[to_base( renderStagePass._stage )] = drawnLevel;
                    if ( renderStagePass._stage == RenderStage::DISPLAY )
                    {
                        _displayLoDLevel.store( drawnLevel, std::memory_order_relaxed );
                    }
                }
            }

            if ( pkg.pipelineCmd()._pipeline != nullptr &&
                 renderStagePass._stage == RenderStage::DISPLAY &&
                 _materialInstance != INVALID_HANDLE<Material> )
            {
                if ( material == nullptr )
                {
                    material = Get( _materialInstance );
                }
                // Selecting or clearing a material debug view switches display colour passes between the main and debug programs
                if ( material != nullptr )
                {
                    const Handle<ShaderProgram> drawProgram = material->drawProgramHandle( renderStagePass );
                    if ( drawProgram != INVALID_HANDLE<ShaderProgram> && drawProgram != pkg.pipelineCmd()._pipeline->descriptor()._shaderProgramHandle )
                    {
                        pkg.pipelineCmd()._pipeline = nullptr;
                    }
                }
            }

            if ( pkg.pipelineCmd()._pipeline == nullptr )
            {
                // New packages will not have any reflect/refract data
                {
                    LockGuard<SharedMutex> w_lock( _renderPackagesLock );
                    _updateReflection = _updateRefraction = true;
                }

                SetNodeIndirectionIndex( pkg, RequiresUniformIndirection( isInstanced(), _instanceShaderBuffer != nullptr ),
                                        _indirectionBufferEntry );
                PipelineDescriptor pipelineDescriptor = {};

                if ( _materialInstance != INVALID_HANDLE<Material> )
                {
                    if ( material == nullptr )
                    {
                        material = Get( _materialInstance );
                    }
                    if ( material == nullptr )
                    {
                        return false;
                    }

                    pipelineDescriptor._stateBlock = material->getOrCreateRenderStateBlock( renderStagePass );
                    pipelineDescriptor._shaderProgramHandle = material->getProgramHandle( renderStagePass );
                    if ( pipelineDescriptor._shaderProgramHandle == INVALID_HANDLE<ShaderProgram> )
                    {
                        return false;
                    }
                    const ShaderProgram* const program = Get( pipelineDescriptor._shaderProgramHandle );
                    if ( program == nullptr )
                    {
                        Console::errorfn( LOCALE_STR( "MATERIAL_SHADER_RESOURCE_MISSING" ), material->resourceName().c_str() );
                        return false;
                    }
                    pipelineDescriptor._primitiveTopology = material->topology();
                    pipelineDescriptor._vertexFormat = material->shaderAttributes();
                    pipelineDescriptor._alphaToCoverage = material->usesAlphaToCoverage( renderStagePass );
                    pkg.descriptorSetCmd()._usage = DescriptorSetUsage::PER_DRAW;
                }
                else
                {
                    pipelineDescriptor._stateBlock = {};
                    pipelineDescriptor._shaderProgramHandle = _gfxContext.imShaders()->imWorldShader();
                    pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
                }
                if ( renderStagePass._passType == RenderPassType::TRANSPARENCY_PASS )
                {
                    BlendingSettings& state0 = pipelineDescriptor._blendStates._settings[to_U8( GFXDevice::ScreenTargets::ALBEDO )];
                    state0.enabled( true );
                    state0.blendSrc( BlendProperty::SRC_ALPHA );
                    state0.blendDest( BlendProperty::INV_SRC_ALPHA );
                    state0.blendOp( BlendOperation::ADD );
                }
                else if ( renderStagePass._passType == RenderPassType::OIT_PASS )
                {
                    ConfigureOITBlendStates( pipelineDescriptor._blendStates );
                    RenderPassExecutor::ConfigureOITCoverageMark( pipelineDescriptor._stateBlock );
                }

                pipelineDescriptor._stateBlock._primitiveRestartEnabled = primitiveRestartRequired();
                pkg.pipelineCmd()._pipeline = _gfxContext.newPipeline( pipelineDescriptor );
            }

            if ( _materialInstance != INVALID_HANDLE<Material> )
            {
                if ( material == nullptr )
                {
                    material = Get( _materialInstance );
                }
                if ( material == nullptr )
                {
                    return false;
                }

                const ShaderProgram* program = Get( pkg.pipelineCmd()._pipeline->descriptor()._shaderProgramHandle );
                if ( program == nullptr )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_ECS_MATERIAL_BINDING_PREPARATION_FAILED_PACKAGE_SHADER" ) );
                    return false;
                }
                if ( !material->refreshResourceBindings( renderStagePass, program->descriptor(), pkg.descriptorSetCmd()._resources ) )
                {
                    return false;
                }
            }

            if ( !IsDepthPass( renderStagePass ) && ( _updateReflection || _updateRefraction ) )
            {
                SharedLock<SharedMutex> r_lock( _renderPackagesLock );
                const auto updateBinding = [](DescriptorSet& targetSet, const PerDrawSlot slot, DescriptorSetBindingData& data )
                {
                    for ( U8 i = 0u; i < targetSet._bindingCount; ++i )
                    {
                        DescriptorSetBinding& bindingEntry = targetSet._bindings[i];

                        if ( bindingEntry._slot == to_base( slot ) )
                        {
                            bindingEntry._data = data;
                            return;
                        }
                    }
                    AddBinding(targetSet, slot, ShaderStageVisibility::FRAGMENT )._data = data;
                };

                if ( _updateReflection )
                {
                    DescriptorSetBindingData data{};
                    if ( _reflectionPlanar.first != INVALID_HANDLE<Texture> && renderStagePass._stage != RenderStage::REFLECTION)
                    {
                        //ToDo: Find a way to render reflected items that also have reflections -Ionut
                        Set( data, _reflectionPlanar.first, _reflectionPlanar.second);
                    }
                    else if ( _reflectionCube.first != INVALID_HANDLE<Texture> && renderStagePass._stage != RenderStage::REFLECTION)
                    {
                        Set(data, _reflectionCube.first, _reflectionCube.second);
                    }
                    else
                    {
                        Set(data, Texture::DefaultTexture2D(), Texture::DefaultSampler());
                    }
                    updateBinding( pkg.descriptorSetCmd()._set, PerDrawSlot::TEX_10, data );
                }
                if ( _updateRefraction )
                {
                    DescriptorSetBindingData data{};
                    if ( _refractionPlanar.first != INVALID_HANDLE<Texture> && renderStagePass._stage != RenderStage::REFRACTION )
                    {
                        //ToDo: Find a way to render refracted items that also have refractions -Ionut
                        Set( data, _refractionPlanar.first, _refractionPlanar.second );
                    }
                    else if ( _refractionCube.first != INVALID_HANDLE<Texture> && renderStagePass._stage != RenderStage::REFRACTION)
                    {
                        Set(data, _refractionCube.first, _refractionCube.second);
                    }
                    else
                    {
                        Set( data, Texture::DefaultTexture2D(), Texture::DefaultSampler() );
                    }
                    updateBinding( pkg.descriptorSetCmd()._set, PerDrawSlot::TEX_11, data );
                }

            }
            Attorney::SceneGraphNodeComponent::prepareRender( _parentSGN, *this, pkg, postDrawMemCmd, cameraSnapshot, renderStagePass, refreshData );

            if ( _instanceShaderBuffer != nullptr )
            {
                if ( !DIVIDE_ASSERT( !_parentSGN->HasComponents( ComponentType::ANIMATION ),
                                     "Instance and animation buffers cannot share the PER_DRAW SSBO_0 slot" ) )
                {
                    return false;
                }

                DescriptorSet& set = pkg.descriptorSetCmd()._set;
                DescriptorSetBinding* instanceBinding = nullptr;
                for ( U8 i = 0u; i < set._bindingCount; ++i )
                {
                    if ( set._bindings[i]._slot == to_base( PerDrawSlot::SSBO_0 ) )
                    {
                        instanceBinding = &set._bindings[i];
                        break;
                    }
                }
                if ( instanceBinding == nullptr )
                {
                    instanceBinding = &AddBinding( set, PerDrawSlot::SSBO_0, ShaderStageVisibility::VERTEX );
                }
                Set( instanceBinding->_data, _instanceShaderBuffer );
            }
        }

        return hasCommands && !needsNewShader;
    }

    RenderPackage& RenderingComponent::prepareDependency( const CameraSnapshot& cameraSnapshot,
                                                          const RenderStagePass& renderStagePass,
                                                          GFX::MemoryBarrierCommand& postDrawMemCmd )
    {
        RenderPackage& pkg = getDrawPackage( renderStagePass );
        Attorney::SceneGraphNodeComponent::prepareRender( _parentSGN, *this, pkg, postDrawMemCmd, cameraSnapshot, renderStagePass, true );
        return pkg;
    }

    void RenderingComponent::retrieveDrawCommands( const RenderStagePass& stagePass, const U32 cmdOffset, DrawCommandContainer& cmdsInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        RenderPackage& pkg = getDrawPackage( stagePass );
        if (stagePass._passType != RenderPassType::MAIN_PASS)
        {
            RenderStagePass preparedPass = stagePass;
            preparedPass._passType = RenderPassType::MAIN_PASS;
            const RenderPackage& preparedPackage = getDrawPackage( preparedPass );
            pkg.drawCommandsOverride( preparedPackage.drawCommandsOverride() );
            pkg.lodLevel( preparedPackage.lodLevel() );
        }
        const bool uniformIndirection = RequiresUniformIndirection( isInstanced(), _instanceShaderBuffer != nullptr );
        SetNodeIndirectionIndex( pkg, uniformIndirection, _indirectionBufferEntry );
        pkg.stagePassBaseIndex( BaseIndex( stagePass ) );

        pkg.drawCmdOffset( cmdOffset + to_U32( cmdsInOut.size() ) );

        const auto& [offset, count] = _lodIndexOffsets[std::min( pkg.lodLevel(), to_U8( _lodIndexOffsets.size() - 1 ) )];
        const bool autoIndex = offset != 0u || count != 0u;

        const GenericDrawCommandContainer* const commandsOverride = pkg.drawCommandsOverride();
        const std::span<const GenericDrawCommand> commands = commandsOverride != nullptr
                                                                 ? std::span<const GenericDrawCommand>{ commandsOverride->data(), commandsOverride->size() }
                                                                 : _drawCommands.commands();
        for ( const GenericDrawCommand& gCmd : commands )
        {
            IndirectIndexedDrawCommand& iCmd = cmdsInOut.emplace_back(gCmd._cmd);

            iCmd.baseInstance = IndirectionBaseInstance( uniformIndirection, _indirectionBufferEntry );

            if ( autoIndex )
            {
                iCmd.firstIndex = to_U32( offset );
                iCmd.indexCount = to_U32( count );
            }

            iCmd.firstIndex += to_U32( _indexBufferOffsetCount.load( std::memory_order_relaxed ) );

        }
    }

    void RenderingComponent::getCommandBuffer( RenderPackage* const pkg, UniformDataSnapshots& uniformSnapshots, GFX::CommandBuffer& bufferInOut, const Pipeline* const pipelineOverride )
    {
        const Memory::ScopedAllocationTag allocationTag{ Memory::AllocationPhase::DRAW_COMMANDS };
        bufferInOut.add( GetCommandBuffer( *pkg ) );
        GFX::BindPipelineCommand* pipelineCmd = bufferInOut.add( pkg->pipelineCmd() );
        if ( pipelineOverride != nullptr )
        {
            pipelineCmd->_pipeline = pipelineOverride;
        }
        bufferInOut.add( pkg->descriptorSetCmd() );

        bufferInOut.add( RecordPushConstants( *pkg, uniformSnapshots, GFXDevice::FrameCount() ) );

        GFX::DrawCommand* drawCmd = bufferInOut.add<GFX::DrawCommand>();

        if ( pkg->drawCommandsOverride() != nullptr )
        {
            drawCmd->_drawCommands = *pkg->drawCommandsOverride();
        }
        else
        {
            _drawCommands.copyTo( drawCmd->_drawCommands );
        }

        U32 startOffset = pkg->drawCmdOffset();
        for ( GenericDrawCommand& gCmd : drawCmd->_drawCommands)
        {
            gCmd._commandOffset = startOffset++;
        }
    }

    RenderPackage& RenderingComponent::getDrawPackage( const RenderStagePass& renderStagePass )
    {
        bool created = false;
        RenderPackage& package = _renderPackages.getOrCreate( renderStagePass, &created );
        if ( created )
        {
            g_renderPackageCount.fetch_add( 1u, std::memory_order_relaxed );
        }
        return package;
    }

    void RenderingComponent::setReflectionCallback( const RenderCallback& cbk )
    {
        _reflectionCallback = cbk;
        updateViewUse();
    }

    void RenderingComponent::setRefractionCallback( const RenderCallback& cbk )
    {
        _refractionCallback = cbk;
        updateViewUse();
    }

    bool RenderingComponent::updateReflection( const ReflectorType reflectorType,
                                               const U16 reflectionIndex,
                                               const bool inBudget,
                                               Camera* camera,
                                               GFX::CommandBuffer& bufferInOut,
                                               GFX::MemoryBarrierCommand& memCmdInOut )
    {
        const bool mirror = reflectorType == ReflectorType::PLANAR && isMirror();
        RenderTargetID reflectRTID = INVALID_RENDER_TARGET_ID;
        if ( inBudget )
        {
            reflectRTID = reflectorType == ReflectorType::PLANAR
                              ? RenderTargetNames::REFLECT::PLANAR[reflectionIndex]
                              : RenderTargetNames::REFLECT::CUBE[reflectionIndex];
        }

        if ( reflectRTID != INVALID_RENDER_TARGET_ID &&
             _materialInstance != INVALID_HANDLE<Material> &&
             (_reflectionCallback || mirror) )
        {
            const RenderTargetID oitRTID( reflectorType == ReflectorType::PLANAR
                                                             ? RenderTargetNames::REFLECT::PLANAR_OIT[reflectionIndex]
                                                             : INVALID_RENDER_TARGET_ID );

            const U16 stageIndex = reflectorType == ReflectorType::CUBE
                                       ? to_U16( GetNodeReflectionCubeIndexOffset() + reflectionIndex )
                                       : reflectionIndex;
            RenderCbkParams params
            {
                _gfxContext,
                _parentSGN,
                reflectRTID,
                oitRTID,
                RenderTargetNames::REFLECT::UTILS.HI_Z,
                reflectorType,
                RefractorType::COUNT,
                stageIndex,
                camera
            };

            const bool rendered = _reflectionCallback ? _reflectionCallback( params, bufferInOut, memCmdInOut )
                                                      : renderPlanarReflection( params, bufferInOut, memCmdInOut );
            if ( rendered )
            {
                const RTAttachment* targetAtt = _gfxContext.renderTargetPool().getRenderTarget(reflectRTID)->getAttachment(RTAttachmentType::COLOUR);
                if ( !_reflectionCallback && Get( _materialInstance )->properties().roughReflections() )
                {
                    // Null for a few frames: the sharp image stands in
                    const RTAttachment* filteredAtt = _gfxContext.getRenderer().planarReflectionFilter().filteredAttachment( reflectionIndex );
                    targetAtt = filteredAtt != nullptr ? filteredAtt : targetAtt;
                }

                LockGuard<SharedMutex> w_lock( _renderPackagesLock );
                if (reflectorType == ReflectorType::PLANAR)
                {
                    _reflectionPlanar = { targetAtt->texture(), targetAtt->_descriptor._sampler };
                    _reflectionCube = { INVALID_HANDLE<Texture>, {} };
                }
                else
                {
                    _reflectionCube = { targetAtt->texture(), targetAtt->_descriptor._sampler };
                    _reflectionPlanar = { INVALID_HANDLE<Texture>, {} };
                }

                _materialUpdateMask |= to_base(MaterialUpdateResult::NEW_REFLECTION);
                _updateReflection = true;

                // Return true so we can keep track of our budget
                return true;
            }
        }

        // Another surface may own the target by now, so a mirror falls back to the default texture. Callbacks keep theirs
        auto& previous = reflectorType == ReflectorType::PLANAR ? _reflectionPlanar : _reflectionCube;
        if ( !_reflectionCallback && previous.first != INVALID_HANDLE<Texture> )
        {
            LockGuard<SharedMutex> w_lock( _renderPackagesLock );
            previous = { INVALID_HANDLE<Texture>, {} };
            _materialUpdateMask |= to_base( MaterialUpdateResult::NEW_REFLECTION );
            _updateReflection = true;
        }

        return false;
    }

    bool RenderingComponent::renderPlanarReflection( const RenderCbkParams& params,
                                                     GFX::CommandBuffer& bufferInOut,
                                                     GFX::MemoryBarrierCommand& memCmdInOut )
    {
        // The pose drawn this frame, as RenderPassExecutor::processVisibleNodeTransform blends it
        const F32 blend = to_F32( GFXDevice::FrameInterpolationFactor() );
        const TransformValues pose = _parentSGN->get<TransformComponent>()->getInterpolatedWorldValues( blend );
        const BoundingBox& localBounds = _parentSGN->getNode().getBounds();
        const Plane<F32> mirrorPlane = PlanarReflector::FacePlane( pose._translation,
                                                                   pose._orientation,
                                                                   pose._scale,
                                                                   localBounds );

        params._camera->updateLookAt();
        if ( mirrorPlane.signedDistanceToPoint( params._camera->snapshot()._eye ) <= 0.f )
        {
            return false;
        }

        if ( _mirrorPass == nullptr )
        {
            Str<256> cameraName{};
            Util::StringFormatTo( cameraName, "PlanarReflection_{}", _parentSGN->getGUID() );
            _mirrorPass = std::make_unique<PlanarReflector>( cameraName );
        }

        const bool roughReflections = Get( _materialInstance )->properties().roughReflections();
        const PlanarReflector::Settings settings
        {
            ._sampleMargin    = roughReflections ? Config::PlanarFilter::MAX_SHIFT : 0.f,
            ._blurKernelSize  = Config::PLANAR_MIRROR_BLUR_KERNEL_SIZE,
            ._gaussianBlur    = false,
            ._filterRoughness = roughReflections
        };
        const std::array<float3, 4> faceCorners = PlanarReflector::FaceCorners( pose._translation,
                                                                                pose._orientation,
                                                                                pose._scale,
                                                                                localBounds );
        return _mirrorPass->render( params, mirrorPlane, faceCorners, settings, bufferInOut, memCmdInOut );
    }

    bool RenderingComponent::updateRefraction( const RefractorType refractorType,
                                               const U16 refractionIndex,
                                               const bool inBudget,
                                               Camera* camera,
                                               GFX::CommandBuffer& bufferInOut,
                                               GFX::MemoryBarrierCommand& memCmdInOut )
    {
        // no default refraction system!
        if ( inBudget && _materialInstance != INVALID_HANDLE<Material> && _refractionCallback )
        {
            const RenderTargetID refractRTID(refractorType == RefractorType::PLANAR
                                                             ? RenderTargetNames::REFRACT::PLANAR[refractionIndex]
                                                             : RenderTargetNames::REFRACT::CUBE[refractionIndex] );

            const RenderTargetID oitRTID(refractorType == RefractorType::PLANAR
                                                             ? RenderTargetNames::REFRACT::PLANAR_OIT[refractionIndex]
                                                             : INVALID_RENDER_TARGET_ID);

            if ( refractRTID == INVALID_RENDER_TARGET_ID )
            {
                return false;
            }

            RenderCbkParams params
            {
                _gfxContext,
                _parentSGN,
                refractRTID,
                oitRTID,
                RenderTargetNames::REFRACT::UTILS.HI_Z,
                ReflectorType::COUNT,
                refractorType,
                refractionIndex,
                camera 
            };

            if ( _refractionCallback( params, bufferInOut, memCmdInOut ) )
            {
                RTAttachment* targetAtt = _gfxContext.renderTargetPool().getRenderTarget( refractRTID )->getAttachment( RTAttachmentType::COLOUR );

                LockGuard<SharedMutex> w_lock( _renderPackagesLock );
                if (refractorType == RefractorType::PLANAR)
                {
                    _refractionPlanar = { targetAtt->texture(), targetAtt->_descriptor._sampler };
                    _refractionCube = { INVALID_HANDLE<Texture>, {} };
                }
                else
                {
                    _refractionCube = { targetAtt->texture(), targetAtt->_descriptor._sampler };
                    _refractionPlanar = { INVALID_HANDLE<Texture>, {} };
                }

                _materialUpdateMask |= to_base( MaterialUpdateResult::NEW_REFRACTION );
                _updateRefraction = true;

                // Return true so we can keep track of our budget
                return true;
            }
        }

        return false;
    }

    void RenderingComponent::setViewAttachment( const ViewAttachment& attachment, const bool recursive )
    {
        const bool wasAttached = _viewAttachment.attached();
        _viewAttachment = attachment;

        if ( wasAttached != attachment.attached() )
        {
            invalidateSceneLighting();
            if ( const TransformComponent* tComp = _parentSGN->get<TransformComponent>(); wasAttached && tComp != nullptr )
            {
                _reflectionProbePosition = tComp->getWorldPosition();
            }
        }

        if ( recursive )
        {
            ForEachChildRenderable( *_parentSGN, [&attachment]( RenderingComponent& child ) { child.setViewAttachment( attachment, true ); } );
        }
    }

    void RenderingComponent::setHiddenFromPlayer( const PlayerIndex player, const bool recursive )
    {
        _hiddenFromPlayer = player;

        if ( recursive )
        {
            ForEachChildRenderable( *_parentSGN, [player]( RenderingComponent& child ) { child.setHiddenFromPlayer( player, true ); } );
        }
    }

    void RenderingComponent::updateNearestProbes( const float3& position )
    {
        _reflectionProbePosition = position;
        const SceneEnvironmentProbePool* probePool = _context.kernel().projectManager()->getEnvProbes();
        if ( probePool != nullptr )
        {
            probePool->lockProbeList();
            EnvironmentProbeComponent* nearest = nullptr;
            F32 bestDistance = F32_MAX;
            for ( EnvironmentProbeComponent* probe : probePool->getLocked() )
            {
                if ( probe->enabled() && probe->getBounds().containsPoint( position ) )
                {
                    const F32 distance = probe->distanceSqTo( position );
                    if ( distance < bestDistance )
                    {
                        nearest      = probe;
                        bestDistance = distance;
                    }
                }
            }
            if ( nearest != nullptr )
            {
                nearest->queueRefresh();
            }
            probePool->unlockProbeList();
        }
    }

    /// Draw some kind of selection doodad. May differ if editor is running or not
    void RenderingComponent::drawSelectionGizmo()
    {
        if ( _selectionGizmoDirty )
        {
            _selectionGizmoDirty = false;

            UColour4 colour = UColour4( 64, 255, 128, 255 );
            if constexpr( Config::Build::ENABLE_EDITOR )
            {
                if ( _context.editor().inEditMode() )
                {
                    colour = UColour4( 255, 255, 255, 255 );
                }
            }
            //draw something else (at some point ...)
            BoundsComponent* bComp = _parentSGN->get<BoundsComponent>();
            DIVIDE_ASSERT( bComp != nullptr );
            _selectionGizmoDescriptor.box = bComp->getOBB();
            _selectionGizmoDescriptor.colour = colour;
        }

        _gfxContext.debugDrawOBB( _parentSGN->getGUID() + 12345, _selectionGizmoDescriptor );
    }

    void RenderingComponent::drawDebugAxis()
    {
        if ( _axisGizmoLinesDescriptor._lines.empty() )
        {
            Line temp = {};
            temp._widthStart = 10.0f;
            temp._widthEnd = 10.0f;
            temp._positionStart = VECTOR3_ZERO;

            // Red X-axis
            temp._positionEnd = WORLD_X_AXIS * 4;
            temp._colourStart = UColour4( 255, 0, 0, 255 );
            temp._colourEnd = UColour4( 255, 0, 0, 255 );
            _axisGizmoLinesDescriptor._lines.push_back( temp );

            // Green Y-axis
            temp._positionEnd = WORLD_Y_AXIS * 4;
            temp._colourStart = UColour4( 0, 255, 0, 255 );
            temp._colourEnd = UColour4( 0, 255, 0, 255 );
            _axisGizmoLinesDescriptor._lines.push_back( temp );

            // Blue Z-axis
            temp._positionEnd = WORLD_Z_AXIS * 4;
            temp._colourStart = UColour4( 0, 0, 255, 255 );
            temp._colourEnd = UColour4( 0, 0, 255, 255 );
            _axisGizmoLinesDescriptor._lines.push_back( temp );
        }

        _axisGizmoLinesDescriptor.worldMatrix = GetMat4(_parentSGN->get<TransformComponent>()->getWorldOrientation());
        _axisGizmoLinesDescriptor.worldMatrix.scale(VECTOR3_UNIT * 10.f);
        _gfxContext.debugDrawLines( _parentSGN->getGUID() + 321, _axisGizmoLinesDescriptor );
    }

    void RenderingComponent::drawSkeleton()
    {
        const SceneNode& node = _parentSGN->getNode();
        if ( node.type() != SceneNodeType::TYPE_SUBMESH )
        {
            return;
        }

        // Get the animation component of any submesh. They should be synced anyway.
        if ( _parentSGN->HasComponents( ComponentType::ANIMATION ) )
        {
            _skeletonLinesDescriptor._lines = _parentSGN->get<AnimationComponent>()->skeletonLines();
            // The skeleton sits inside its own skinned mesh, so the overlay ignores depth
            _skeletonLinesDescriptor.noDepth = true;
            _skeletonLinesDescriptor.worldMatrix.set( _parentSGN->get<TransformComponent>()->getWorldMatrix() );
            _gfxContext.debugDrawLines( _parentSGN->getGUID() + 213, _skeletonLinesDescriptor );
        }
    }

    void RenderingComponent::OnData( const ECS::CustomEvent& data )
    {
        SGNComponent::OnData( data );

        switch ( data._type )
        {
            case  ECS::CustomEvent::Type::TransformUpdated:
            {
                const TransformComponent* tComp = static_cast<TransformComponent*>(data._sourceCmp);
                DIVIDE_ASSERT( tComp != nullptr );
                // An attached node takes its probe from the eye of the view that draws it
                if ( !_viewAttachment.attached() )
                {
                    updateNearestProbes( tComp->getWorldPosition() );
                }

                _axisGizmoLinesDescriptor.worldMatrix = GetMat4( tComp->getWorldOrientation() );
                _axisGizmoLinesDescriptor.worldMatrix.setTranslation( tComp->getWorldPosition() );
            } break;
            case ECS::CustomEvent::Type::BoundsUpdated:
            {
                _selectionGizmoDirty = true;
            } break;
            default: break;
        }
    }
}
