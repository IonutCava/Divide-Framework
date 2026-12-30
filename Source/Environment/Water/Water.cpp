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
        constexpr F32 MAX_SIDE_LENGTH = 100000.f; // In metres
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
        // The default sky at its horizon, so water that fades out in the distance leaves no line against it
        _waterDistanceFogColour = { 0.35f, 0.43f, 0.47f };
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

        ResourceDescriptor<Texture> waveHeightTexture( "waterHeightTexture_" + name );
        waveHeightTexture.assetName( "terrain_water_HM_old.png" );
        waveHeightTexture.assetLocation( Paths::g_imagesLocation );
        waveHeightTexture.waitForReady( false );
        waveHeightTexture._propertyDescriptor = texDescriptor;
        waveHeightTexture._propertyDescriptor._textureOptions._isNormalMap = false;

        Handle<Texture> waterHM = CreateResource( waveHeightTexture, loadTasks );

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

        ShaderModuleDescriptor foamEdgeModule = {};
        foamEdgeModule._moduleType = ShaderType::COMPUTE;
        foamEdgeModule._sourceFile = "waterFoamEdge.glsl";
        foamEdgeModule._defines.emplace_back( Util::StringFormat( "LOCAL_SIZE {}", Config::Water::FOAM_EDGE_GROUP_SIZE ) );
        foamEdgeModule._defines.emplace_back( "invProjectionMatrix PushData0" );
        foamEdgeModule._defines.emplace_back( "surfacePlaneV PushData1[0]" );
        foamEdgeModule._defines.emplace_back( "foamWidth PushData1[1].x" );

        ShaderProgramDescriptor foamEdgeShader = {};
        foamEdgeShader._modules.push_back( foamEdgeModule );

        ResourceDescriptor<ShaderProgram> foamEdgeDescriptor( "WaterFoamEdge", foamEdgeShader );
        foamEdgeDescriptor.waitForReady( false );
        _foamEdgeProgram = CreateResource( foamEdgeDescriptor, loadTasks );

        WAIT_FOR_CONDITION( loadTasks.load() == 0u );

        // The refraction pass dispatches the foam edge from its first frame, so the program must finish loading before the water does.
        // Another water plane may still be loading the shared program. A failed load releases it, and the water renders without foam.
        const auto foamEdgeSettled = [this]() noexcept
        {
            const ResourcePtr<ShaderProgram> program = Get( _foamEdgeProgram );
            if ( program == nullptr )
            {
                return true;
            }

            const ResourceState state = program->getState();
            return state == ResourceState::RES_LOADED || state == ResourceState::RES_LOAD_FAILED || state == ResourceState::RES_THREAD_LOAD_FAILED;
        };
        WAIT_FOR_CONDITION( foamEdgeSettled() );

        const ResourcePtr<ShaderProgram> foamEdgeProgram = Get( _foamEdgeProgram );
        if ( foamEdgeProgram != nullptr && foamEdgeProgram->getState() == ResourceState::RES_LOADED )
        {
            PipelineDescriptor foamEdgePipelineDescriptor{};
            foamEdgePipelineDescriptor._shaderProgramHandle = _foamEdgeProgram;
            foamEdgePipelineDescriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
            foamEdgePipelineDescriptor._stateBlock = context.gfx().getNoDepthTestBlock();
            _foamEdgePipeline = context.gfx().newPipeline( foamEdgePipelineDescriptor );
        }
        else
        {
            Console::errorfn( "Water [ {} ]: the foam edge shader failed to load, so this water has no foam", resourceName().c_str() );
            if ( foamEdgeProgram != nullptr )
            {
                DestroyResource( _foamEdgeProgram );
            }
            _foamEdgeProgram = INVALID_HANDLE<ShaderProgram>;
        }

        waterMat->setTexture( TextureSlot::NORMALMAP, waterNM, defaultSampler, TextureOperation::REPLACE );
        waterMat->setTexture( TextureSlot::HEIGHTMAP, waterHM, defaultSampler, TextureOperation::REPLACE );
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
            shaderDescriptor._globalDefines.emplace_back( "_foamWidth PushData0[1].w" );
            shaderDescriptor._globalDefines.emplace_back( "_noiseTile PushData0[2].xy" );
            shaderDescriptor._globalDefines.emplace_back( "_noiseFactor PushData0[2].zw" );
            shaderDescriptor._globalDefines.emplace_back( "_fogStartEndDistances PushData0[3].xy" );
            shaderDescriptor._globalDefines.emplace_back( "_foamIntensity PushData0[3].z" );
            shaderDescriptor._globalDefines.emplace_back( "_waveHeightScale PushData0[3].w" );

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

        EditorComponentField dimensionsField = {};
        dimensionsField._name       = "Dimensions";
        dimensionsField._tooltip    = "Width, length and depth in metres";
        dimensionsField._type       = EditorComponentFieldType::PUSH_TYPE;
        dimensionsField._basicType  = PushConstantType::UVEC3;
        dimensionsField._range      = { 1.f, MAX_SIDE_LENGTH };
        dimensionsField._serialise  = false; // Saved by saveToXML
        dimensionsField._dataGetter = [this]( void* dataOut, [[maybe_unused]] void* userData ) noexcept
        {
            *static_cast<vec3<U32>*>( dataOut ) = _dimensions;
        };
        dimensionsField._dataSetter = [this]( const void* data, [[maybe_unused]] void* userData )
        {
            const vec3<U32>& size = *static_cast<const vec3<U32>*>( data );
            constexpr U32    MAX_SIDE_METRES = to_U32( MAX_SIDE_LENGTH );
            _dimensions.set( CLAMPED( size.width, 1u, MAX_SIDE_METRES ),
                             CLAMPED( size.height, 1u, MAX_SIDE_METRES ),
                             CLAMPED( size.depth, 1u, MAX_SIDE_METRES ) );
            updateGeometry();
        };

        _editorComponent->registerField( MOV( dimensionsField ) );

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
        waterFogField._tooltip = "What distant water fades to in a scene without a sky. Under a sky it takes the sky's colour at the horizon";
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

        EditorComponentField waveHeightField = {};
        waveHeightField._name = "Wave height";
        waveHeightField._tooltip = "Raises the waves by parallax. 1 matches how they are lit, 0 keeps the surface flat";
        waveHeightField._data = &_waveHeightScale;
        waveHeightField._range = { 0.f, Config::Water::MAX_WAVE_HEIGHT_SCALE };
        waveHeightField._type = EditorComponentFieldType::PUSH_TYPE;
        waveHeightField._readOnly = false;
        waveHeightField._basicType = PushConstantType::FLOAT;

        _editorComponent->registerField( MOV( waveHeightField ) );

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

        EditorComponentField wetShoreHeightField = {};
        wetShoreHeightField._name = "Wet shore height";
        wetShoreHeightField._tooltip = "Height above the water, in metres, up to which the ground is wet. 0 keeps the shore dry";
        wetShoreHeightField._data = &_wetShoreHeight;
        wetShoreHeightField._range = { 0.f, Config::Water::MAX_WET_SHORE_HEIGHT };
        wetShoreHeightField._type = EditorComponentFieldType::PUSH_TYPE;
        wetShoreHeightField._readOnly = false;
        wetShoreHeightField._basicType = PushConstantType::FLOAT;

        _editorComponent->registerField( MOV( wetShoreHeightField ) );

        EditorComponentField foamWidthField = {};
        foamWidthField._name = "Foam width";
        foamWidthField._tooltip = "Depth of water, in metres, at which the foam around anything touching the surface fades out";
        foamWidthField._data = &_foamWidth;
        foamWidthField._range = { 0.05f, Config::Water::MAX_FOAM_WIDTH };
        foamWidthField._type = EditorComponentFieldType::PUSH_TYPE;
        foamWidthField._readOnly = false;
        foamWidthField._basicType = PushConstantType::FLOAT;

        _editorComponent->registerField( MOV( foamWidthField ) );

        EditorComponentField foamIntensityField = {};
        foamIntensityField._name = "Foam intensity";
        foamIntensityField._tooltip = "0 disables the foam";
        foamIntensityField._data = &_foamIntensity;
        foamIntensityField._range = { 0.f, 1.f };
        foamIntensityField._type = EditorComponentFieldType::PUSH_TYPE;
        foamIntensityField._readOnly = false;
        foamIntensityField._basicType = PushConstantType::FLOAT;

        _editorComponent->registerField( MOV( foamIntensityField ) );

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
            if ( field == "Shoreline width" || field == "Wet shore height" || field == "Dimensions" )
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
        DestroyResource(_foamEdgeProgram);
        _foamEdgePipeline = nullptr;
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
        fastData.data[0]._vec[1].set( waterDistanceFogColour(), foamWidth() );
        fastData.data[0]._vec[2].set( noiseTile(), noiseFactor() );
        const F32 effectiveFoamIntensity = _foamEdgePipeline != nullptr ? foamIntensity() : 0.f;
        fastData.data[0]._vec[3].set( fogStartEnd(), float2( effectiveFoamIntensity, waveHeightScale() ) );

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

    bool WaterPlane::updateRefraction( RenderCbkParams& renderParams, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) const
    {
        DIVIDE_ASSERT(renderParams._refractType != RefractorType::COUNT);
        if (renderParams._refractType == RefractorType::CUBE)
        {
            return false;
        }

        // If we are above water, process the plane's refraction.
        // If we are below, the clip plane is flipped
        const bool underwater = PointUnderwater( renderParams._sgn, renderParams._camera->snapshot()._eye );
        const TransformComponent* transform = renderParams._sgn->get<TransformComponent>();
        const Plane<F32> refractionPlane = RefractionClipPlane( transform->getWorldPosition(), transform->getWorldOrientation(), underwater, refrPlaneOffset() );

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
                                             _blurKernelSize,
                                             true,
                                             bufferInOut);
        }

        if ( foamIntensity() > 0.f && _foamEdgePipeline != nullptr )
        {
            writeFoamEdge( renderParams, underwater, bufferInOut );
        }

        const PlatformContext& context = passManager->parent().platformContext();
        const RenderTarget* rt = context.gfx().renderTargetPool().getRenderTarget( params._target );

        GFX::ComputeMipMapsCommand computeMipMapsCommand = {};
        computeMipMapsCommand._texture = rt->getAttachment( RTAttachmentType::COLOUR )->texture();
        computeMipMapsCommand._usage = ImageUsage::SHADER_READ;
        GFX::EnqueueCommand( bufferInOut, computeMipMapsCommand );

        return true;
    }

    void WaterPlane::writeFoamEdge( const RenderCbkParams& renderParams, const bool cameraUnderwater, GFX::CommandBuffer& bufferInOut ) const
    {
        const RenderTarget* refractTarget = renderParams._context.renderTargetPool().getRenderTarget( renderParams._renderTarget );
        const RTAttachment* colourAtt = refractTarget->getAttachment( RTAttachmentType::COLOUR );
        const RTAttachment* depthAtt = refractTarget->getAttachment( RTAttachmentType::DEPTH );
        const ResourcePtr<Texture> colourTex = Get( colourAtt->texture() );
        const ImageView colourView = colourTex->getView( { 0u, 1u } );

        // The refraction pass used this camera, so the plane goes into its view space to meet the depth reconstruction
        const CameraSnapshot& snapshot = renderParams._camera->snapshot();
        const TransformComponent* transform = renderParams._sgn->get<TransformComponent>();
        const float3 normalW = Normalized( float3( transform->getWorldOrientation() * WORLD_Y_AXIS ) );
        const float3 normalV = (snapshot._viewMatrix * float4( normalW, 0.f )).xyz;
        const float3 surfaceV = (snapshot._viewMatrix * float4( transform->getWorldPosition(), 1.f )).xyz;

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Water foam edge";
        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _foamEdgePipeline;

        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_textureLayoutChanges.emplace_back( TextureLayoutChange
        {
            ._targetView = colourView,
            ._sourceLayout = ImageUsage::SHADER_READ,
            ._targetLayout = ImageUsage::SHADER_READ_WRITE
        });

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
        cmd->_usage = DescriptorSetUsage::PER_DRAW;
        Set( AddBinding( cmd->_set, PerDrawSlot::IMAGE_0, ShaderStageVisibility::COMPUTE )._data, colourView, ImageUsage::SHADER_READ_WRITE );
        Set( AddBinding( cmd->_set, PerDrawSlot::TEX_1, ShaderStageVisibility::COMPUTE )._data, depthAtt->texture(), depthAtt->_descriptor._sampler );

        PushConstantsStruct& pushConstants = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
        pushConstants.data[0] = snapshot._invProjectionMatrix;
        pushConstants.data[1]._vec[0].set( normalV, -Dot( normalV, surfaceV ) );
        // Underwater, the refraction shows the scene above the surface: write an empty edge so no stale foam remains
        pushConstants.data[1]._vec[1].x = cameraUnderwater ? 0.f : foamWidth();

        const U32 groupSize = Config::Water::FOAM_EDGE_GROUP_SIZE;
        GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize =
        {
            (colourTex->width() + groupSize - 1u) / groupSize,
            (colourTex->height() + groupSize - 1u) / groupSize,
            1u
        };

        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_textureLayoutChanges.emplace_back( TextureLayoutChange
        {
            ._targetView = colourView,
            ._sourceLayout = ImageUsage::SHADER_READ_WRITE,
            ._targetLayout = ImageUsage::SHADER_READ
        });

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    bool WaterPlane::updateReflection( RenderCbkParams& renderParams, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) const
    {
        DIVIDE_ASSERT(renderParams._reflectType != ReflectorType::COUNT);
        if (renderParams._reflectType == ReflectorType::CUBE)
        {
            return false;
        }

        // If we are above water, process the plane's reflection.
        // If we are below, we render the scene normally
        const bool underwater = PointUnderwater( renderParams._sgn, renderParams._camera->snapshot()._eye );
        if ( underwater )
        {
            //ToDo: Validate that this is correct -Ionut.
            return false;
        }

        Plane<F32> reflectionPlane;
        updatePlaneEquation( renderParams._sgn, reflectionPlane, !underwater, reflPlaneOffset() );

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
                                              _blurKernelSize,
                                              true,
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
        const TransformComponent* transform = sgn->get<TransformComponent>();
        plane = SurfacePlane( transform->getWorldPosition(), transform->getWorldOrientation(), reflection, offset );
    }

    Plane<F32> WaterPlane::SurfacePlane( const float3& surfacePositionW, const quatf& orientationW, const bool facingUp, const F32 offset ) noexcept
    {
        const F32 waterLevel = surfacePositionW.y * (facingUp ? -1.f : 1.f);
        return Plane<F32>( Normalized( float3( orientationW * (facingUp ? WORLD_Y_AXIS : WORLD_Y_NEG_AXIS) ) ), offset + waterLevel );
    }

    Plane<F32> WaterPlane::RefractionClipPlane( const float3& surfacePositionW, const quatf& orientationW, const bool cameraUnderwater, const F32 offset ) noexcept
    {
        // Above the water the refraction shows what lies below the surface, and the other way around underwater
        return SurfacePlane( surfacePositionW, orientationW, cameraUnderwater, offset + Config::Water::REFRACTION_CLIP_MARGIN );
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
            ._positionW = float4{ sgn->get<TransformComponent>()->getWorldPosition(), wetShoreHeight() },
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
        if ( _plane != INVALID_HANDLE<Quad3D> )
        {
            updateGeometry();
        }
    }

} //namespace Divide
