// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/Water.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/Configuration.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/File/Headers/FileManagement.h"

#include "Managers/Headers/ProjectManager.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Scenes/Headers/Scene.h"

#include "Rendering/Camera/Headers/Camera.h"

#include "Geometry/Material/Headers/Material.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/NavigationComponent.h"

namespace Divide
{

    namespace
    {
        // how far to offset the clipping planes for reflections in order to avoid artefacts at water/geometry intersections with high wave noise factors
        constexpr F32 g_reflectionPlaneCorrectionHeight = -1.0f;
    }

    WaterPlane::WaterPlane( const ResourceDescriptor<WaterPlane>& descriptor )
        : SceneNode( descriptor,
                     GetSceneNodeType<WaterPlane>(),
                     to_base( ComponentType::TRANSFORM ) )
    {
        _fogStartEnd = { 648.f, 1300.f };
        _noiseTile = { 15.0f, 15.0f };
        _noiseFactor = { 0.1f, 0.1f };
        _refractionTint = { 0.f, 0.567f, 0.845f };
        _waterDistanceFogColour = { 0.9f, 0.9f, 1.f };
        _dimensions = { 500u, 500u, 500u };
        // The water doesn't cast shadows, doesn't need ambient occlusion and doesn't have real "depth"
        renderState().addToDrawExclusionMask( RenderStage::SHADOW );
    }

    WaterPlane::~WaterPlane()
    {
        Camera::DestroyCamera( _reflectionCam );
    }

    void WaterPlane::onEditorChange( std::string_view ) noexcept
    {
        if ( _fogStartEnd.y <= _fogStartEnd.x )
        {
            _fogStartEnd.y = _fogStartEnd.x + 0.1f;
        }
    }

    bool WaterPlane::load( PlatformContext& context )
    {
        if ( _plane != INVALID_HANDLE<Quad3D> )
        {
            return false;
        }

        setState( ResourceState::RES_LOADING );

        _reflectionCam = Camera::CreateCamera( resourceName() + "_reflectionCam", Camera::Mode::STATIC );

        const auto name = resourceName();

        ResourceDescriptor<Quad3D> waterPlane( "waterPlane_" + name );
        waterPlane.flag( true );  // No default material
        waterPlane.waitForReady( true );

        _plane = CreateResource( waterPlane );

        SamplerDescriptor defaultSampler = {};
        defaultSampler._wrapU = TextureWrap::REPEAT;
        defaultSampler._wrapV = TextureWrap::REPEAT;
        defaultSampler._wrapW = TextureWrap::REPEAT;
        defaultSampler._anisotropyLevel = 4u;

        std::atomic_uint loadTasks = 0u;

        ResourceDescriptor<Texture> waterTexture( "waterTexture_" + name );
        waterTexture.assetName( "terrain_water_NM_old.jpg" );
        waterTexture.assetLocation( Paths::g_imagesLocation );
        waterTexture.waitForReady( false );

        TextureDescriptor& texDescriptor = waterTexture._propertyDescriptor;
        texDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
        texDescriptor._textureOptions._alphaChannelTransparency = false;

        Handle<Texture> waterNM = CreateResource( waterTexture, loadTasks );

        ResourceDescriptor<Material> waterMaterial( "waterMaterial_" + name );
        Handle<Material> waterMatHandle = CreateResource( waterMaterial );
        ResourcePtr<Material> waterMat = Get(waterMatHandle);

        waterMat->updatePriorirty( Material::UpdatePriority::Medium );
        waterMat->properties().shadingMode( ShadingMode::PBR_MR );
        waterMat->properties().bumpMethod( BumpMethod::NORMAL );
        waterMat->properties().isStatic( true );
        waterMat->properties().reflectorType( ReflectorType::PLANAR );
        waterMat->properties().refractorType( RefractorType::PLANAR );
        waterMat->addShaderDefine( "ENABLE_TBN" );

        WAIT_FOR_CONDITION( loadTasks.load() == 0u );

        waterMat->setTexture( TextureSlot::NORMALMAP, waterNM, defaultSampler, TextureOperation::REPLACE );
        waterMat->computeShaderCBK( []( [[maybe_unused]] Material* material, const RenderStagePass stagePass )
        {
            ShaderModuleDescriptor vertModule = {};
            vertModule._moduleType = ShaderType::VERTEX;
            vertModule._sourceFile = "water.glsl";

            ShaderModuleDescriptor fragModule = {};
            fragModule._moduleType = ShaderType::FRAGMENT;
            fragModule._sourceFile = "water.glsl";

            ShaderProgramDescriptor shaderDescriptor = {};
            shaderDescriptor._name = "waterColour";
            if ( IsDepthPass( stagePass ) )
            {
                if ( stagePass._stage == RenderStage::DISPLAY )
                {
                    shaderDescriptor._name = "waterPrePass";
                    shaderDescriptor._globalDefines.emplace_back( "PRE_PASS" );
                    shaderDescriptor._modules.push_back( vertModule );
                    shaderDescriptor._modules.push_back( fragModule );
                }
                else
                {
                    shaderDescriptor._name = "waterDepthPass";
                    shaderDescriptor._modules.push_back( vertModule );
                }
            }
            else
            {
                shaderDescriptor._modules.push_back( vertModule );
                shaderDescriptor._modules.push_back( fragModule );
            }

            shaderDescriptor._globalDefines.emplace_back( "_refractionTint PushData0[0].xyz" );
            shaderDescriptor._globalDefines.emplace_back( "_specularShininess PushData0[0].w" );
            shaderDescriptor._globalDefines.emplace_back( "_waterDistanceFogColour PushData0[1].xyz" );
            shaderDescriptor._globalDefines.emplace_back( "_noiseTile PushData0[2].xy" );
            shaderDescriptor._globalDefines.emplace_back( "_noiseFactor PushData0[2].zw" );
            shaderDescriptor._globalDefines.emplace_back( "_fogStartEndDistances PushData0[3].xy" );

            return shaderDescriptor;
        } );

        const AttributeMap attributes = Get(_plane)->geometryBuffer()->generateAttributeMap();

        waterMat->properties().roughness( 0.01f );
        waterMat->setPipelineLayout( PrimitiveTopology::TRIANGLE_STRIP, attributes );

        setMaterialTemplate( waterMatHandle, attributes );

        const F32 halfWidth = to_F32( _dimensions.width ) * 0.5f;
        const F32 halfLength = to_F32( _dimensions.height ) * 0.5f;

        setBounds( BoundingBox( float3( -halfWidth, -to_F32( _dimensions.depth ), -halfLength ), float3( halfWidth, 0, halfLength ) ) );

        registerEditorFields( context );
        return SceneNode::load( context );
    }

    void WaterPlane::registerEditorFields( PlatformContext& pContext )
    {
        registerEditorComponent( pContext );
        DIVIDE_ASSERT( _editorComponent != nullptr );

        EditorComponentField blurReflectionField = {};
        blurReflectionField._name = "Blur reflections";
        blurReflectionField._data = &_blurReflections;
        blurReflectionField._type = EditorComponentFieldType::PUSH_TYPE;
        blurReflectionField._readOnly = false;
        blurReflectionField._basicType = PushConstantType::BOOL;

        _editorComponent->registerField( MOV( blurReflectionField ) );

        EditorComponentField blurRefractionField = {};
        blurRefractionField._name = "Blur refractions";
        blurRefractionField._data = &_blurRefractions;
        blurRefractionField._type = EditorComponentFieldType::PUSH_TYPE;
        blurRefractionField._readOnly = false;
        blurRefractionField._basicType = PushConstantType::BOOL;

        _editorComponent->registerField(MOV(blurRefractionField));

        EditorComponentField blurKernelSizeField = {};
        blurKernelSizeField._name = "Blur kernel size";
        blurKernelSizeField._data = &_blurKernelSize;
        blurKernelSizeField._type = EditorComponentFieldType::SLIDER_TYPE;
        blurKernelSizeField._readOnly = false;
        blurKernelSizeField._basicType = PushConstantType::UINT;
        blurKernelSizeField._basicTypeSize = PushConstantSize::WORD;
        blurKernelSizeField._range = { 2.f, 20.f };
        blurKernelSizeField._step = 1.f;

        _editorComponent->registerField( MOV( blurKernelSizeField ) );

        EditorComponentField reflPlaneOffsetField = {};
        reflPlaneOffsetField._name = "Reflection Plane Offset";
        reflPlaneOffsetField._data = &_reflPlaneOffset;
        reflPlaneOffsetField._range = { -5.0f, 5.0f };
        reflPlaneOffsetField._type = EditorComponentFieldType::PUSH_TYPE;
        reflPlaneOffsetField._readOnly = false;
        reflPlaneOffsetField._basicType = PushConstantType::FLOAT;

        _editorComponent->registerField( MOV( reflPlaneOffsetField ) );

        EditorComponentField refrPlaneOffsetField = {};
        refrPlaneOffsetField._name = "Refraction Plane Offset";
        refrPlaneOffsetField._data = &_refrPlaneOffset;
        refrPlaneOffsetField._range = { -5.0f, 5.0f };
        refrPlaneOffsetField._type = EditorComponentFieldType::PUSH_TYPE;
        refrPlaneOffsetField._readOnly = false;
        refrPlaneOffsetField._basicType = PushConstantType::FLOAT;

        _editorComponent->registerField( MOV( refrPlaneOffsetField ) );

        EditorComponentField fogDistanceField = {};
        fogDistanceField._name = "Fog start/end distances";
        fogDistanceField._data = &_fogStartEnd;
        fogDistanceField._range = { 0.0f, 4096.0f };
        fogDistanceField._type = EditorComponentFieldType::PUSH_TYPE;
        fogDistanceField._readOnly = false;
        fogDistanceField._basicType = PushConstantType::VEC2;

        _editorComponent->registerField( MOV( fogDistanceField ) );

        EditorComponentField waterFogField = {};
        waterFogField._name = "Water fog colour";
        waterFogField._data = &_waterDistanceFogColour;
        waterFogField._type = EditorComponentFieldType::PUSH_TYPE;
        waterFogField._readOnly = false;
        waterFogField._basicType = PushConstantType::FCOLOUR3;

        _editorComponent->registerField( MOV( waterFogField ) );

        EditorComponentField noiseTileSizeField = {};
        noiseTileSizeField._name = "Noise tile factor";
        noiseTileSizeField._data = &_noiseTile;
        noiseTileSizeField._range = { 0.0f, 1000.0f };
        noiseTileSizeField._type = EditorComponentFieldType::PUSH_TYPE;
        noiseTileSizeField._readOnly = false;
        noiseTileSizeField._basicType = PushConstantType::VEC2;

        _editorComponent->registerField( MOV( noiseTileSizeField ) );

        EditorComponentField noiseFactorField = {};
        noiseFactorField._name = "Noise factor";
        noiseFactorField._data = &_noiseFactor;
        noiseFactorField._range = { 0.0f, 10.0f };
        noiseFactorField._type = EditorComponentFieldType::PUSH_TYPE;
        noiseFactorField._readOnly = false;
        noiseFactorField._basicType = PushConstantType::VEC2;

        _editorComponent->registerField( MOV( noiseFactorField ) );

        EditorComponentField refractionTintField = {};
        refractionTintField._name = "Refraction tint";
        refractionTintField._data = &_refractionTint;
        refractionTintField._type = EditorComponentFieldType::PUSH_TYPE;
        refractionTintField._readOnly = false;
        refractionTintField._basicType = PushConstantType::FCOLOUR3;

        _editorComponent->registerField( MOV( refractionTintField ) );

        EditorComponentField specularShininessField = {};
        specularShininessField._name = "Specular Shininess";
        specularShininessField._data = &_specularShininess;
        specularShininessField._type = EditorComponentFieldType::PUSH_TYPE;
        specularShininessField._readOnly = false;
        specularShininessField._range = { 0.01f, Config::Water::MAX_SUN_HIGHLIGHT_EXPONENT };
        specularShininessField._basicType = PushConstantType::FLOAT;

        _editorComponent->registerField( MOV( specularShininessField ) );

        EditorComponentField shorelineWidthField = {};
        shorelineWidthField._name = "Shoreline width";
        shorelineWidthField._data = &_shorelineWidth;
        shorelineWidthField._range = { 0.01f, 10.0f };
        shorelineWidthField._type = EditorComponentFieldType::PUSH_TYPE;
        shorelineWidthField._readOnly = false;
        shorelineWidthField._basicType = PushConstantType::FLOAT;

        _editorComponent->registerField( MOV( shorelineWidthField ) );

        EditorComponentField buoyancyField = {};
        buoyancyField._name = "Buoyancy";
        buoyancyField._tooltip = "1 = neutral, below 1 sinks, above 1 floats";
        buoyancyField._data = &_fluidSettings._buoyancy;
        buoyancyField._range = { 0.f, Config::Physics::MAX_FLUID_BUOYANCY };
        buoyancyField._type = EditorComponentFieldType::PUSH_TYPE;
        buoyancyField._readOnly = false;
        buoyancyField._basicType = PushConstantType::FLOAT;

        _editorComponent->registerField( MOV( buoyancyField ) );

        EditorComponentField linearDragField = {};
        linearDragField._name = "Linear drag";
        linearDragField._data = &_fluidSettings._linearDrag;
        linearDragField._range = { 0.f, Config::Physics::MAX_FLUID_DRAG };
        linearDragField._type = EditorComponentFieldType::PUSH_TYPE;
        linearDragField._readOnly = false;
        linearDragField._basicType = PushConstantType::FLOAT;

        _editorComponent->registerField( MOV( linearDragField ) );

        EditorComponentField angularDragField = {};
        angularDragField._name = "Angular drag";
        angularDragField._data = &_fluidSettings._angularDrag;
        angularDragField._range = { 0.f, Config::Physics::MAX_FLUID_DRAG };
        angularDragField._type = EditorComponentFieldType::PUSH_TYPE;
        angularDragField._readOnly = false;
        angularDragField._basicType = PushConstantType::FLOAT;

        _editorComponent->registerField( MOV( angularDragField ) );

        EditorComponentField flowVelocityField = {};
        flowVelocityField._name = "Flow velocity";
        flowVelocityField._tooltip = "Fluid velocity in m/s";
        flowVelocityField._data = &_fluidSettings._flowVelocity;
        flowVelocityField._type = EditorComponentFieldType::PUSH_TYPE;
        flowVelocityField._readOnly = false;
        flowVelocityField._basicType = PushConstantType::VEC3;

        _editorComponent->registerField( MOV( flowVelocityField ) );

        PlatformContext* ctx = &pContext;
        _editorComponent->onChangedCbk( [this, ctx]( const std::string_view field ) noexcept
        {
            onEditorChange( field );
            if ( field == "Shoreline width" )
            {
                auto& sMgr = ctx->kernel().projectManager();
                if ( sMgr != nullptr && sMgr->activeProject() != nullptr )
                {
                    if ( Scene* scene = sMgr->activeProject()->getActiveScene() )
                    {
                        scene->markWaterBodiesDirty();
                    }
                }
            }
        });
    }

    void WaterPlane::postLoad( SceneGraphNode* sgn )
    {
        NavigationComponent* nComp = sgn->get<NavigationComponent>();
        if ( nComp != nullptr )
        {
            nComp->navigationContext( NavigationComponent::NavigationContext::NODE_OBSTACLE );
        }

        RigidBodyComponent* rComp = sgn->get<RigidBodyComponent>();
        if ( rComp != nullptr )
        {
            rComp->physicsCollisionGroup( PhysicsGroup::GROUP_STATIC );
        }

        updateGeometry();

        RenderingComponent* renderable = sgn->get<RenderingComponent>();

        // If the reflector is reasonably sized, we should keep LoD fixed so that we always update reflections
        if ( sgn->context().config().rendering.lodThresholds.x < to_F32( std::max( _dimensions.width, _dimensions.height ) ) * 0.5f )
        {
            renderable->lockLoD( 0u );
        }

        renderable->setReflectionCallback( [this]( RenderCbkParams& params, GFX::CommandBuffer& commandsInOut, GFX::MemoryBarrierCommand& memCmdInOut )
                                           {
                                               return updateReflection( params, commandsInOut, memCmdInOut );
                                           } );

        renderable->setRefractionCallback( [this]( RenderCbkParams& params, GFX::CommandBuffer& commandsInOut, GFX::MemoryBarrierCommand& memCmdInOut )
                                           {
                                               return updateRefraction( params, commandsInOut, memCmdInOut );
                                           } );

        renderable->toggleRenderOption( RenderingComponent::RenderOptions::CAST_SHADOWS, false );

        SceneNode::postLoad( sgn );
    }

    bool WaterPlane::postLoad()
    {
        return SceneNode::postLoad();
    }

    bool WaterPlane::unload()
    {
        DestroyResource(_plane);
        return SceneNode::unload();
    }

    void WaterPlane::prepareRender( SceneGraphNode* sgn,
                                    RenderingComponent& rComp,
                                    RenderPackage& pkg,
                                    GFX::MemoryBarrierCommand& postDrawMemCmd,
                                    const RenderStagePass renderStagePass,
                                    const CameraSnapshot& cameraSnapshot,
                                    const bool refreshData )
    {
        PushConstantsStruct& fastData = pkg.pushConstantsCmd()._fastData;
        fastData.data[0]._vec[0].set( refractionTint(), specularShininess() );
        fastData.data[0]._vec[1].set( waterDistanceFogColour(), 0.f );
        fastData.data[0]._vec[2].set( noiseTile(), noiseFactor() );
        fastData.data[0]._vec[3].xy = fogStartEnd();

        VertexBuffer* waterBuffer = Get(_plane)->geometryBuffer();
        waterBuffer->commitData(postDrawMemCmd);
        rComp.setIndexBufferElementOffset(waterBuffer->firstIndexOffsetCount());

        SceneNode::prepareRender( sgn, rComp, pkg, postDrawMemCmd, renderStagePass, cameraSnapshot, refreshData );
    }

    bool WaterPlane::PointUnderwater( const SceneGraphNode* sgn, const float3& point ) noexcept
    {
        return sgn->get<BoundsComponent>()->getBoundingBox().containsPoint( point );
    }

    void WaterPlane::buildDrawCommands( SceneGraphNode* sgn, GenericDrawCommandContainer& cmdsOut )
    {
        VertexBuffer* waterBuffer = Get(_plane)->geometryBuffer();

        GenericDrawCommand& cmd = cmdsOut.emplace_back();
        toggleOption( cmd, CmdRenderOptions::RENDER_INDIRECT );
        cmd._sourceBuffers = waterBuffer->handles().data();
        cmd._sourceBuffersCount = waterBuffer->handles().size();
        cmd._cmd.indexCount = to_U32(waterBuffer->getIndexCount() );

        SceneNode::buildDrawCommands( sgn, cmdsOut );
    }

    /// update water refraction
    bool WaterPlane::updateRefraction( RenderCbkParams& renderParams, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) const
    {
        DIVIDE_ASSERT(renderParams._refractType != RefractorType::COUNT);
        if (renderParams._refractType == RefractorType::CUBE)
        {
            return false;
        }

        // If we are above water, process the plane's refraction.
        // If we are below, we render the scene normally
        const bool underwater = PointUnderwater( renderParams._sgn, renderParams._camera->snapshot()._eye );
        Plane<F32> refractionPlane;
        updatePlaneEquation( renderParams._sgn, refractionPlane, underwater, refrPlaneOffset() );
        refractionPlane._distance += g_reflectionPlaneCorrectionHeight;

        RenderPassParams params = {};
        SetDefaultDrawDescriptor( params );

        params._sourceNode = renderParams._sgn;
        params._targetHIZ = renderParams._hizTarget;
        params._targetOIT = renderParams._oitTarget;
        params._stagePass = {
            ._stage = RenderStage::REFRACTION,
            ._passType = RenderPassType::COUNT,
            ._index = renderParams._passIndex,
            ._variant = static_cast<RenderStagePass::VariantType>(renderParams._refractType)
        };
        params._target = renderParams._renderTarget;
        params._clippingPlanes.set( 0, refractionPlane );
        params._passName = "Refraction";
        params._clearDescriptorMainPass[to_base(RTColourAttachmentSlot::SLOT_0)] = { FColour4( 0.02f, 0.08f, 0.07f, 1.0f ), true };

        auto& passManager = renderParams._context.context().kernel().renderPassManager();
        passManager->doCustomPass( renderParams._camera, params, bufferInOut, memCmdInOut );

        if (_blurRefractions)
        {
            RenderTarget* refractTarget = renderParams._context.renderTargetPool().getRenderTarget(renderParams._renderTarget);
            RenderTargetHandle refractionTargetHandle{
                refractTarget,
                renderParams._renderTarget
            };

            RenderTarget* refractBlurTarget = renderParams._context.renderTargetPool().getRenderTarget(RenderTargetNames::REFRACT::UTILS.BLUR);
            RenderTargetHandle refractionBlurBuffer{
                refractBlurTarget,
                RenderTargetNames::REFRACT::UTILS.BLUR
            };

            renderParams._context.blurTarget(refractionTargetHandle,
                                             refractionBlurBuffer,
                                             refractionTargetHandle,
                                             RTAttachmentType::COLOUR,
                                             RTColourAttachmentSlot::SLOT_0,
                                             _blurKernelSize,
                                             true,
                                             1,
                                             bufferInOut);
        }

        const PlatformContext& context = passManager->parent().platformContext();
        const RenderTarget* rt = context.gfx().renderTargetPool().getRenderTarget( params._target );

        GFX::ComputeMipMapsCommand computeMipMapsCommand = {};
        computeMipMapsCommand._texture = rt->getAttachment( RTAttachmentType::COLOUR )->texture();
        computeMipMapsCommand._usage = ImageUsage::SHADER_READ;
        GFX::EnqueueCommand( bufferInOut, computeMipMapsCommand );

        return true;
    }

    /// Update water reflections
    bool WaterPlane::updateReflection( RenderCbkParams& renderParams, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) const
    {
        DIVIDE_ASSERT(renderParams._reflectType != ReflectorType::COUNT);
        if (renderParams._reflectType == ReflectorType::CUBE)
        {
            return false;
        }

        // If we are above water, process the plane's refraction.
        // If we are below, we render the scene normally
        const bool underwater = PointUnderwater( renderParams._sgn, renderParams._camera->snapshot()._eye );
        if ( underwater )
        {
            //ToDo: Validate that this is correct -Ionut.
            return false;
        }

        Plane<F32> reflectionPlane;
        updatePlaneEquation( renderParams._sgn, reflectionPlane, !underwater, reflPlaneOffset() );

        // Reset reflection cam
        renderParams._camera->updateLookAt();
        _reflectionCam->fromCamera( *renderParams._camera );
        if ( !underwater )
        {
            reflectionPlane._distance += g_reflectionPlaneCorrectionHeight;
            _reflectionCam->setReflection( reflectionPlane );
        }

        RenderPassParams params = {};
        SetDefaultDrawDescriptor( params );

        params._sourceNode = renderParams._sgn;
        params._targetHIZ = renderParams._hizTarget;
        params._targetOIT = renderParams._oitTarget;
        params._minExtents.set( 1.5f );
        params._stagePass = 
        {
            ._stage = RenderStage::REFLECTION,
            ._passType = RenderPassType::COUNT,
            ._index = renderParams._passIndex,
            ._variant = static_cast<RenderStagePass::VariantType>(renderParams._reflectType)
        };
        params._target = renderParams._renderTarget;
        params._clippingPlanes.set( 0, reflectionPlane );
        params._passName = "Reflection";
        params._clearDescriptorMainPass[to_base( RTColourAttachmentSlot::SLOT_0 )] = { DefaultColours::BLUE, true };

        auto& passManager = renderParams._context.context().kernel().renderPassManager();
        passManager->doCustomPass( _reflectionCam, params, bufferInOut, memCmdInOut );

        if ( _blurReflections )
        {
            RenderTarget* reflectTarget = renderParams._context.renderTargetPool().getRenderTarget( renderParams._renderTarget );
            RenderTargetHandle reflectionTargetHandle{
                reflectTarget,
                renderParams._renderTarget
            };

            RenderTarget* reflectBlurTarget = renderParams._context.renderTargetPool().getRenderTarget( RenderTargetNames::REFLECT::UTILS.BLUR );
            RenderTargetHandle reflectionBlurBuffer{
                reflectBlurTarget,
                RenderTargetNames::REFLECT::UTILS.BLUR
            };

            renderParams._context.blurTarget( reflectionTargetHandle,
                                              reflectionBlurBuffer,
                                              reflectionTargetHandle,
                                              RTAttachmentType::COLOUR,
                                              RTColourAttachmentSlot::SLOT_0,
                                              _blurKernelSize,
                                              true,
                                              1,
                                              bufferInOut );
        }

        const PlatformContext& context = passManager->parent().platformContext();
        const RenderTarget* rt = context.gfx().renderTargetPool().getRenderTarget( params._target );

        GFX::ComputeMipMapsCommand computeMipMapsCommand = {};
        computeMipMapsCommand._texture = rt->getAttachment( RTAttachmentType::COLOUR )->texture();
        computeMipMapsCommand._usage = ImageUsage::SHADER_READ;
        GFX::EnqueueCommand( bufferInOut, computeMipMapsCommand );

        return true;
    }

    void WaterPlane::updatePlaneEquation( const SceneGraphNode* sgn, Plane<F32>& plane, const bool reflection, const F32 offset ) const
    {
        const F32 waterLevel = sgn->get<TransformComponent>()->getWorldPosition().y * (reflection ? -1.f : 1.f);
        const quatf& orientation = sgn->get<TransformComponent>()->getWorldOrientation();

        plane.set( Normalized( float3( orientation * (reflection ? WORLD_Y_AXIS : WORLD_Y_NEG_AXIS) ) ), offset + waterLevel );
    }

    const vec3<U32>& WaterPlane::getDimensions() const noexcept
    {
        return _dimensions;
    }

    U8 WaterPlane::dirtyFlushMask() const noexcept
    {
        return to_base( DirtyFlushType::REBUILD_WATER_BODIES );
    }

    U8 WaterPlane::dirtyFlushMaskForEvent( const U8 eventMask ) const noexcept
    {
        constexpr U8 kWaterRelevantEventMask =
            to_base( DirtyEventType::NODE_ADDED ) |
            to_base( DirtyEventType::NODE_MOVED ) |
            to_base( DirtyEventType::NODE_DESTROYED );

        return (eventMask & kWaterRelevantEventMask) != 0u ? dirtyFlushMask() : to_base( DirtyFlushType::NONE );
    }

    bool WaterPlane::extractWaterBodyData( const SceneGraphNode* sgn, WaterBodyData& dataOut ) const
    {
        if ( sgn == nullptr || !sgn->hasFlag( SceneGraphNode::Flags::ACTIVE ) || sgn->hasFlag( SceneGraphNode::Flags::LOADING ) )
        {
            return false;
        }

        dataOut = WaterBodyData
        {
            ._positionW = sgn->get<TransformComponent>()->getWorldPosition(),
            ._extents = { to_F32( _dimensions.width ), to_F32( _dimensions.depth ),
                          to_F32( _dimensions.height ), shorelineWidth() }
        };
        return true;
    }

    void WaterPlane::updateGeometry()
    {
        const F32 halfWidth = to_F32( _dimensions.width ) * 0.5f;
        const F32 halfLength = to_F32( _dimensions.height ) * 0.5f;
        Get(_plane)->setCorner( Quad3D::CornerLocation::TOP_LEFT, float3( -halfWidth, 0.f, -halfLength ) );
        Get(_plane)->setCorner( Quad3D::CornerLocation::TOP_RIGHT, float3( halfWidth, 0.f, -halfLength ) );
        Get(_plane)->setCorner( Quad3D::CornerLocation::BOTTOM_LEFT, float3( -halfWidth, 0.f, halfLength ) );
        Get(_plane)->setCorner( Quad3D::CornerLocation::BOTTOM_RIGHT, float3( halfWidth, 0.f, halfLength ) );
        Get(_plane)->setNormal( Quad3D::CornerLocation::CORNER_ALL, WORLD_Y_AXIS );
        setBounds( BoundingBox( float3( -halfWidth, -to_F32( _dimensions.depth ), -halfLength ),
                                float3( halfWidth, 0.f, halfLength ) ) );
    }

    void WaterPlane::saveToXML( const XML::Node& pt ) const
    {
        pt.ensureChild("dimensions").setAttribute("width", _dimensions.width);
        pt.ensureChild("dimensions").setAttribute("length", _dimensions.height);
        pt.ensureChild("dimensions").setAttribute("depth", _dimensions.depth);

        SceneNode::saveToXML( pt );
    }

    void WaterPlane::loadFromXML( const XML::Node& pt )
    {
        _dimensions.width = pt.child("dimensions").attribute<U32>("width", _dimensions.width);
        _dimensions.height = pt.child("dimensions").attribute<U32>("length", _dimensions.height);
        _dimensions.depth = pt.child("dimensions").attribute<U32>("depth", _dimensions.depth);

        SceneNode::loadFromXML( pt );
    }

    void WaterPlane::onEditorFieldsLoaded()
    {
        onEditorChange( "Fog start/end distances" );
    }

} //namespace Divide
