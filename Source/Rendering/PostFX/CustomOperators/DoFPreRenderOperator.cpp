// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/DoFPreRenderOperator.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Shapes/Predefined/Headers/Quad3D.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Shaders/Headers/WarmupRevealGate.h"

#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/PostFX/Headers/PreRenderBatch.h"

namespace Divide {

namespace {
    constexpr U8 g_samplesOnFirstRing = 3;
    constexpr U8 g_ringCount = 4;

    // Values of ownFocus in DepthOfField.glsl. Zero is the lens look.
    constexpr F32 g_ownFocusGather = 1.f;
    constexpr F32 g_ownFocusSmooth = 2.f;

    // Largest blur radius of the shared settings and of camera tracks, as a share of the view's height
    constexpr F32 SHARED_RADIUS = 0.03f;
}

DoFPreRenderOperator::DoFPreRenderOperator(GFXDevice& context, PreRenderBatch& parent, std::atomic_uint& taskCounter)
    : PreRenderOperator(context, parent, FilterType::FILTER_DEPTH_OF_FIELD, taskCounter)
    , _bokeh(context, taskCounter)
{
    ShaderModuleDescriptor vertModule = {};
    vertModule._moduleType = ShaderType::VERTEX;
    vertModule._sourceFile = "baseVertexShaders.glsl";
    vertModule._variant = "FullScreenQuad";

    ShaderModuleDescriptor fragModule = {};
    fragModule._moduleType = ShaderType::FRAGMENT;
    fragModule._sourceFile = "DepthOfField.glsl";
    //blur the depth buffer?
    fragModule._defines.emplace_back("USE_DEPTH_BLUR");
    //use noise instead of pattern for sample dithering
    fragModule._defines.emplace_back("USE_NOISE");
    //use pentagon as bokeh shape?
    //fragModule._defines.emplace_back("USE_PENTAGON");
    fragModule._defines.emplace_back(Util::StringFormat("RING_COUNT {}", g_ringCount));
    fragModule._defines.emplace_back(Util::StringFormat("FIRST_RING_SAMPLES {}", g_samplesOnFirstRing));
    fragModule._defines.emplace_back("size PushData0[0].xy");
    // autofocus point on screen (0.0,0.0 - left lower corner, 1.0,1.0 - upper right)
    fragModule._defines.emplace_back("focus PushData0[0].zw");
    fragModule._defines.emplace_back("_zPlanes PushData0[1].xy");
    //focal distance value in meters, but you may use autofocus option below
    fragModule._defines.emplace_back("focalDepth PushData0[1].z");
    //focal length in mm
    fragModule._defines.emplace_back("focalLength PushData0[1].w");
    fragModule._defines.emplace_back("fstop PushData0[2].x");
    //near dof blur start
    fragModule._defines.emplace_back("ndofstart PushData0[2].y");
    //near dof blur falloff distance
    fragModule._defines.emplace_back("ndofdist PushData0[2].z");
    //far dof blur start
    fragModule._defines.emplace_back("fdofstart PushData0[2].w");
    //far dof blur falloff distance
    fragModule._defines.emplace_back("fdofdist PushData0[3].x");
    //vignetting outer border
    fragModule._defines.emplace_back("vignout PushData0[3].y");
    //vignetting inner border
    fragModule._defines.emplace_back("vignin PushData0[3].z");
    //show debug focus point and focal range (red = focal point, green = focal range)
    fragModule._defines.emplace_back("showFocus uint(PushData0[3].w)");
    //manual dof calculation
    fragModule._defines.emplace_back("manualdof uint(PushData1[0].x)");
    //use optical lens vignetting?
    fragModule._defines.emplace_back("vignetting uint(PushData1[0].y)");
    //use autofocus in shader? disable if you use external focalDepth value
    fragModule._defines.emplace_back("autofocus uint(PushData1[0].z)");
    fragModule._defines.emplace_back("strength PushData1[0].w");
    // A view's own focus replaces the lens look: no fringing, highlight gain or lens vignette
    fragModule._defines.emplace_back("ownFocus uint(PushData1[1].x)");
    fragModule._defines.emplace_back("nearRadius PushData1[1].y");
    fragModule._defines.emplace_back("farRadius PushData1[1].z");

    ShaderProgramDescriptor shaderDescriptor = {};
    shaderDescriptor._modules.push_back(vertModule);
    shaderDescriptor._modules.push_back(fragModule);

    ResourceDescriptor<ShaderProgram> dof("DepthOfField", shaderDescriptor );
    dof.waitForReady(false);

    _dofShader = CreateResource( dof, taskCounter );
    PipelineDescriptor pipelineDescriptor = {};
    pipelineDescriptor._stateBlock = _context.get2DStateBlock();
    pipelineDescriptor._shaderProgramHandle = _dofShader;
    pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;

    _pipeline = _context.newPipeline( pipelineDescriptor );

    const vec2<U16> resolution = _parent.screenRT()._rt->getResolution();
    _constants.data[0]._vec[0].xy.set(resolution.width, resolution.height );

    parametersChanged();
}

DoFPreRenderOperator::~DoFPreRenderOperator()
{
    DestroyResource(_dofShader);
}

bool DoFPreRenderOperator::ready() const noexcept
{
    return IsLoaded(_dofShader) && PreRenderOperator::ready();
}

void DoFPreRenderOperator::parametersChanged() noexcept
{
    const auto& params = _context.context().config().rendering.postFX.dof;
    _sharedAperture = TypeUtil::StringToAperture( params.fStop );

    _constants.data[0]._vec[0].zw = params.focalPoint;
    _constants.data[0]._vec[1].z = params.focalDepth;
    _constants.data[0]._vec[1].w = params.focalLength;
    _constants.data[0]._vec[2].x = _sharedAperture;
    _constants.data[0]._vec[2].y = params.ndofstart;
    _constants.data[0]._vec[2].z = params.ndofdist;
    _constants.data[0]._vec[2].w = params.fdofstart;
    _constants.data[0]._vec[3].x = params.fdofdist;
    _constants.data[0]._vec[3].y = params.vignout;
    _constants.data[0]._vec[3].z = params.vignin;
    _constants.data[0]._vec[3].w = params.debugFocus ? 1.f : 0.f;
    _constants.data[1]._vec[0].x = params.manualdof ? 1.f : 0.f;
    _constants.data[1]._vec[0].y = params.vignetting ? 1.f : 0.f;
    _constants.data[1]._vec[0].z = params.autoFocus ? 1.f : 0.f;

    _sharedBlur._highlights = params.highlights;
    _sharedBlur._rim        = params.discRim;
    _sharedBlur._catEye     = params.catEye;
    _sharedBlur._blades     = params.blades;
    _sharedBlur._type       = TypeUtil::StringToDepthOfFieldBlurType( params.blurType );
}

void DoFPreRenderOperator::reshape(const U16 width, const U16 height)
{
    PreRenderOperator::reshape(width, height);
    _constants.data[0]._vec[0].xy.set(width, height);
}

bool DoFPreRenderOperator::execute([[maybe_unused]] const PlayerIndex idx, const CameraSnapshot& cameraSnapshot, const RenderTargetHandle& input, const RenderTargetHandle& output, GFX::CommandBuffer& bufferInOut)
{
    const DepthOfFieldBlur blur = _parent.parent().recordedViewEffects()._blur.value_or( _sharedBlur );
    const bool isWarmingUp = Warmup::GetRevealGate().armed();
    const bool wantsBokeh = blur._type == DepthOfFieldBlurType::BOKEH;
    if ( !_bokehReady && ( wantsBokeh || isWarmingUp ) )
    {
        _bokehReady = _bokeh.ready();
    }
    const bool isBokeh = wantsBokeh && _bokehReady;

    // The type may change during play. Draw both behind the splash, the chosen one last.
    if ( isBokeh && isWarmingUp )
    {
        drawStandard( cameraSnapshot, input, output, bufferInOut );
    }
    if ( isBokeh || ( isWarmingUp && _bokehReady ) )
    {
        _bokeh.execute( bokehFocus( cameraSnapshot ), //focus
                        blur,                         //blur
                        input,                        //input
                        _parent.getLinearDepthRT(),   //linearDepth
                        output,                       //output
                        bufferInOut );                //bufferInOut
    }
    if ( !isBokeh )
    {
        drawStandard( cameraSnapshot, input, output, bufferInOut );
    }
    return true;
}

BokehFocus DoFPreRenderOperator::bokehFocus(const CameraSnapshot& cameraSnapshot) const
{
    const ResolvedViewEffects& view = _parent.parent().recordedViewEffects();
    if ( view._focus )
    {
        return
        {
            ._focalDepth = view._focus->_focalDepth,
            ._nearStart  = view._focus->_nearStart,
            ._nearRange  = view._focus->_nearRange,
            ._farStart   = view._focus->_farStart,
            ._farRange   = view._focus->_farRange,
            ._nearRadius = std::clamp( view._focus->_nearRadius, 0.f, ViewDepthOfField::MAX_RADIUS ) * view._depthOfField,
            ._farRadius  = std::clamp( view._focus->_farRadius, 0.f, ViewDepthOfField::MAX_RADIUS ) * view._depthOfField
        };
    }

    const auto& params = _context.context().config().rendering.postFX.dof;
    BokehFocus focus
    {
        ._focalDepth = params.focalDepth,
        ._nearRadius = SHARED_RADIUS * view._depthOfField,
        ._farRadius  = SHARED_RADIUS * view._depthOfField,
        ._showFocus  = params.debugFocus
    };
    if ( view._lens )
    {
        focus._focalDepth = view._lens->x;
        focus._lens       = LensFrom( FocalLengthMM( cameraSnapshot._fov ), view._lens->y );
    }
    else
    {
        if ( params.autoFocus )
        {
            focus._autoFocusPoint = params.focalPoint;
        }
        if ( params.manualdof )
        {
            focus._nearStart = params.ndofstart;
            focus._nearRange = params.ndofdist;
            focus._farStart  = params.fdofstart;
            focus._farRange  = params.fdofdist;
        }
        else
        {
            focus._lens = LensFrom( params.focalLength, _sharedAperture );
        }
    }
    return focus;
}

void DoFPreRenderOperator::drawStandard(const CameraSnapshot& cameraSnapshot, const RenderTargetHandle& input, const RenderTargetHandle& output, GFX::CommandBuffer& bufferInOut) const
{
    PushConstantsStruct constants = _constants;
    constants.data[0]._vec[1].xy = cameraSnapshot._zPlanes;

    const ResolvedViewEffects& view = _parent.parent().recordedViewEffects();
    constants.data[1]._vec[0].w = view._depthOfField;
    constants.data[1]._vec[1].x = view._focus ? g_ownFocusGather : 0.f;
    if ( view._focus )
    {
        constants.data[0]._vec[1].z = view._focus->_focalDepth;
        constants.data[0]._vec[2].y = view._focus->_nearStart;
        constants.data[0]._vec[2].z = std::max( view._focus->_nearRange, EPSILON_F32 );
        constants.data[0]._vec[2].w = view._focus->_farStart;
        constants.data[0]._vec[3].x = std::max( view._focus->_farRange, EPSILON_F32 );
        constants.data[1]._vec[1].y = std::clamp( view._focus->_nearRadius, 0.f, ViewDepthOfField::MAX_RADIUS );
        constants.data[1]._vec[1].z = std::clamp( view._focus->_farRadius, 0.f, ViewDepthOfField::MAX_RADIUS );
    }
    else if ( view._lens )
    {
        // Aperture only affects the physical model
        constants.data[0]._vec[1].z = view._lens->x;
        constants.data[0]._vec[2].x = view._lens->y;
        constants.data[1]._vec[0].x = 0.f;
        constants.data[1]._vec[0].z = 0.f;
    }

    if ( !view._focus )
    {
        drawPass( constants, input, output, false, bufferInOut );
        return;
    }

    // The first pass takes few samples in a pattern that turns from pixel to pixel. The second averages neighbouring patterns.
    const RenderTargetHandle gathered
    {
        _context.renderTargetPool().getRenderTarget( RenderTargetNames::UTILS.BLUR ),
        RenderTargetNames::UTILS.BLUR
    };
    drawPass( constants, input, gathered, true, bufferInOut );
    constants.data[1]._vec[1].x = g_ownFocusSmooth;
    drawPass( constants, gathered, output, false, bufferInOut );
}

void DoFPreRenderOperator::drawPass(const PushConstantsStruct& constants,
                                    const RenderTargetHandle& input,
                                    const RenderTargetHandle& output,
                                    const bool averagesTexels,
                                    GFX::CommandBuffer& bufferInOut) const
{
    const auto& screenAtt = input._rt->getAttachment(RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::ALBEDO);
    const auto& extraAtt = _parent.getLinearDepthRT()._rt->getAttachment(RTAttachmentType::COLOUR);
    const auto& screenTex = Get(screenAtt->texture())->getView();
    const auto& extraTex  = Get(extraAtt->texture())->getView();

    SamplerDescriptor screenSampler = screenAtt->_descriptor._sampler;
    if ( averagesTexels )
    {
        screenSampler._minFilter = TextureFilter::LINEAR;
        screenSampler._magFilter = TextureFilter::LINEAR;
    }

    auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
    {
        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
        Set( binding._data, screenTex, screenSampler );
    }
    {
        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
        Set( binding._data, extraTex, extraAtt->_descriptor._sampler );
    }

    GFX::BeginRenderPassCommand beginRenderPassCmd{};
    beginRenderPassCmd._target = output._targetID;
    beginRenderPassCmd._descriptor = _screenOnlyDraw;
    beginRenderPassCmd._name = "DO_DOF_PASS";
    beginRenderPassCmd._clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = DEFAULT_CLEAR_ENTRY;
    GFX::EnqueueCommand(bufferInOut, beginRenderPassCmd);

    GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _pipeline;
    GFX::EnqueueCommand<GFX::SendPushConstantsCommand>(bufferInOut)->_fastData = constants;

    GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
    GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);
}
}
