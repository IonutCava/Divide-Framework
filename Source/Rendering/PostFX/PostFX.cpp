

#include "Headers/PostFX.h"
#include "Geometry/Material/Headers/MaterialEnums.h"
#include "Headers/PreRenderOperator.h"
#include "CustomOperators/Headers/DoFPreRenderOperator.h"
#include "CustomOperators/Headers/PostAAPreRenderOperator.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Memory/Headers/AllocationTracker.h"
#include "Core/Time/Headers/ApplicationTimer.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Shapes/Predefined/Headers/Quad3D.h"
#include "Managers/Headers/ProjectManager.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"

#include "Platform/File/Headers/FileManagement.h"

#include "Rendering/Camera/Headers/Camera.h"

namespace Divide
{

    const char* PostFX::FilterName( const FilterType filter ) noexcept
    {
        switch ( filter )
        {
            case FilterType::FILTER_SS_ANTIALIASING:  return "SS_ANTIALIASING";
            case FilterType::FILTER_SS_REFLECTIONS:  return "SS_REFLECTIONS";
            case FilterType::FILTER_SS_AMBIENT_OCCLUSION:  return "SS_AMBIENT_OCCLUSION";
            case FilterType::FILTER_SS_SHADOWS:  return "SS_SHADOWS";
            case FilterType::FILTER_VOLUMETRIC_SCATTERING:  return "VOLUMETRIC_SCATTERING";
            case FilterType::FILTER_DEPTH_OF_FIELD:  return "DEPTH_OF_FIELD";
            case FilterType::FILTER_MOTION_BLUR:  return "MOTION_BLUR";
            case FilterType::FILTER_BLOOM: return "BLOOM";
            case FilterType::FILTER_GOD_RAYS: return "GOD_RAYS";
            case FilterType::FILTER_LUT_CORECTION:  return "LUT_CORRECTION";
            case FilterType::FILTER_UNDERWATER: return "UNDERWATER";
            case FilterType::FILTER_NOISE: return "NOISE";
            case FilterType::FILTER_VIGNETTE: return "VIGNETTE";
            default: break;
        }

        return "Unknown";
    };

    PostFX::PostFX( PlatformContext& context )
        : PlatformContextComponent( context )
        , _preRenderBatch( context.gfx(), *this )
    {
        std::atomic_uint loadTasks = 0u;

        Console::printfn( LOCALE_STR( "START_POST_FX" ) );

        _uniformData.set( _ID( "_noiseTile" ), PushConstantType::FLOAT, 0.1f );
        _uniformData.set( _ID( "_noiseFactor" ), PushConstantType::FLOAT, 0.02f );
        _uniformData.set( _ID( "_fadeActive" ), PushConstantType::BOOL, false );
        _uniformData.set( _ID( "_fadeColour" ), PushConstantType::VEC4, Util::ToFloatColour( UColour3( 0 ) ) );
        _uniformData.set( _ID( "_fadeStrength" ), PushConstantType::FLOAT, 0.f );
        _uniformData.set( _ID( "_zPlanes" ), PushConstantType::VEC2, float2( 0.01f, 500.0f ) );

        TextureDescriptor texDescriptor{};
        texDescriptor._textureOptions._isNormalMap = true;
        texDescriptor._textureOptions._outputSRGB = false;
        texDescriptor._textureOptions._alphaChannelTransparency = false;

        ResourceDescriptor<Texture> textureWaterCaustics( "Underwater Normal Map", texDescriptor );
        textureWaterCaustics.assetName( "terrain_water_NM.jpg" );
        textureWaterCaustics.assetLocation( Paths::g_imagesLocation );
        textureWaterCaustics.waitForReady( false );
        _underwaterTexture = CreateResource( textureWaterCaustics, loadTasks );

        texDescriptor._textureOptions._isNormalMap = false;
        ResourceDescriptor<Texture> noiseTexture( "noiseTexture", texDescriptor );
        noiseTexture.assetName( "bruit_gaussien.jpg" );
        noiseTexture.assetLocation( Paths::g_imagesLocation );
        noiseTexture.waitForReady( false );
        _noise = CreateResource( noiseTexture, loadTasks );

        ResourceDescriptor<Texture> borderTexture( "borderTexture", texDescriptor );
        borderTexture.assetName( "vignette.jpeg" );
        borderTexture.assetLocation(  Paths::g_imagesLocation );
        borderTexture.waitForReady( false );
        _screenBorder = CreateResource( borderTexture, loadTasks );

        _noiseTimer = 0.0;
        _tickInterval = 1.0f / 24.0f;
        _randomNoiseCoefficient = 0;
        _randomFlashCoefficient = 0;

        ShaderModuleDescriptor vertModule = {};
        vertModule._moduleType = ShaderType::VERTEX;
        vertModule._sourceFile = "baseVertexShaders.glsl";
        vertModule._variant = "FullScreenQuad";

        ShaderModuleDescriptor fragModule = {};
        fragModule._moduleType = ShaderType::FRAGMENT;
        fragModule._sourceFile = "postProcessing.glsl";

        ResourceDescriptor<ShaderProgram> postFXShader( "postProcessing" );
        ShaderProgramDescriptor& postFXShaderDescriptor = postFXShader._propertyDescriptor;
        postFXShaderDescriptor._modules.push_back( vertModule );
        postFXShaderDescriptor._modules.push_back( fragModule );
        _postProcessingShader = CreateResource( postFXShader, loadTasks );

        PipelineDescriptor pipelineDescriptor;
        pipelineDescriptor._stateBlock = context.gfx().get2DStateBlock();
        pipelineDescriptor._shaderProgramHandle = _postProcessingShader;
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;

        _drawPipeline = context.gfx().newPipeline( pipelineDescriptor );
        WAIT_FOR_CONDITION( loadTasks.load() == 0 );
    }

    PostFX::~PostFX()
    {
        Console::printfn( LOCALE_STR( "STOP_POST_FX" ) );
        DestroyResource(_screenBorder);
        DestroyResource(_noise);
        DestroyResource(_underwaterTexture);
        DestroyResource(_postProcessingShader);
    }

    void PostFX::updateResolution( const U16 newWidth, const U16 newHeight )
    {
        if ( (_resolutionCache.width == newWidth && _resolutionCache.height == newHeight) ||
             newWidth < 1 || newHeight < 1 )
        {
            return;
        }

        _resolutionCache.set( newWidth, newHeight );

        _preRenderBatch.reshape( newWidth, newHeight );
        _setCameraCmd._cameraSnapshot = Camera::GetUtilityCamera( Camera::UtilityCamera::_2D )->snapshot();
    }

    void PostFX::prePass( const PlayerIndex idx, const CameraSnapshot& cameraSnapshot, GFX::CommandBuffer& bufferInOut )
    {
        const Memory::ScopedAllocationTag allocationTag{ Memory::AllocationPhase::POST_PROCESSING };
        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "PostFX: PrePass";
        GFX::EnqueueCommand<GFX::PushCameraCommand>( bufferInOut )->_cameraSnapshot = _setCameraCmd._cameraSnapshot;

        _preRenderBatch.prePass( idx, cameraSnapshot, activeFilterMask(), bufferInOut );

        GFX::EnqueueCommand<GFX::PopCameraCommand>( bufferInOut );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void PostFX::lightingPass( const PlayerIndex idx, const CameraSnapshot& cameraSnapshot, GFX::CommandBuffer& bufferInOut )
    {
        if ( !getFilterState( FilterType::FILTER_SS_SHADOWS ) )
        {
            return;
        }

        const Memory::ScopedAllocationTag allocationTag{ Memory::AllocationPhase::POST_PROCESSING };
        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "PostFX: Lighting operators";
        GFX::EnqueueCommand<GFX::PushCameraCommand>( bufferInOut )->_cameraSnapshot = _setCameraCmd._cameraSnapshot;

        _preRenderBatch.lightingPass( idx, cameraSnapshot, activeFilterMask(), bufferInOut );

        GFX::EnqueueCommand<GFX::PopCameraCommand>( bufferInOut );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void PostFX::apply( const PlayerIndex idx, const CameraSnapshot& cameraSnapshot, const SceneToneMapSettings& sceneSettings, const F32 darkness, GFX::CommandBuffer& bufferInOut )
    {
        const Memory::ScopedAllocationTag allocationTag{ Memory::AllocationPhase::POST_PROCESSING };
        // Preserve the diagnostic payload through the linear screen to sRGB back-buffer copy.
        const MaterialDebugFlag view = context().gfx().materialDebugFlag();
        if ( DebugViewEncodesData( view ) )
        {
            return;
        }
        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "PostFX: Apply";
        GFX::EnqueueCommand( bufferInOut, _setCameraCmd );

        _preRenderBatch.execute( idx,                // idx
                                 cameraSnapshot,     // cameraSnapshot
                                 sceneSettings,      // sceneSettings
                                 darkness,           // darkness
                                 activeFilterMask(), // filterStack
                                 bufferInOut );      // bufferInOut

        GFX::BeginRenderPassCommand beginRenderPassCmd{};
        beginRenderPassCmd._target = RenderTargetNames::SCREEN;
        std::ranges::fill(beginRenderPassCmd._descriptor._drawMask, false);
        beginRenderPassCmd._descriptor._drawMask[to_base(GFXDevice::ScreenTargets::ALBEDO)] = true;
        // DO_IN_SCENE_UI_PASS immediately reloads SCREEN without clearing, so keep the MSAA samples after resolve.
        beginRenderPassCmd._descriptor._keepMSAADataAfterResolve = true;
        beginRenderPassCmd._name = "DO_POSTFX_PASS";
        beginRenderPassCmd._clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = { VECTOR4_ZERO, true };
        GFX::EnqueueCommand( bufferInOut, beginRenderPassCmd );
        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _drawPipeline;

        if ( _filtersDirty )
        {
            _uniformData.set( _ID( "vignetteEnabled" ), PushConstantType::BOOL, getFilterState( FilterType::FILTER_VIGNETTE ) );
            _uniformData.set( _ID( "noiseEnabled" ), PushConstantType::BOOL, getFilterState( FilterType::FILTER_NOISE ) );
            _uniformData.set( _ID( "underwaterEnabled" ), PushConstantType::BOOL, getFilterState( FilterType::FILTER_UNDERWATER ) );
            _uniformData.set( _ID( "lutCorrectionEnabled" ), PushConstantType::BOOL, getFilterState( FilterType::FILTER_LUT_CORECTION ) );
            _filtersDirty = false;
        };

        auto constantsCmd = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut );
        _viewUniforms.record( GFXDevice::FrameCount(), _uniformData, [&cameraSnapshot, constantsCmd]( UniformData& uniforms )
        {
            uniforms.set( _ID( "_zPlanes" ), PushConstantType::VEC2, cameraSnapshot._zPlanes );
            uniforms.set( _ID( "_invProjectionMatrix" ), PushConstantType::MAT4, cameraSnapshot._invProjectionMatrix );
            constantsCmd->_uniformData = &uniforms;
        } );

        const auto& rtPool = context().gfx().renderTargetPool();
        const auto& prbAtt = _preRenderBatch.getOutput( false )._rt->getAttachment( RTAttachmentType::COLOUR );
        const auto& linDepthDataAtt = _preRenderBatch.getLinearDepthRT()._rt->getAttachment( RTAttachmentType::COLOUR );
        const auto& velocityAtt = rtPool.getRenderTarget( RenderTargetNames::SCREEN )->getAttachment( RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::VELOCITY );

        const SamplerDescriptor defaultSampler =
        {
            ._wrapU = TextureWrap::REPEAT,
            ._wrapV = TextureWrap::REPEAT,
            ._wrapW = TextureWrap::REPEAT
        };

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_6, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, velocityAtt->texture(), defaultSampler );
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_5, ShaderStageVisibility::FRAGMENT );
            const RTAttachment* ssrDataAtt = rtPool.getRenderTarget( RenderTargetNames::SSR_RESULT )->getAttachment( RTAttachmentType::COLOUR );
            Set( binding._data, _preRenderBatch.ssrTexture( getFilterState( FilterType::FILTER_SS_REFLECTIONS ) ), ssrDataAtt->_descriptor._sampler );
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_4, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, linDepthDataAtt->texture(), defaultSampler );
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_3, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, _underwaterTexture, defaultSampler );
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_2, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, _noise, defaultSampler );
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, _screenBorder, defaultSampler );
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, prbAtt->texture(), prbAtt->_descriptor._sampler );
        }
        GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();

        GFX::EnqueueCommand( bufferInOut, GFX::EndRenderPassCommand{} );

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void PostFX::setFilterState( const FilterType filter, const bool enabled, const bool overrideScene )
    {
        if ( enabled )
        {
            pushFilter( filter, overrideScene );
        }
        else
        {
            const bool wasEnabled = getFilterState( filter );
            const U32 filterMask = 1u << to_U32( filter );
            _filterStack &= ~filterMask;
            _overrideFilterStack &= ~filterMask;
            if ( wasEnabled && !getFilterState( filter ) )
            {
                _filtersDirty = true;
                getFilterBatch().onFilterToggle( filter, false );
            }
        }

        persistFilterState( filter, enabled );
    }

    void PostFX::persistFilterState( const FilterType filter, const bool enabled )
    {
        Configuration& config = context().config();
        auto& postFX = config.rendering.postFX;
        const bool sceneNormalsRead = ReadsSceneNormals( config );

        const auto store = [&config]( bool& setting, const bool value )
        {
            if ( setting != value )
            {
                setting = value;
                config.changed( true );
            }
        };

        switch ( filter )
        {
            case FilterType::FILTER_SS_ANTIALIASING:
            {
                // Anti-aliasing persists as a quality level: 0 means off.
                PostAAPreRenderOperator* aaOp = static_cast<PostAAPreRenderOperator*>(getFilterBatch().getOperator( filter ));
                if ( enabled && aaOp != nullptr && aaOp->postAAQualityLevel() == 0u )
                {
                    aaOp->postAAQualityLevel( 1u );
                }
                const U8 qualityLevel = enabled ? (aaOp != nullptr ? aaOp->postAAQualityLevel() : std::max( postFX.postAA.qualityLevel, U8{ 1u } )) : U8{ 0u };
                if ( postFX.postAA.qualityLevel != qualityLevel )
                {
                    postFX.postAA.qualityLevel = qualityLevel;
                    config.changed( true );
                }
            } break;
            case FilterType::FILTER_SS_AMBIENT_OCCLUSION:  store( postFX.ssao.enable, enabled ); break;
            case FilterType::FILTER_SS_REFLECTIONS:        store( postFX.ssr.enabled, enabled ); break;
            case FilterType::FILTER_SS_SHADOWS:            store( postFX.screenSpaceShadows.enabled, enabled ); break;
            case FilterType::FILTER_VOLUMETRIC_SCATTERING: store( postFX.volumetricScattering.enabled, enabled ); break;
            case FilterType::FILTER_DEPTH_OF_FIELD:        store( postFX.dof.enabled, enabled ); break;
            case FilterType::FILTER_MOTION_BLUR:           store( postFX.motionBlur.enablePerObject, enabled ); break;
            case FilterType::FILTER_BLOOM:                 store( postFX.bloom.enabled, enabled ); break;
            case FilterType::FILTER_GOD_RAYS:              store( postFX.godRays.enabled, enabled ); break;
            // Driven by scene or time-of-day state, with no configuration setting to persist.
            case FilterType::FILTER_LUT_CORECTION:
            case FilterType::FILTER_UNDERWATER:
            case FilterType::FILTER_NOISE:
            case FilterType::FILTER_VIGNETTE:
            case FilterType::FILTER_COUNT:
            default: break;
        }

        if ( sceneNormalsRead != ReadsSceneNormals( config ) )
        {
            Material::RecomputeShaders();
        }
    }

    bool PostFX::ReadsSceneNormals( const Configuration& config ) noexcept
    {
        return config.rendering.postFX.ssr.enabled || config.rendering.postFX.ssao.enable;
    }

    void PostFX::depthOfFieldOverride( const float2 focalDepthAndAperture )
    {
        PreRenderOperator* op = getFilterBatch().getOperator( FilterType::FILTER_DEPTH_OF_FIELD );
        if ( op == nullptr )
        {
            return;
        }

        const bool wasEnabled = getFilterState( FilterType::FILTER_DEPTH_OF_FIELD );
        _depthOfFieldOverridden = true;
        if ( !wasEnabled )
        {
            _filtersDirty = true;
            getFilterBatch().onFilterToggle( FilterType::FILTER_DEPTH_OF_FIELD, true );
        }
        static_cast<DoFPreRenderOperator*>(op)->cameraOverride( focalDepthAndAperture );
    }

    void PostFX::clearDepthOfFieldOverride()
    {
        if ( !_depthOfFieldOverridden )
        {
            return;
        }

        _depthOfFieldOverridden = false;
        if ( !getFilterState( FilterType::FILTER_DEPTH_OF_FIELD ) )
        {
            _filtersDirty = true;
            getFilterBatch().onFilterToggle( FilterType::FILTER_DEPTH_OF_FIELD, false );
        }

        PreRenderOperator* op = getFilterBatch().getOperator( FilterType::FILTER_DEPTH_OF_FIELD );
        if ( op != nullptr )
        {
            static_cast<DoFPreRenderOperator*>(op)->clearCameraOverride();
        }
    }

    void PostFX::idle( [[maybe_unused]] const Configuration& config, [[maybe_unused]] const U64 deltaTimeUSGame )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if ( getFilterState( FilterType::FILTER_NOISE ) )
        {
            _noiseTimer += Time::MicrosecondsToMilliseconds<D64>( deltaTimeUSGame );
            if ( _noiseTimer > _tickInterval )
            {
                _noiseTimer = 0.0;
                _randomNoiseCoefficient = Random( 1000 ) * 0.001f;
                _randomFlashCoefficient = Random( 1000 ) * 0.001f;
            }

            _uniformData.set( _ID( "randomCoeffNoise" ), PushConstantType::FLOAT, _randomNoiseCoefficient );
            _uniformData.set( _ID( "randomCoeffFlash" ), PushConstantType::FLOAT, _randomFlashCoefficient );
        }
    }

    void PostFX::update( const U64 deltaTimeUSFixed, const U64 deltaTimeUSApp )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        if ( _fadeActive )
        {
            const U64 deltaUS = _sceneFadeOwner ? deltaTimeUSFixed : deltaTimeUSApp;
            _currentFadeTimeMS += Time::MicrosecondsToMilliseconds<D64>( deltaUS );
            const F32 progress = _targetFadeTimeMS > 0.0 ? to_F32( std::min( _currentFadeTimeMS / _targetFadeTimeMS, 1.0 ) ) : 1.f;
            _fadeStrength = std::lerp( _fadeStartStrength, _fadeOut ? 1.f : 0.f, progress );

            if ( _fadeOut && _fadeStrength > 0.99f )
            {
                if ( _fadeWaitDurationMS < EPSILON_D64 )
                {
                    if ( _fadeOutComplete )
                    {
                        _fadeOutComplete();
                        _fadeOutComplete = DELEGATE<void>();
                    }
                }
                else
                {
                    _fadeWaitDurationMS -= Time::MicrosecondsToMilliseconds<D64>( deltaTimeUSApp );
                }
            }

            _uniformData.set( _ID( "_fadeStrength" ), PushConstantType::FLOAT, _fadeStrength );

            _fadeActive = _fadeOut || _fadeStrength > 0.f;
            if ( !_fadeActive )
            {
                _sceneFadeOwner.reset();
                _uniformData.set( _ID( "_fadeActive" ), PushConstantType::BOOL, false );
                if ( _fadeInComplete )
                {
                    _fadeInComplete();
                    _fadeInComplete = DELEGATE<void>();
                }
            }
        }

        _preRenderBatch.update( deltaTimeUSApp );
    }

    void PostFX::setFadeOut( const UColour3& targetColour, const D64 durationMS, const D64 waitDurationMS, DELEGATE<void> onComplete )
    {
        // A scene switch may begin while the outgoing scene is already black.
        _fadeStartStrength = _sceneFadeOwner ? _fadeStrength : 0.f;
        _sceneFadeOwner.reset();
        _uniformData.set( _ID( "_fadeStrength" ), PushConstantType::FLOAT, _fadeStartStrength );
        _uniformData.set( _ID( "_fadeColour" ), PushConstantType::VEC4, Util::ToFloatColour( targetColour ) );
        _uniformData.set( _ID( "_fadeActive" ), PushConstantType::BOOL, true );
        _targetFadeTimeMS = durationMS;
        _currentFadeTimeMS = 0.0;
        _fadeWaitDurationMS = waitDurationMS;
        _fadeOut = true;
        _fadeActive = true;
        _fadeOutComplete = MOV( onComplete );
    }

    void PostFX::setFadeIn( const D64 durationMS, DELEGATE<void> onComplete )
    {
        _fadeStartStrength = _sceneFadeOwner ? _fadeStrength : 1.f;
        _sceneFadeOwner.reset();
        _uniformData.set( _ID( "_fadeStrength" ), PushConstantType::FLOAT, _fadeStartStrength );
        _targetFadeTimeMS = durationMS;
        _currentFadeTimeMS = 0.0;
        _fadeOut = false;
        _fadeActive = true;
        _uniformData.set( _ID( "_fadeActive" ), PushConstantType::BOOL, true );
        _fadeInComplete = MOV( onComplete );
    }

    bool PostFX::setSceneFade( const I64 sceneGUID, const bool toBlack, const D64 durationMS )
    {
        if ( !std::isfinite( durationMS ) || durationMS <= 0.0 ||
             (_fadeActive && _sceneFadeOwner != sceneGUID) || (!toBlack && !_sceneFadeOwner) )
        {
            return false;
        }
        if ( toBlack )
        {
            setFadeOut( UColour3( 0 ), durationMS, 0.0 );
        }
        else
        {
            setFadeIn( durationMS );
        }
        _sceneFadeOwner = sceneGUID;
        return true;
    }

    void PostFX::clearSceneFade( const I64 sceneGUID )
    {
        if ( _sceneFadeOwner == sceneGUID )
        {
            _sceneFadeOwner.reset();
            _fadeActive = false;
            _fadeStrength = 0.f;
            _uniformData.set( _ID( "_fadeActive" ), PushConstantType::BOOL, false );
        }
    }

    void PostFX::setFadeOutIn( const UColour3& targetColour, const D64 durationFadeOutMS, const D64 waitDurationMS )
    {
        if ( waitDurationMS > 0.0 )
        {
            setFadeOutIn( targetColour, waitDurationMS * 0.5, waitDurationMS * 0.5, durationFadeOutMS );
        }
    }

    void PostFX::setFadeOutIn( const UColour3& targetColour, const D64 durationFadeOutMS, const D64 durationFadeInMS, const D64 waitDurationMS )
    {
        setFadeOut( targetColour, durationFadeOutMS, waitDurationMS, [this, durationFadeInMS]()
                    {
                        setFadeIn( durationFadeInMS );
                    } );
    }

};
