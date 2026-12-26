// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SSAOPreRenderOperator.h"
#include "Headers/SSAOState.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Material/Headers/MaterialEnums.h"
#include "Geometry/Shapes/Predefined/Headers/Quad3D.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Headers/DescriptorSetsFwd.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Headers/RenderAPIWrapper.h"
#include "Platform/Video/Headers/RenderStateBlock.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/PostFX/Headers/PreRenderBatch.h"

namespace Divide
{

namespace
{
    constexpr U8 SSAO_NOISE_SIZE = 4;
    constexpr U8 SSAO_BLUR_SIZE  = SSAO_NOISE_SIZE / 2;
    constexpr U8 MAX_KERNEL_SIZE = 64;
    constexpr U8 MIN_KERNEL_SIZE = 8;

    void GenerateSampleKernel( UniformData& uniformsInOut, const U8 sampleCount )
    {
        std::array<float4, MAX_KERNEL_SIZE> samples{};
        for ( U16 i = 0u; i < sampleCount; ++i )
        {
            float3& k = samples[i].xyz;
            // Kernel hemisphere points to positive Z-Axis.
            k.set( Random( -1.f, 1.f ),
                   Random( -1.f, 1.f ),
                   Random( 0.f, 1.f ) );
            // Normalize, so included in the hemisphere.
            k.normalize();
            // Create a scale value between [0;1].
            k *= LerpFast( 0.1f, 1.0f, SQUARED( to_F32( i ) / to_F32( sampleCount ) ) );
        }

        SSAO::UploadSampleKernel( uniformsInOut, { samples.data(), sampleCount } );
    }
}

//ref: http://john-chapman-graphics.blogspot.co.uk/2013/01/ssao-tutorial.html
SSAOPreRenderOperator::SSAOPreRenderOperator(GFXDevice& context, PreRenderBatch& parent, std::atomic_uint& taskCounter)
    : PreRenderOperator(context, parent, FilterType::FILTER_SS_AMBIENT_OCCLUSION, taskCounter)
{
    const auto& config = context.context().config().rendering.postFX.ssao;
    _genHalfRes = config.UseHalfResolution;
    _blurThreshold[0] = config.FullRes.BlurThreshold;
    _blurThreshold[1] = config.HalfRes.BlurThreshold; 
    _blurSharpness[0] = config.FullRes.BlurSharpness;
    _blurSharpness[1] = config.HalfRes.BlurSharpness;
    _kernelSize = SSAO::ConfiguredBlurKernelSizes( config.FullRes, config.HalfRes );
    _kernelSampleCount[0] = CLAMPED(config.FullRes.KernelSampleCount, MIN_KERNEL_SIZE, MAX_KERNEL_SIZE);
    _kernelSampleCount[1] = CLAMPED(config.HalfRes.KernelSampleCount, MIN_KERNEL_SIZE, MAX_KERNEL_SIZE);
    _blur[0] = config.FullRes.Blur;
    _blur[1] = config.HalfRes.Blur;
    _radius[0] = config.FullRes.Radius;
    _radius[1] = config.HalfRes.Radius;
    _power[0] = config.FullRes.Power;
    _power[1] = config.HalfRes.Power;
    _bias[0] = config.FullRes.Bias;
    _bias[1] = config.HalfRes.Bias;
    _maxRange[0] = config.FullRes.MaxRange;
    _maxRange[1] = config.HalfRes.MaxRange;
    _fadeStart[0] = config.FullRes.FadeDistance;
    _fadeStart[1] = config.HalfRes.FadeDistance;

    const DeviceInformation& device = GFXDevice::GetDeviceInformation();
    _useCompute = SSAO::SupportsCompute( device );

    std::array<float4, SQUARED( SSAO_NOISE_SIZE )> noiseData{};
    for ( float4& noise : noiseData )
    {
        noise.set( Random( -1.f, 1.f ), Random( -1.f, 1.f ), 0.f, 1.f );
        noise.normalize();
    }

    SamplerDescriptor nearestSampler = {};
    nearestSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
    nearestSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
    nearestSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
    nearestSampler._minFilter = TextureFilter::NEAREST;
    nearestSampler._magFilter = TextureFilter::NEAREST;
    nearestSampler._mipSampling = TextureMipSampling::NONE;
    nearestSampler._anisotropyLevel = 0u;

    _noiseSampler._wrapU = TextureWrap::REPEAT;
    _noiseSampler._wrapV = TextureWrap::REPEAT;
    _noiseSampler._wrapW = TextureWrap::REPEAT;
    _noiseSampler._minFilter = TextureFilter::NEAREST;
    _noiseSampler._magFilter = TextureFilter::NEAREST;
    _noiseSampler._mipSampling = TextureMipSampling::NONE;
    _noiseSampler._anisotropyLevel = 0u;

    ResourceDescriptor<Texture> textureAttachment( "SSAOPreRenderOperator_NoiseTexture" );
    TextureDescriptor& noiseDescriptor = textureAttachment._propertyDescriptor;

    noiseDescriptor._dataType = GFXDataFormat::FLOAT_32;
    noiseDescriptor._packing = GFXImagePacking::UNNORMALIZED;
    noiseDescriptor._mipMappingState = MipMappingState::OFF;

    _noiseTexture = CreateResource( textureAttachment);
    Get(_noiseTexture)->createWithData( {reinterpret_cast<const Byte*>(noiseData.data()), noiseData.size() * sizeof(float4)}, vec3<U16>(SSAO_NOISE_SIZE, SSAO_NOISE_SIZE,1u), {});
    const vec2<U16> resolution = parent.screenRT()._rt->getResolution();
    const vec2<U16> halfResolution = SSAO::HalfResolution( resolution );
    {
        TextureDescriptor outputDescriptor = PostFX::SSAOResultDescriptor( device );
        RenderTargetDescriptor desc{};
        desc._attachments =
        {
            InternalRTAttachmentDescriptor{ outputDescriptor, nearestSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0},
        };
        desc._name = "SSAO_Out";
        desc._resolution = resolution;

        //Colour0 holds the AO texture
        _ssaoOutput = _context.renderTargetPool().allocateRT(desc);

        desc._name = "SSAO_Blur_Buffer";
        _ssaoBlurBuffer = _context.renderTargetPool().allocateRT(desc);

        desc._name = "SSAO_Out_HalfRes";
        desc._resolution = halfResolution;

        _ssaoHalfResOutput = _context.renderTargetPool().allocateRT(desc);
    }
    {
        TextureDescriptor outputDescriptor{};
        outputDescriptor._dataType        = GFXDataFormat::FLOAT_32;
        outputDescriptor._baseFormat      = GFXImageFormat::RGBA;
        outputDescriptor._packing         = GFXImagePacking::UNNORMALIZED;
        outputDescriptor._mipMappingState = MipMappingState::OFF;
        if ( _useCompute )
        {
            AddImageUsageFlag( outputDescriptor, ImageUsage::SHADER_WRITE );
        }

        RenderTargetDescriptor desc = {};
        desc._attachments = 
        {
            InternalRTAttachmentDescriptor{ outputDescriptor, nearestSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 },
        };

        desc._name = "HalfRes_Normals_Depth";
        desc._resolution = halfResolution;

        _halfDepthAndNormals = _context.renderTargetPool().allocateRT(desc);
    }

    const ShaderModuleDescriptor vertModule{ ShaderType::VERTEX, "baseVertexShaders.glsl", "FullScreenQuad" };

    ShaderModuleDescriptor fragModule = {};
    fragModule._moduleType = ShaderType::FRAGMENT;
    fragModule._sourceFile = "SSAOPass.glsl";

    { //Calc Full
        fragModule._variant = "SSAOCalc";
        fragModule._defines.resize(0);
        fragModule._defines.emplace_back(Util::StringFormat("SSAO_SAMPLE_COUNT {}", _kernelSampleCount[0]));

        ShaderProgramDescriptor ssaoShaderDescriptor = {};
        ssaoShaderDescriptor._modules.push_back(vertModule);
        ssaoShaderDescriptor._modules.push_back(fragModule);

        ResourceDescriptor<ShaderProgram> ssaoGenerate("SSAOCalc", ssaoShaderDescriptor );
        ssaoGenerate.waitForReady(false);
        _ssaoGenerateShader = CreateResource(ssaoGenerate, taskCounter);
    }
    { //Calc Half
        fragModule._variant = "SSAOCalc";
        fragModule._defines.resize(0);
        fragModule._defines.emplace_back(Util::StringFormat("SSAO_SAMPLE_COUNT {}", _kernelSampleCount[1]));
        fragModule._defines.emplace_back("COMPUTE_HALF_RES");

        ShaderProgramDescriptor ssaoShaderDescriptor = {};
        ssaoShaderDescriptor._modules.push_back(vertModule);
        ssaoShaderDescriptor._modules.push_back(fragModule);

        ResourceDescriptor<ShaderProgram> ssaoGenerateHalfRes( "SSAOCalcHalfRes", ssaoShaderDescriptor );
        ssaoGenerateHalfRes.waitForReady(false);
        _ssaoGenerateHalfResShader = CreateResource(ssaoGenerateHalfRes, taskCounter);
    }

    { //Blur
        fragModule._variant = "SSAOBlur.Nvidia";
        fragModule._defines.resize(0);
        fragModule._defines.emplace_back(Util::StringFormat("BLUR_SIZE {}", SSAO_BLUR_SIZE));

        ShaderProgramDescriptor ssaoShaderDescriptor = {};
        ssaoShaderDescriptor._modules.push_back(vertModule);
        ssaoShaderDescriptor._modules.push_back(fragModule);

        ssaoShaderDescriptor._modules.back()._defines.emplace_back("HORIZONTAL");
        ResourceDescriptor<ShaderProgram> ssaoBlurH( "SSAOBlur.Horizontal", ssaoShaderDescriptor );
        ssaoBlurH.waitForReady(false);
        _ssaoBlurShaderHorizontal = CreateResource(ssaoBlurH, taskCounter);

        ssaoShaderDescriptor._modules.back()._defines.back() = { "VERTICAL" };

        ResourceDescriptor<ShaderProgram> ssaoBlurV( "SSAOBlur.Vertical", ssaoShaderDescriptor );
        ssaoBlurV.waitForReady(false);
        _ssaoBlurShaderVertical = CreateResource(ssaoBlurV, taskCounter);
    }
    { //Pass-through
        fragModule._variant = "SSAOPassThrough";
        fragModule._defines.resize(0);

        ShaderProgramDescriptor ssaoShaderDescriptor  = {};
        ssaoShaderDescriptor._modules.push_back(vertModule);
        ssaoShaderDescriptor._modules.push_back(fragModule);

        ResourceDescriptor<ShaderProgram> ssaoPassThrough( "SSAOPassThrough", ssaoShaderDescriptor );
        ssaoPassThrough.waitForReady(false);

        _ssaoPassThroughShader = CreateResource(ssaoPassThrough, taskCounter);
    }
    { //DownSample
        fragModule._variant = "SSAODownsample";
        fragModule._defines.resize(0);

        ShaderProgramDescriptor ssaoShaderDescriptor = {};
        ssaoShaderDescriptor._modules.push_back(vertModule);
        ssaoShaderDescriptor._modules.push_back(fragModule);

        ResourceDescriptor<ShaderProgram> ssaoDownSample( "SSAODownSample", ssaoShaderDescriptor );
        ssaoDownSample.waitForReady(false);

        _ssaoDownSampleShader = CreateResource(ssaoDownSample, taskCounter);
    }
    { //UpSample
        fragModule._variant = "SSAOUpsample";
        fragModule._defines.resize(0);

        ShaderProgramDescriptor ssaoShaderDescriptor = {};
        ssaoShaderDescriptor._modules.push_back(vertModule);
        ssaoShaderDescriptor._modules.push_back(fragModule);

        ResourceDescriptor<ShaderProgram> ssaoUpSample( "SSAOUpSample", ssaoShaderDescriptor );
        ssaoUpSample.waitForReady(false);

        _ssaoUpSampleShader = CreateResource(ssaoUpSample, taskCounter);
    }

    if ( _useCompute )
    {
        for ( UniformData& constants : _ssaoGenerateConstants )
        {
            constants.set( _ID( "ssaoDebugView" ), PushConstantType::INT, to_I32( to_base( MaterialDebugFlag::COUNT ) ) );
        }

        const auto makeCompute = [&taskCounter]( const char* const name,
                                                 const char* const variant,
                                                 const std::initializer_list<string> defines )
        {
            ShaderModuleDescriptor compModule{};
            compModule._moduleType = ShaderType::COMPUTE;
            compModule._sourceFile = "SSAOCompute.glsl";
            compModule._variant    = variant;
            compModule._defines.emplace_back( Util::StringFormat( "SSAO_CS_GROUP_SIZE {}", Config::SSAO::GROUP_SIZE ) );
            compModule._defines.emplace_back( Util::StringFormat( "SSAO_BLUR_TILE {}", Config::SSAO::BLUR_TILE ) );
            compModule._defines.emplace_back( Util::StringFormat( "SSAO_DEBUG_NONE {}", to_base( MaterialDebugFlag::COUNT ) ) );
            compModule._defines.emplace_back( Util::StringFormat( "SSAO_DEBUG_SSAO {}", to_base( MaterialDebugFlag::SSAO ) ) );
            for ( const string& define : defines )
            {
                compModule._defines.emplace_back( define );
            }
            ShaderProgramDescriptor shaderDescriptor{};
            shaderDescriptor._modules.push_back( compModule );
            ResourceDescriptor<ShaderProgram> descriptor( name, shaderDescriptor );
            descriptor.waitForReady( false );
            return CreateResource( descriptor, taskCounter );
        };

        const string fullSamples = Util::StringFormat( "SSAO_SAMPLE_COUNT {}", _kernelSampleCount[0] );
        const string halfSamples = Util::StringFormat( "SSAO_SAMPLE_COUNT {}", _kernelSampleCount[1] );

        _csGenerateShader        = makeCompute( "SSAOCompute.Generate", "Generate", { fullSamples } );
        _csGenerateHalfResShader = makeCompute( "SSAOCompute.GenerateHalfRes", "Generate", { halfSamples, "COMPUTE_HALF_RES" } );
        _csDownsampleShader      = makeCompute( "SSAOCompute.Downsample", "Downsample", {} );
        _csUpsampleShader        = makeCompute( "SSAOCompute.Upsample", "Upsample", {} );
        _csCopyShader            = makeCompute( "SSAOCompute.Copy", "Copy", {} );

        const auto makePipeline = [this]( const Handle<ShaderProgram> shader )
        {
            PipelineDescriptor computeDesc{};
            computeDesc._primitiveTopology   = PrimitiveTopology::COMPUTE;
            computeDesc._stateBlock          = _context.getNoDepthTestBlock();
            computeDesc._shaderProgramHandle = shader;
            return _context.newPipeline( computeDesc );
        };

        _csGeneratePipeline        = makePipeline( _csGenerateShader );
        _csGenerateHalfResPipeline = makePipeline( _csGenerateHalfResShader );
        _csDownsamplePipeline      = makePipeline( _csDownsampleShader );
        _csUpsamplePipeline        = makePipeline( _csUpsampleShader );
        _csCopyPipeline            = makePipeline( _csCopyShader );

        if ( SSAO::SupportsBlurTile( device, blurKernelSize() ) )
        {
            _computeBlurRadius = blurKernelSize();
            const string blurRadius = Util::StringFormat( "SSAO_BLUR_RADIUS {}", _computeBlurRadius );

            _csBlurShader   = makeCompute( "SSAOCompute.Blur", "Blur", { blurRadius } );
            _csBlurPipeline = makePipeline( _csBlurShader );
        }
    }

    UniformData& generateConstants = generationConstants();
    GenerateSampleKernel( generateConstants, sampleCount() );
    generateConstants.set(_ID("SSAO_RADIUS"), PushConstantType::FLOAT, radius());
    generateConstants.set(_ID("SSAO_INTENSITY"), PushConstantType::FLOAT, power());
    generateConstants.set(_ID("SSAO_BIAS"), PushConstantType::FLOAT, bias());
    const vec2<U16> targetResolution = _genHalfRes ? halfResolution : resolution;
    generateConstants.set(_ID("SSAO_NOISE_SCALE"), PushConstantType::VEC2,
                          float2(to_F32(targetResolution.width), to_F32(targetResolution.height)) / SSAO_NOISE_SIZE);
    generateConstants.set(_ID("maxRange"), PushConstantType::FLOAT, maxRange());
    generateConstants.set(_ID("fadeStart"), PushConstantType::FLOAT, fadeStart());

    _ssaoBlurConstants.set(_ID("depthThreshold"), PushConstantType::FLOAT, blurThreshold());
    _ssaoBlurConstants.set(_ID("blurSharpness"), PushConstantType::FLOAT, blurSharpness());
    _ssaoBlurConstants.set(_ID("blurKernelSize"), PushConstantType::INT, blurKernelSize());

    PipelineDescriptor pipelineDescriptor = {};
    pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
    pipelineDescriptor._stateBlock = _context.get2DStateBlock();
    pipelineDescriptor._shaderProgramHandle = _ssaoDownSampleShader;

    _downsamplePipeline = _context.newPipeline(pipelineDescriptor);

    pipelineDescriptor._shaderProgramHandle = _ssaoGenerateHalfResShader;
    _generateHalfResPipeline = _context.newPipeline(pipelineDescriptor);

    pipelineDescriptor._shaderProgramHandle = _ssaoUpSampleShader;
    _upsamplePipeline = _context.newPipeline(pipelineDescriptor);

    pipelineDescriptor._shaderProgramHandle = _ssaoGenerateShader;
    _generateFullResPipeline = _context.newPipeline(pipelineDescriptor);

    RenderStateBlock redChannelOnly = _context.get2DStateBlock();
    redChannelOnly._colourWrite.b[0] = true;
    redChannelOnly._colourWrite.b[1] = redChannelOnly._colourWrite.b[2] = redChannelOnly._colourWrite.b[3] = false;

    pipelineDescriptor._stateBlock = redChannelOnly;
    pipelineDescriptor._shaderProgramHandle = _ssaoBlurShaderHorizontal;
    _blurHorizontalPipeline = _context.newPipeline(pipelineDescriptor);

    pipelineDescriptor._shaderProgramHandle = _ssaoBlurShaderVertical;
    _blurVerticalPipeline = _context.newPipeline(pipelineDescriptor);

    pipelineDescriptor._shaderProgramHandle = _ssaoPassThroughShader;
    _passThroughPipeline = _context.newPipeline(pipelineDescriptor);
}

SSAOPreRenderOperator::~SSAOPreRenderOperator() 
{
    if (!_context.renderTargetPool().deallocateRT(_ssaoOutput) ||
        !_context.renderTargetPool().deallocateRT(_halfDepthAndNormals) ||
        !_context.renderTargetPool().deallocateRT(_ssaoHalfResOutput) ||
        !_context.renderTargetPool().deallocateRT(_ssaoBlurBuffer))
    {
        DIVIDE_UNEXPECTED_CALL();
    }

    DestroyResource(_ssaoGenerateShader);
    DestroyResource(_ssaoGenerateHalfResShader);
    DestroyResource(_ssaoBlurShaderHorizontal);
    DestroyResource(_ssaoBlurShaderVertical);
    DestroyResource(_ssaoPassThroughShader);
    DestroyResource(_ssaoDownSampleShader);
    DestroyResource(_ssaoUpSampleShader);
    DestroyResource(_noiseTexture);
    DestroyResource( _csGenerateShader );
    DestroyResource( _csGenerateHalfResShader );
    DestroyResource( _csDownsampleShader );
    DestroyResource( _csUpsampleShader );
    DestroyResource( _csBlurShader );
    DestroyResource( _csCopyShader );
}

bool SSAO::SupportsCompute( const DeviceInformation& device ) noexcept
{
    return device._supportsR16FStorageTarget && device._supportsRGBA32FStorageTarget &&
           SupportsComputeWorkgroup( device, Config::SSAO::GROUP_SIZE, Config::SSAO::GROUP_SIZE, 1u );
}

bool SSAO::SupportsBlurTile( const DeviceInformation& device, const I32 radius ) noexcept
{
    if ( radius <= 0 || !SupportsComputeWorkgroup( device, Config::SSAO::BLUR_TILE, Config::SSAO::BLUR_TILE, 1u ) )
    {
        return false;
    }

    // Five square planes (depth, normal XYZ, AO) plus one horizontal intermediate.
    const size_t side = Config::SSAO::BLUR_TILE + 2u * to_size( radius );
    return side <= device._maxComputeSharedMemoryBytes / sizeof( F32 ) / ( 5u * side + Config::SSAO::BLUR_TILE );
}

bool SSAOPreRenderOperator::ready() const noexcept
{
    if (_ssaoBlurShaderHorizontal  != INVALID_HANDLE<ShaderProgram> && Get(_ssaoBlurShaderHorizontal)->getState()  == ResourceState::RES_LOADED && 
        _ssaoBlurShaderVertical    != INVALID_HANDLE<ShaderProgram> && Get(_ssaoBlurShaderVertical)->getState()    == ResourceState::RES_LOADED &&
        _ssaoGenerateShader        != INVALID_HANDLE<ShaderProgram> && Get(_ssaoGenerateShader)->getState()        == ResourceState::RES_LOADED &&
        _ssaoGenerateHalfResShader != INVALID_HANDLE<ShaderProgram> && Get(_ssaoGenerateHalfResShader)->getState() == ResourceState::RES_LOADED &&
        _ssaoDownSampleShader      != INVALID_HANDLE<ShaderProgram> && Get(_ssaoDownSampleShader)->getState()      == ResourceState::RES_LOADED &&
        _ssaoPassThroughShader     != INVALID_HANDLE<ShaderProgram> && Get(_ssaoPassThroughShader)->getState()     == ResourceState::RES_LOADED &&
        _ssaoUpSampleShader        != INVALID_HANDLE<ShaderProgram> && Get(_ssaoUpSampleShader)->getState()        == ResourceState::RES_LOADED)
    {
        if ( _useCompute )
        {
            if ( _computeBlurRadius > 0 &&
                 ResourceCache::Inspect( _csBlurShader )._state != ResourceState::RES_LOADED )
            {
                return false;
            }

            const std::array shaders
            {
                _csGenerateShader, _csGenerateHalfResShader, _csDownsampleShader,
                _csUpsampleShader, _csCopyShader
            };
            for ( const Handle<ShaderProgram> shader : shaders )
            {
                if ( ResourceCache::Inspect( shader )._state != ResourceState::RES_LOADED )
                {
                    return false;
                }
            }
        }
        return PreRenderOperator::ready();
    }

    return false;
}

void SSAOPreRenderOperator::reshape(const U16 width, const U16 height)
{
    PreRenderOperator::reshape(width, height);

    const vec2<U16> resolution{ width, height };
    SSAO::ResizeTargets( resolution, *_ssaoOutput._rt, *_ssaoBlurBuffer._rt,
                         *_ssaoHalfResOutput._rt, *_halfDepthAndNormals._rt );

    const vec2<U16> targetResolution = _genHalfRes ? SSAO::HalfResolution( resolution ) : resolution;
    generationConstants().set(
        _ID("SSAO_NOISE_SCALE"), PushConstantType::VEC2,
        float2(to_F32(targetResolution.width), to_F32(targetResolution.height)) / SSAO_NOISE_SIZE);
}

void SSAOPreRenderOperator::genHalfRes(const bool state)
{
    if (_genHalfRes != state)
    {
        _genHalfRes = state;
        _context.context().config().rendering.postFX.ssao.UseHalfResolution = state;
        _context.context().config().changed(true);

        const U16 width = state ? _halfDepthAndNormals._rt->getWidth() : _ssaoOutput._rt->getWidth();
        const U16 height = state ? _halfDepthAndNormals._rt->getHeight() : _ssaoOutput._rt->getHeight();

        UniformData& generateConstants = generationConstants();
        generateConstants.set(_ID("SSAO_NOISE_SCALE"), PushConstantType::VEC2, float2(width, height) / SSAO_NOISE_SIZE);
        GenerateSampleKernel( generateConstants, sampleCount() );
        generateConstants.set(_ID("SSAO_RADIUS"), PushConstantType::FLOAT, radius());
        generateConstants.set(_ID("SSAO_INTENSITY"), PushConstantType::FLOAT, power());
        generateConstants.set(_ID("SSAO_BIAS"), PushConstantType::FLOAT, bias());
        generateConstants.set(_ID("maxRange"), PushConstantType::FLOAT, maxRange());
        generateConstants.set(_ID("fadeStart"), PushConstantType::FLOAT, fadeStart());
        _ssaoBlurConstants.set(_ID("depthThreshold"), PushConstantType::FLOAT, blurThreshold());
        _ssaoBlurConstants.set(_ID("blurSharpness"), PushConstantType::FLOAT, blurSharpness());
        _ssaoBlurConstants.set(_ID("blurKernelSize"), PushConstantType::INT, blurKernelSize());
    }
}

void SSAOPreRenderOperator::radius(const F32 val)
{
    if (!COMPARE(radius(), val))
    {
        _radius[_genHalfRes ? 1 : 0] = val;
        generationConstants().set(_ID("SSAO_RADIUS"), PushConstantType::FLOAT, val);
        if (_genHalfRes)
        {
            _context.context().config().rendering.postFX.ssao.HalfRes.Radius = val;
        }
        else
        {
            _context.context().config().rendering.postFX.ssao.FullRes.Radius = val;
        }
        _context.context().config().changed(true);
    }
}

void SSAOPreRenderOperator::power(const F32 val)
{
    if (!COMPARE(power(), val))
    {
        _power[_genHalfRes ? 1 : 0] = val;
        generationConstants().set(_ID("SSAO_INTENSITY"), PushConstantType::FLOAT, val);
        if (_genHalfRes)
        {
            _context.context().config().rendering.postFX.ssao.HalfRes.Power = val;
        }
        else
        {
            _context.context().config().rendering.postFX.ssao.FullRes.Power = val;
        }
        _context.context().config().changed(true);
    }
}

void SSAOPreRenderOperator::bias(const F32 val)
{
    if (!COMPARE(bias(), val))
    {
        _bias[_genHalfRes ? 1 : 0] = val;
        generationConstants().set(_ID("SSAO_BIAS"), PushConstantType::FLOAT, val);
        if (_genHalfRes)
        {
            _context.context().config().rendering.postFX.ssao.HalfRes.Bias = val;
        }
        else
        {
            _context.context().config().rendering.postFX.ssao.FullRes.Bias = val;
        }
        _context.context().config().changed(true);
    }
}

void SSAOPreRenderOperator::blurResults(const bool state) noexcept
{
    if (blurResults() != state)
    {
        _blur[_genHalfRes ? 1 : 0] = state;
        if (_genHalfRes)
        {
            _context.context().config().rendering.postFX.ssao.HalfRes.Blur = state;
        }
        else
        {
            _context.context().config().rendering.postFX.ssao.FullRes.Blur = state;
        }
        _context.context().config().changed(true);
    }
}

void SSAOPreRenderOperator::blurThreshold(const F32 val)
{
    if (!COMPARE(blurThreshold(), val))
    {
        _blurThreshold[_genHalfRes ? 1 : 0] = val;
        _ssaoBlurConstants.set(_ID("depthThreshold"), PushConstantType::FLOAT, val);
        if (_genHalfRes)
        {
            _context.context().config().rendering.postFX.ssao.HalfRes.BlurThreshold = val;
        }
        else
        {
            _context.context().config().rendering.postFX.ssao.FullRes.BlurThreshold = val;
        }
        _context.context().config().changed(true);
    }
}

void SSAOPreRenderOperator::blurSharpness(const F32 val)
{
    if (!COMPARE(blurSharpness(), val))
    {
        _blurSharpness[_genHalfRes ? 1 : 0] = val;
        _ssaoBlurConstants.set(_ID("blurSharpness"), PushConstantType::FLOAT, val);
        if (_genHalfRes)
        {
            _context.context().config().rendering.postFX.ssao.HalfRes.BlurSharpness = val;
        }
        else
        {
            _context.context().config().rendering.postFX.ssao.FullRes.BlurSharpness = val;
        }
        _context.context().config().changed(true);
    }
}

void SSAOPreRenderOperator::blurKernelSize(const I32 val)
{
    if (blurKernelSize() != val)
    {
        _kernelSize[_genHalfRes ? 1 : 0] = val;
        _ssaoBlurConstants.set(_ID("blurKernelSize"), PushConstantType::INT, val);
        if (_genHalfRes)
        {
            _context.context().config().rendering.postFX.ssao.HalfRes.BlurKernelSize = val;
        }
        else
        {
            _context.context().config().rendering.postFX.ssao.FullRes.BlurKernelSize = val;
        }
        _context.context().config().changed(true);
    }
}

void SSAOPreRenderOperator::maxRange(F32 val)
{
    val = std::max(0.01f, val);

    if (!COMPARE(maxRange(), val))
    {
        _maxRange[_genHalfRes ? 1 : 0] = val;
        generationConstants().set(_ID("maxRange"), PushConstantType::FLOAT, val);
        if (_genHalfRes)
        {
            _context.context().config().rendering.postFX.ssao.HalfRes.MaxRange = val;
        }
        else
        {
            _context.context().config().rendering.postFX.ssao.FullRes.MaxRange = val;
        }
        _context.context().config().changed(true);
    }
}

void SSAOPreRenderOperator::fadeStart(F32 val)
{
    val = std::max(0.01f, val);

    if (!COMPARE(fadeStart(), val))
    {
        _fadeStart[_genHalfRes ? 1 : 0] = val;
        generationConstants().set(_ID("fadeStart"), PushConstantType::FLOAT, val);
        if (_genHalfRes)
        {
            _context.context().config().rendering.postFX.ssao.HalfRes.FadeDistance = val;
        }
        else
        {
            _context.context().config().rendering.postFX.ssao.FullRes.FadeDistance = val;
        }
        _context.context().config().changed(true);
    }
}

U8 SSAOPreRenderOperator::sampleCount() const noexcept
{
    return _kernelSampleCount[_genHalfRes ? 1 : 0];
}

bool SSAOPreRenderOperator::execute([[maybe_unused]] const PlayerIndex idx, const CameraSnapshot& cameraSnapshot, [[maybe_unused]] const RenderTargetHandle& input, [[maybe_unused]] const RenderTargetHandle& output, GFX::CommandBuffer& bufferInOut)
{
    DIVIDE_ASSERT(_enabled);

    UniformData* generateConstants = nullptr;
    _viewUniforms.record( GFXDevice::FrameCount(), generationConstants(), [&cameraSnapshot, &generateConstants]( UniformData& uniforms )
    {
        uniforms.set( _ID( "_zPlanes" ), PushConstantType::VEC2, cameraSnapshot._zPlanes );
        generateConstants = &uniforms;
    } );

    // The blur radius fixes the shared tile at startup. Other radii use the fragment path.
    if ( _useCompute && ( !blurResults() || blurKernelSize() <= 0 || blurKernelSize() == _computeBlurRadius ) )
    {
        return executeCompute( cameraSnapshot, *generateConstants, bufferInOut );
    }

    const auto& depthAtt   = _parent.screenRT()._rt->getAttachment(RTAttachmentType::DEPTH);
    const RTAttachment* normalsAtt = _context.displayNormalsAttachment();

    if(genHalfRes())
    {
        { // DownSample depth and normals
            GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
            renderPassCmd->_name = "DO_SSAO_DOWNSAMPLE_NORMALS";
            renderPassCmd->_target = _halfDepthAndNormals._targetID;
            renderPassCmd->_clearDescriptor[to_base(RTColourAttachmentSlot::SLOT_0)] = DEFAULT_CLEAR_ENTRY;
            renderPassCmd->_descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;

            GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _downsamplePipeline;

            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, depthAtt->texture(), depthAtt->_descriptor._sampler );
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_2, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, normalsAtt->texture(), normalsAtt->_descriptor._sampler );
            }

            GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
            GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);
        }
        { // Generate Half Res AO
            GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
            renderPassCmd->_name = "DO_SSAO_HALF_RES_CALC";
            renderPassCmd->_target = _ssaoHalfResOutput._targetID;
            renderPassCmd->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = DEFAULT_CLEAR_ENTRY;
            renderPassCmd->_descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;

            GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _generateHalfResPipeline;

            GFX::SendPushConstantsCommand* sendPushConstantsCmd = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut );
            sendPushConstantsCmd->_uniformData = generateConstants;
            sendPushConstantsCmd->_fastData.data[0] = cameraSnapshot._projectionMatrix;
            sendPushConstantsCmd->_fastData.data[1] = cameraSnapshot._invProjectionMatrix;

            const auto& halfDepthAtt  = _halfDepthAndNormals._rt->getAttachment(RTAttachmentType::COLOUR);

            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, _noiseTexture, _noiseSampler );
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, halfDepthAtt->texture(), halfDepthAtt->_descriptor._sampler );
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_2, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, depthAtt->texture(), depthAtt->_descriptor._sampler );
            }

            GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
            GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);
        }
        { // UpSample AO
            GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
            renderPassCmd->_name = "DO_SSAO_UPSAMPLE_AO";
            renderPassCmd->_target = _ssaoOutput._targetID;
            renderPassCmd->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = DEFAULT_CLEAR_ENTRY;
            renderPassCmd->_descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;

            GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _upsamplePipeline;

            SamplerDescriptor linearSampler = {};
            linearSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
            linearSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
            linearSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
            linearSampler._mipSampling = TextureMipSampling::NONE;
            linearSampler._anisotropyLevel = 0u;

            const auto& halfResAOAtt = _ssaoHalfResOutput._rt->getAttachment(RTAttachmentType::COLOUR );
            const auto& halfDepthAtt = _halfDepthAndNormals._rt->getAttachment(RTAttachmentType::COLOUR );

            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, halfResAOAtt->texture(), linearSampler );
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, depthAtt->texture(), depthAtt->_descriptor._sampler );
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_2, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, halfDepthAtt->texture(), halfDepthAtt->_descriptor._sampler );
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_3, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, halfResAOAtt->texture(), halfResAOAtt->_descriptor._sampler );
            }
            GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
            GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);
        }
    }
    else
    {
        { // Generate Full Res AO
            GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
            renderPassCmd->_name = "DO_SSAO_CALC";
            renderPassCmd->_target = _ssaoOutput._targetID;
            renderPassCmd->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = DEFAULT_CLEAR_ENTRY;
            renderPassCmd->_descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;

            GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _generateFullResPipeline;

            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, _noiseTexture, _noiseSampler );
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, depthAtt->texture(), depthAtt->_descriptor._sampler );
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_2, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, normalsAtt->texture(), normalsAtt->_descriptor._sampler );
            }

            GFX::SendPushConstantsCommand* sendPushConstantsCmd = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut );
            sendPushConstantsCmd->_uniformData = generateConstants;
            sendPushConstantsCmd->_fastData.data[0] = cameraSnapshot._projectionMatrix;
            sendPushConstantsCmd->_fastData.data[1] = cameraSnapshot._invProjectionMatrix;

            GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
            GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);
        }
    }
    {
        const auto& ssaoAtt = _ssaoOutput._rt->getAttachment(RTAttachmentType::COLOUR);

        if (blurResults() && blurKernelSize() > 0)
        {
            UniformData* blurConstants = nullptr;
            _viewUniforms.record( GFXDevice::FrameCount(), _ssaoBlurConstants, [&cameraSnapshot, &ssaoAtt, &blurConstants]( UniformData& uniforms )
            {
                uniforms.set( _ID( "_zPlanes" ), PushConstantType::VEC2, cameraSnapshot._zPlanes );
                uniforms.set( _ID( "texelSize" ), PushConstantType::VEC2, float2{ 1.f / Get( ssaoAtt->texture() )->width(), 1.f / Get( ssaoAtt->texture() )->height() } );
                blurConstants = &uniforms;
            } );

            // Blur AO
            { //Horizontal
                GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
                renderPassCmd->_name = "DO_SSAO_BLUR_HORIZONTAL";
                renderPassCmd->_target = _ssaoBlurBuffer._targetID;
                renderPassCmd->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = DEFAULT_CLEAR_ENTRY;
                renderPassCmd->_descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;

                GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _blurHorizontalPipeline;

                GFX::SendPushConstantsCommand* sendPushConstantsCmd = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut );
                sendPushConstantsCmd->_uniformData = blurConstants;
                sendPushConstantsCmd->_fastData.data[0] = cameraSnapshot._invProjectionMatrix;

                auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
                {
                    DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
                    Set( binding._data, ssaoAtt->texture(), ssaoAtt->_descriptor._sampler );
                }
                {
                    DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
                    Set( binding._data, depthAtt->texture(), depthAtt->_descriptor._sampler );
                }
                {
                    DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_2, ShaderStageVisibility::FRAGMENT );
                    Set( binding._data, normalsAtt->texture(), normalsAtt->_descriptor._sampler );
                }

                GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
                GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);
            }
            { //Vertical
                GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
                renderPassCmd->_name = "DO_SSAO_BLUR_VERTICAL";
                renderPassCmd->_target = RenderTargetNames::SSAO_RESULT;
                renderPassCmd->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = DEFAULT_CLEAR_ENTRY;
                renderPassCmd->_descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;

                GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _blurVerticalPipeline;

                GFX::SendPushConstantsCommand* sendPushConstantsCmd = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut );
                sendPushConstantsCmd->_uniformData = blurConstants;
                sendPushConstantsCmd->_fastData.data[0] = cameraSnapshot._invProjectionMatrix;

                const auto& horizBlur = _ssaoBlurBuffer._rt->getAttachment(RTAttachmentType::COLOUR);
                auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
                {
                    DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
                    Set( binding._data, horizBlur->texture(), ssaoAtt->_descriptor._sampler );
                }
                {
                    DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
                    Set( binding._data, depthAtt->texture(), depthAtt->_descriptor._sampler );
                }
                {
                    DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_2, ShaderStageVisibility::FRAGMENT );
                    Set( binding._data, normalsAtt->texture(), normalsAtt->_descriptor._sampler );
                }

                GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
                GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);
            }
        }
        else
        {
            GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
            renderPassCmd->_name = "DO_SSAO_PASS_THROUGH";
            renderPassCmd->_target = RenderTargetNames::SSAO_RESULT;
            renderPassCmd->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = DEFAULT_CLEAR_ENTRY;
            renderPassCmd->_descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;

            GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _passThroughPipeline;

            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, ssaoAtt->texture(), ssaoAtt->_descriptor._sampler );
            }
            GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
            GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);
        }
    }

    // No need to swap targets
    return false;
}

namespace
{
    void ToWrite( GFX::CommandBuffer& bufferInOut, const ImageView& view )
    {
        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_textureLayoutChanges.emplace_back( TextureLayoutChange
        {
            ._targetView   = view,
            ._sourceLayout = ImageUsage::SHADER_READ,
            ._targetLayout = ImageUsage::SHADER_WRITE
        } );
    }

    void ToRead( GFX::CommandBuffer& bufferInOut, const ImageView& view )
    {
        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_textureLayoutChanges.emplace_back( TextureLayoutChange
        {
            ._targetView   = view,
            ._sourceLayout = ImageUsage::SHADER_WRITE,
            ._targetLayout = ImageUsage::SHADER_READ
        } );
    }

    void Dispatch( GFX::CommandBuffer& bufferInOut, const U16 width, const U16 height, const U32 groupSize )
    {
        GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize =
        {
            ( width + groupSize - 1u ) / groupSize,
            ( height + groupSize - 1u ) / groupSize,
            1u
        };
    }
}

bool SSAOPreRenderOperator::executeCompute( const CameraSnapshot& cameraSnapshot,
                                            UniformData& generateConstantsInOut,
                                            GFX::CommandBuffer& bufferInOut )
{
    generateConstantsInOut.set( _ID( "ssaoDebugView" ), PushConstantType::INT, to_I32( to_base( _context.materialDebugFlag() ) ) );

    const RTAttachment* const depthAtt   = _parent.screenRT()._rt->getAttachment( RTAttachmentType::DEPTH );
    const RTAttachment* const normalsAtt = _context.displayNormalsAttachment();
    const RTAttachment* const ssaoAtt    = _ssaoOutput._rt->getAttachment( RTAttachmentType::COLOUR );
    const RTAttachment* const resultAtt  = _context.renderTargetPool().getRenderTarget( RenderTargetNames::SSAO_RESULT )
                                                  ->getAttachment( RTAttachmentType::COLOUR );

    const ImageView ssaoView   = Get( ssaoAtt->texture() )->getView();
    const ImageView resultView = Get( resultAtt->texture() )->getView();
    const U16       width      = _ssaoOutput._rt->getWidth();
    const U16       height     = _ssaoOutput._rt->getHeight();

    const auto bindSampled = []( GFX::BindShaderResourcesCommand& cmdInOut,
                                 const PerDrawSlot slot,
                                 const Handle<Texture> texture,
                                 const SamplerDescriptor& sampler )
    {
        Set( AddBinding( cmdInOut, slot, ShaderStageVisibility::COMPUTE )._data, texture, sampler );
    };
    const auto bindOutput = []( GFX::BindShaderResourcesCommand& cmdInOut, const ImageView& view )
    {
        DescriptorSetBinding& binding = AddBinding( cmdInOut, PerDrawSlot::IMAGE_0, ShaderStageVisibility::COMPUTE );
        Set( binding._data, view, ImageUsage::SHADER_WRITE );
    };
    const auto pushGenerate = [&bufferInOut, &generateConstantsInOut, &cameraSnapshot]()
    {
        GFX::SendPushConstantsCommand* const push = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut );
        push->_uniformData      = &generateConstantsInOut;
        push->_fastData.data[0] = cameraSnapshot._projectionMatrix;
        push->_fastData.data[1] = cameraSnapshot._invProjectionMatrix;
    };

    if ( genHalfRes() )
    {
        const RTAttachment* const halfDepthAtt  = _halfDepthAndNormals._rt->getAttachment( RTAttachmentType::COLOUR );
        const RTAttachment* const halfAOAtt     = _ssaoHalfResOutput._rt->getAttachment( RTAttachmentType::COLOUR );
        const ImageView           halfDepthView = Get( halfDepthAtt->texture() )->getView();
        const ImageView           halfAOView    = Get( halfAOAtt->texture() )->getView();
        const U16                 halfWidth     = Get( halfDepthAtt->texture() )->width();
        const U16                 halfHeight    = Get( halfDepthAtt->texture() )->height();

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "SSAO CS Downsample";
        {
            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _csDownsamplePipeline;
            ToWrite( bufferInOut, halfDepthView );
            auto* const cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            cmd->_usage = DescriptorSetUsage::PER_DRAW;
            bindSampled( *cmd, PerDrawSlot::TEX_1, depthAtt->texture(), depthAtt->_descriptor._sampler );
            bindSampled( *cmd, PerDrawSlot::TEX_2, normalsAtt->texture(), normalsAtt->_descriptor._sampler );
            bindOutput( *cmd, halfDepthView );
            Dispatch( bufferInOut, halfWidth, halfHeight, Config::SSAO::GROUP_SIZE );
            ToRead( bufferInOut, halfDepthView );
        }
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "SSAO CS Generate";
        {
            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _csGenerateHalfResPipeline;
            pushGenerate();
            ToWrite( bufferInOut, halfAOView );
            auto* const cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            cmd->_usage = DescriptorSetUsage::PER_DRAW;
            bindSampled( *cmd, PerDrawSlot::TEX_0, _noiseTexture, _noiseSampler );
            bindSampled( *cmd, PerDrawSlot::TEX_1, halfDepthAtt->texture(), halfDepthAtt->_descriptor._sampler );
            bindSampled( *cmd, PerDrawSlot::TEX_2, depthAtt->texture(), depthAtt->_descriptor._sampler );
            bindOutput( *cmd, halfAOView );
            Dispatch( bufferInOut, halfWidth, halfHeight, Config::SSAO::GROUP_SIZE );
            ToRead( bufferInOut, halfAOView );
        }
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "SSAO CS Upsample";
        {
            SamplerDescriptor linearSampler = {};
            linearSampler._wrapU           = TextureWrap::CLAMP_TO_EDGE;
            linearSampler._wrapV           = TextureWrap::CLAMP_TO_EDGE;
            linearSampler._wrapW           = TextureWrap::CLAMP_TO_EDGE;
            linearSampler._mipSampling     = TextureMipSampling::NONE;
            linearSampler._anisotropyLevel = 0u;

            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _csUpsamplePipeline;
            ToWrite( bufferInOut, ssaoView );
            auto* const cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            cmd->_usage = DescriptorSetUsage::PER_DRAW;
            bindSampled( *cmd, PerDrawSlot::TEX_0, halfAOAtt->texture(), linearSampler );
            bindSampled( *cmd, PerDrawSlot::TEX_1, depthAtt->texture(), depthAtt->_descriptor._sampler );
            bindSampled( *cmd, PerDrawSlot::TEX_2, halfDepthAtt->texture(), halfDepthAtt->_descriptor._sampler );
            bindSampled( *cmd, PerDrawSlot::TEX_3, halfAOAtt->texture(), halfAOAtt->_descriptor._sampler );
            bindOutput( *cmd, ssaoView );
            Dispatch( bufferInOut, width, height, Config::SSAO::GROUP_SIZE );
            ToRead( bufferInOut, ssaoView );
        }
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }
    else
    {
        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "SSAO CS Generate";
        {
            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _csGeneratePipeline;
            pushGenerate();
            ToWrite( bufferInOut, ssaoView );
            auto* const cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            cmd->_usage = DescriptorSetUsage::PER_DRAW;
            bindSampled( *cmd, PerDrawSlot::TEX_0, _noiseTexture, _noiseSampler );
            bindSampled( *cmd, PerDrawSlot::TEX_1, depthAtt->texture(), depthAtt->_descriptor._sampler );
            bindSampled( *cmd, PerDrawSlot::TEX_2, normalsAtt->texture(), normalsAtt->_descriptor._sampler );
            bindOutput( *cmd, ssaoView );
            Dispatch( bufferInOut, width, height, Config::SSAO::GROUP_SIZE );
            ToRead( bufferInOut, ssaoView );
        }
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    if ( blurResults() && blurKernelSize() > 0 )
    {
        UniformData* blurConstants = nullptr;
        _viewUniforms.record( GFXDevice::FrameCount(), _ssaoBlurConstants, [&cameraSnapshot, &blurConstants]( UniformData& uniformsInOut )
        {
            uniformsInOut.set( _ID( "_zPlanes" ), PushConstantType::VEC2, cameraSnapshot._zPlanes );
            blurConstants = &uniformsInOut;
        } );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "SSAO CS Blur";
        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _csBlurPipeline;
        GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_uniformData = blurConstants;
        ToWrite( bufferInOut, resultView );
        auto* const cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
        cmd->_usage = DescriptorSetUsage::PER_DRAW;
        bindSampled( *cmd, PerDrawSlot::TEX_0, ssaoAtt->texture(), ssaoAtt->_descriptor._sampler );
        bindSampled( *cmd, PerDrawSlot::TEX_1, depthAtt->texture(), depthAtt->_descriptor._sampler );
        bindSampled( *cmd, PerDrawSlot::TEX_2, normalsAtt->texture(), normalsAtt->_descriptor._sampler );
        bindOutput( *cmd, resultView );
        Dispatch( bufferInOut, width, height, Config::SSAO::BLUR_TILE );
        ToRead( bufferInOut, resultView );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }
    else
    {
        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "SSAO CS Copy";
        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _csCopyPipeline;
        ToWrite( bufferInOut, resultView );
        auto* const cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
        cmd->_usage = DescriptorSetUsage::PER_DRAW;
        bindSampled( *cmd, PerDrawSlot::TEX_0, ssaoAtt->texture(), ssaoAtt->_descriptor._sampler );
        bindOutput( *cmd, resultView );
        Dispatch( bufferInOut, width, height, Config::SSAO::GROUP_SIZE );
        ToRead( bufferInOut, resultView );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    return false;
}
}
