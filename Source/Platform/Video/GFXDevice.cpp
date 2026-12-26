// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Core/Headers/RenderResolution.h"
#include "Headers/GFXDevice.h"
#include "Headers/CubeFaces.h"
#include "Headers/GFXRTPool.h"
#include "Headers/BlurPass.h"
#include "Editor/Headers/Editor.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/DisplayManager.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Time/Headers/ApplicationTimer.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "GUI/Headers/GUI.h"
#include "Scenes/Headers/SceneShaderData.h"

#include "Managers/Headers/RenderPassManager.h"
#include "Managers/Headers/ProjectManager.h"

#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Headers/Renderer.h"
#include "Rendering/Lighting/Headers/ClusteredLighting.h"
#include "Rendering/PostFX/Headers/PostFX.h"

#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Material/Headers/ShaderComputeQueue.h"

#include "Platform/File/Headers/FileManagement.h"

#include "Platform/Headers/PlatformRuntime.h"
#include "Platform/Video/Headers/GPUCompletionGuard.h"
#include "Platform/Video/Headers/IMPrimitive.h"
#include "Platform/Video/Headers/OcclusionCullDispatch.h"
#include "Platform/Video/Headers/RenderStateBlock.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Shaders/Headers/WarmupRevealGate.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Platform/Video/Textures/Headers/SamplerDescriptor.h"

#include "Platform/Video/RenderBackend/None/Headers/NoneWrapper.h"
#include "Platform/Video/RenderBackend/NRI/Headers/NRIWrapper.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/GLWrapper.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/VKWrapper.h"

#include "Headers/CommandBufferPool.h"
#include "Rendering/Decals/Headers/DecalTypes.h"

#include <cstdlib>

namespace Divide
{

    namespace TypeUtil
    {
        const char* GraphicResourceTypeToName( const GraphicsResource::Type type ) noexcept
        {
            return Names::resourceTypes[to_base( type )];
        };

        const char* RenderStageToString( const RenderStage stage ) noexcept
        {
            return Names::renderStage[to_base( stage )];
        }

        RenderStage StringToRenderStage( const char* stage ) noexcept
        {
            for ( U8 i = 0; i < to_U8( RenderStage::COUNT ); ++i )
            {
                if ( strcmp( stage, Names::renderStage[i] ) == 0 )
                {
                    return static_cast<RenderStage>(i);
                }
            }

            return RenderStage::COUNT;
        }

        const char* RenderPassTypeToString( const RenderPassType pass ) noexcept
        {
            return Names::renderPassType[to_base( pass )];
        }

        RenderPassType StringToRenderPassType( const char* pass ) noexcept
        {
            for ( U8 i = 0; i < to_U8( RenderPassType::COUNT ); ++i )
            {
                if ( strcmp( pass, Names::renderPassType[i] ) == 0 )
                {
                    return static_cast<RenderPassType>(i);
                }
            }

            return RenderPassType::COUNT;
        }
    };

    namespace
    {
        /// How many writes we can basically issue per frame to our scratch buffers before we have to sync
        constexpr size_t TargetBufferSizeCam = 1024u;

        constexpr U32 GROUP_SIZE_AABB = OCCLUSION_CULL_GROUP_SIZE;
        constexpr U32 INSTANCE_COUNT_PATCH_GROUP_SIZE = 64u;
        constexpr U32 MAX_INVOCATIONS_BLUR_SHADER_LAYERED = 4u;
        // HiZ reduction has no shared memory, so 16x16 (256 invocations) keeps occupancy good without needing 1024-invocation groups.
        constexpr U32 DEPTH_REDUCE_LOCAL_SIZE = 16u;

        struct RequiredComputeWorkgroup
        {
            const char* _shader;
            U32 _x, _y, _z;
        };

        /// Every fixed compute workgroup shape the engine dispatches. Literal shapes mirror the layout declared in the named shader/source.
        constexpr std::array<RequiredComputeWorkgroup, 11> REQUIRED_COMPUTE_WORKGROUPS
        { {
            { "lightCull.glsl", Config::Lighting::ClusteredForward::CLUSTERS_X_THREADS, Config::Lighting::ClusteredForward::CLUSTERS_Y_THREADS, Config::Lighting::ClusteredForward::CLUSTERS_Z_THREADS },
            { "HiZConstruct.glsl", DEPTH_REDUCE_LOCAL_SIZE, DEPTH_REDUCE_LOCAL_SIZE, 1u },
            { "HiZOcclusionCull.glsl", GROUP_SIZE_AABB, 1u, 1u },
            { "instanceCountPatch.glsl", INSTANCE_COUNT_PATCH_GROUP_SIZE, 1u, 1u },
            { "instanceCullVegetation.glsl", 64u, 1u, 1u },               // Vegetation.cpp WORK_GROUP_SIZE
            { "luminanceCalc.glsl (histogram)", 16u, 16u, 1u },           // PreRenderBatch.cpp GROUP_X/Y_THREADS
            { "luminanceCalc.glsl (average)", 256u, 1u, 1u },             // PreRenderBatch.cpp GROUP_SIZE
            { "irradianceCalc.glsl (irradiance)", 8u, 8u, 1u },
            { "irradianceCalc.glsl (BRDF LUT)", 16u, 16u, 1u },
            { "irradianceCalc.glsl (prefilter)", 8u, 8u, 1u },
            { "waterFoamEdge.glsl", Config::Water::FOAM_EDGE_GROUP_SIZE, Config::Water::FOAM_EDGE_GROUP_SIZE, 1u },
        } };

        FORCE_INLINE U32 getGroupCount( const U32 threadCount, U32 const localSize )
        {
            return (threadCount + localSize - 1u) / localSize;
        }

        template<typename Data, size_t N>
        inline void DecrementPrimitiveLifetime( DebugPrimitiveHandler<Data, N>& container )
        {
            LockGuard<Mutex> w_lock( container._dataLock );
            for ( auto& entry : container._debugData )
            {
                if ( entry._frameLifeTime > 0u )
                {
                    entry._frameLifeTime -= 1u;
                }
            }
        }
    };

    D64 GFXDevice::s_interpolationFactor = 1.0;
    std::atomic<U64> GFXDevice::s_frameCount = 0u;

    DeviceInformation GFXDevice::s_deviceInformation{};
    GPUSelectionState GFXDevice::s_gpuSelection{};
    GFXDevice::IMPrimitivePool GFXDevice::s_IMPrimitivePool{};

    thread_local DebugScope GFXDevice::s_debugScope[Config::MAX_DEBUG_SCOPE_DEPTH]{};
    thread_local DebugScope GFXDevice::s_lastInsertedDebugMessage{};
    thread_local U8         GFXDevice::s_debugScopeDepth{0u};

    PerPassUtils RenderTargetNames::UTILS = {};
    PerPassUtils RenderTargetNames::REFLECT::UTILS = {};
    PerPassUtils RenderTargetNames::REFRACT::UTILS = {};

    RenderTargetID RenderTargetNames::BACK_BUFFER = INVALID_RENDER_TARGET_ID;
    RenderTargetID RenderTargetNames::SCREEN = INVALID_RENDER_TARGET_ID;
    std::array<RenderTargetID, Config::MAX_LOCAL_PLAYER_COUNT> RenderTargetNames::SCREEN_PREV = create_array<Config::MAX_LOCAL_PLAYER_COUNT, RenderTargetID>( INVALID_RENDER_TARGET_ID );
    RenderTargetID RenderTargetNames::NORMALS_RESOLVED = INVALID_RENDER_TARGET_ID;
    RenderTargetID RenderTargetNames::SSAO_RESULT = INVALID_RENDER_TARGET_ID;
    RenderTargetID RenderTargetNames::BLOOM_RESULT = INVALID_RENDER_TARGET_ID;
    RenderTargetID RenderTargetNames::GOD_RAYS_RESULT = INVALID_RENDER_TARGET_ID;
    RenderTargetID RenderTargetNames::SSR_RESULT = INVALID_RENDER_TARGET_ID;
    std::array<RenderTargetID, Config::MAX_LOCAL_PLAYER_COUNT> RenderTargetNames::PREVIOUS_DEPTH = create_array<Config::MAX_LOCAL_PLAYER_COUNT, RenderTargetID>( INVALID_RENDER_TARGET_ID );
    RenderTargetID RenderTargetNames::OIT = INVALID_RENDER_TARGET_ID;

    std::array<RenderTargetID, Config::MAX_REFLECTIVE_PLANAR_NODES_IN_VIEW>  RenderTargetNames::REFLECT::PLANAR     = create_array<Config::MAX_REFLECTIVE_PLANAR_NODES_IN_VIEW, RenderTargetID>(INVALID_RENDER_TARGET_ID);
    std::array<RenderTargetID, Config::MAX_REFLECTIVE_PLANAR_NODES_IN_VIEW>  RenderTargetNames::REFLECT::PLANAR_OIT = create_array<Config::MAX_REFLECTIVE_PLANAR_NODES_IN_VIEW, RenderTargetID>(INVALID_RENDER_TARGET_ID);
    std::array<RenderTargetID, Config::MAX_REFLECTIVE_CUBE_NODES_IN_VIEW>    RenderTargetNames::REFLECT::CUBE       = create_array<Config::MAX_REFLECTIVE_CUBE_NODES_IN_VIEW, RenderTargetID>(INVALID_RENDER_TARGET_ID);

    std::array<RenderTargetID, Config::MAX_REFRACTIVE_PLANAR_NODES_IN_VIEW> RenderTargetNames::REFRACT::PLANAR     = create_array<Config::MAX_REFRACTIVE_PLANAR_NODES_IN_VIEW, RenderTargetID>(INVALID_RENDER_TARGET_ID);
    std::array<RenderTargetID, Config::MAX_REFRACTIVE_PLANAR_NODES_IN_VIEW> RenderTargetNames::REFRACT::PLANAR_OIT = create_array<Config::MAX_REFRACTIVE_PLANAR_NODES_IN_VIEW, RenderTargetID>(INVALID_RENDER_TARGET_ID);
    std::array<RenderTargetID, Config::MAX_REFRACTIVE_CUBE_NODES_IN_VIEW>   RenderTargetNames::REFRACT::CUBE       = create_array<Config::MAX_REFRACTIVE_CUBE_NODES_IN_VIEW, RenderTargetID>(INVALID_RENDER_TARGET_ID);

    ImShaders::ImShaders( std::atomic_uint& loadTasks )
    {
        ShaderModuleDescriptor vertModule = {};
        vertModule._moduleType = ShaderType::VERTEX;
        vertModule._sourceFile = "ImmediateModeEmulation.glsl";

        ShaderModuleDescriptor fragModule = {};
        fragModule._moduleType = ShaderType::FRAGMENT;
        fragModule._sourceFile = "ImmediateModeEmulation.glsl";

        ShaderProgramDescriptor shaderDescriptor = {};
        shaderDescriptor._modules.push_back( vertModule );
        shaderDescriptor._modules.push_back( fragModule );
        {
            ResourceDescriptor<ShaderProgram> immediateModeShader( "ImmediateModeEmulation", shaderDescriptor );
            immediateModeShader.waitForReady( false );
            _imShader = CreateResource( immediateModeShader, loadTasks );
        }
        {
            shaderDescriptor._globalDefines.emplace_back( "NO_TEXTURE" );
            ResourceDescriptor<ShaderProgram> immediateModeShader( "ImmediateModeEmulation-NoTexture", shaderDescriptor );
            immediateModeShader.waitForReady( false );
            _imShaderNoTexture = CreateResource( immediateModeShader, loadTasks );
        }
        {
            shaderDescriptor._globalDefines.clear();
            shaderDescriptor._modules.back()._defines.emplace_back( "WORLD_PASS" );
            ResourceDescriptor<ShaderProgram> immediateModeShader( "ImmediateModeEmulation-World", shaderDescriptor );
            immediateModeShader.waitForReady( false );
            _imWorldShader = CreateResource( immediateModeShader, loadTasks );
        }
        {
            shaderDescriptor._globalDefines.emplace_back( "NO_TEXTURE" );
            ResourceDescriptor<ShaderProgram> immediateModeShader( "ImmediateModeEmulation-World-NoTexture", shaderDescriptor );
            immediateModeShader.waitForReady( false );
            _imWorldShaderNoTexture = CreateResource( immediateModeShader, loadTasks );
        }


        {
            shaderDescriptor._globalDefines.clear();
            shaderDescriptor._modules.back()._defines.emplace_back( "OIT_PASS" );
            ResourceDescriptor<ShaderProgram> immediateModeShader( "ImmediateModeEmulation-OIT", shaderDescriptor );
            immediateModeShader.waitForReady( false );
            _imWorldOITShader = CreateResource( immediateModeShader, loadTasks );
        }
        {
            shaderDescriptor._modules.back()._defines.emplace_back( "NO_TEXTURE" );
            ResourceDescriptor<ShaderProgram> immediateModeShader( "ImmediateModeEmulation-OIT-NoTexture", shaderDescriptor );
            immediateModeShader.waitForReady( false );
            _imWorldOITShaderNoTexture = CreateResource( immediateModeShader, loadTasks );
        }
    }

    ImShaders::~ImShaders()
    {
        DestroyResource( _imShader );
        DestroyResource( _imShaderNoTexture );
        DestroyResource( _imWorldShader );
        DestroyResource( _imWorldShaderNoTexture );
        DestroyResource( _imWorldOITShader );
        DestroyResource( _imWorldOITShaderNoTexture );
    }

#pragma region Construction, destruction, initialization

    void GFXDevice::RegisterDescriptorSetLayouts()
    {
        // Registration order sets the OpenGL binding points: keep it stable. Material textures use TEX_0 to TEX_9
        // (see TextureSlot); SSBO_0 holds bone or histogram buffers; UBO_0 and UBO_1 hold per-program uniforms.
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::TEX_0,                    DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::TEX_1,                    DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::TEX_2,                    DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::TEX_3,                    DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::TEX_4,                    DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::TEX_5,                    DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::TEX_6,                    DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::TEX_7,                    DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::TEX_8,                    DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::TEX_9,                    DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::TEX_10,                   DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::TEX_11,                   DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::IMAGE_0,                  DescriptorSetBindingType::IMAGE,                         ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::SSBO_0,                   DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC,  ShaderStageVisibility::COMPUTE_AND_GEOMETRY );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::UBO_0,                    DescriptorSetBindingType::UNIFORM_BUFFER_STATIC,         ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerDrawSlot::UBO_1,                    DescriptorSetBindingType::UNIFORM_BUFFER_STATIC,         ShaderStageVisibility::ALL );

        ShaderProgram::RegisterSetLayoutBinding( PerBatchSlot::CMD_BUFFER,              DescriptorSetBindingType::INDIRECT_BUFFER,               ShaderStageVisibility::NONE );
        ShaderProgram::RegisterSetLayoutBinding( PerBatchSlot::CAM_BLOCK,               DescriptorSetBindingType::UNIFORM_BUFFER_DYNAMIC,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerBatchSlot::GPU_COMMANDS,            DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC, ShaderStageVisibility::COMPUTE );
        ShaderProgram::RegisterSetLayoutBinding( PerBatchSlot::NODE_TRANSFORM_DATA,     DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC, ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerBatchSlot::NODE_INDIRECTION_DATA,   DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC, ShaderStageVisibility::COMPUTE_AND_GEOMETRY );
        ShaderProgram::RegisterSetLayoutBinding( PerBatchSlot::NODE_MATERIAL_DATA,      DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC, ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerBatchSlot::NODE_MATERIAL_EXTENSIONS, DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC, ShaderStageVisibility::FRAGMENT );

        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::SCENE_NORMALS,            DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::DEPTH,                    DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::SCENE_NORMALS_MS,         DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::SSR_SAMPLE,               DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::SSAO_SAMPLE,              DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::TREE_DATA,                DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC,  ShaderStageVisibility::COMPUTE_AND_GEOMETRY );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::GRASS_DATA,               DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC,  ShaderStageVisibility::COMPUTE_AND_GEOMETRY );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::ATOMIC_COUNTER,           DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC,  ShaderStageVisibility::COMPUTE );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::LIGHT_SCENE,              DescriptorSetBindingType::UNIFORM_BUFFER_DYNAMIC,        ShaderStageVisibility::COMPUTE_AND_FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::LIGHT_NORMAL,             DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC, ShaderStageVisibility::VERTEX_FRAGMENT_COMPUTE );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::LIGHT_INDICES,            DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC,  ShaderStageVisibility::COMPUTE_AND_FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::LIGHT_GRID,               DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC,  ShaderStageVisibility::COMPUTE_AND_FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::LIGHT_CLUSTER_AABB,       DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC,  ShaderStageVisibility::COMPUTE );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::LIGHT_GLOBAL_INDEX_COUNT, DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC,  ShaderStageVisibility::COMPUTE );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::COMPACTED_INSTANCE_DATA,  DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC,  ShaderStageVisibility::COMPUTE );
        ShaderProgram::RegisterSetLayoutBinding( PerPassSlot::VISIBLE_INSTANCE_COUNTS,  DescriptorSetBindingType::SHADER_STORAGE_BUFFER_STATIC,  ShaderStageVisibility::COMPUTE );

        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::ENV_PREFILTERED,         DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::ENV_IRRADIANCE,          DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::BRDF_LUT,                DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::WORLD_AO,                DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::SHADOW_SINGLE,           DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::SHADOW_LAYERED,          DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::SHADOW_CUBE,             DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::PROBE_DATA,              DescriptorSetBindingType::UNIFORM_BUFFER_DYNAMIC,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::SCENE_DATA,              DescriptorSetBindingType::UNIFORM_BUFFER_DYNAMIC,        ShaderStageVisibility::ALL );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::LIGHT_SHADOW,            DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC, ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::DECAL_RECORDS,           DescriptorSetBindingType::SHADER_STORAGE_BUFFER_DYNAMIC, ShaderStageVisibility::COMPUTE_AND_FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::CSM_CASTER_DEPTH,        DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::DECAL_COLOUR_ARRAY,     DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::DECAL_NORMAL_ARRAY,     DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
        ShaderProgram::RegisterSetLayoutBinding( PerFrameSlot::DECAL_SURFACE_ARRAY,    DescriptorSetBindingType::COMBINED_IMAGE_SAMPLER,        ShaderStageVisibility::FRAGMENT );
    }

    ErrorCode GFXDevice::initDescriptorSets()
    {
        RegisterDescriptorSetLayouts();

        _api->initDescriptorSets();

        return ShaderProgram::SubmitSetLayouts(*this);
    }

    void GFXDevice::GFXDescriptorSet::clear()
    {
        _impl._bindingCount = { 0u };
        _bindingOwners = {};
        _stableBindingRevisions = {};
        _materialRevision = 0u;
        dirty( true );
    }

    void GFXDevice::GFXDescriptorSet::update( const GFX::BindShaderResourcesCommand& command )
    {
        _materialRevision = command._resources != nullptr ? command._resources->_revision : 0u;
        if ( command._resources != nullptr )
        {
            for ( U8 i = 0u; i < command._resources->_bindings._bindingCount; ++i )
            {
                const auto& binding = command._resources->_bindings._bindings[i];
                update( command._usage, binding );
                if ( _bindingOwners[binding._slot] != command._resources )
                {
                    _bindingOwners[binding._slot] = command._resources;
                }
                _stableBindingRevisions[binding._slot] = command._resources->_revision;
            }
        }
        update( command._usage, command._set );
    }

    void GFXDevice::GFXDescriptorSet::update( const DescriptorSetUsage usage, const DescriptorSet& newBindingData )
    {
        for ( U8 i = 0u; i < newBindingData._bindingCount; ++i )
        {
            update( usage, newBindingData._bindings[i] );
        }
    }

    void GFXDevice::GFXDescriptorSet::update( const DescriptorSetUsage usage, const DescriptorSetBinding& newBindingData )
    {
        for ( U8 i = 0u; i < _impl._bindingCount; ++i )
        {
            DescriptorSetBinding& bindingEntry = _impl._bindings[i];

            if ( bindingEntry._slot != newBindingData._slot )
            {
                continue;
            }

            if ( bindingEntry != newBindingData )
            {
                DIVIDE_ASSERT( bindingEntry._data._type != DescriptorSetBindingType::COUNT &&
                               newBindingData._data._type != DescriptorSetBindingType::COUNT );

                DIVIDE_ASSERT( usage == DescriptorSetUsage::PER_DRAW || 
                               bindingEntry._data._type == newBindingData._data._type );

                _bindingOwners[newBindingData._slot].reset();
                _stableBindingRevisions[newBindingData._slot] = 0u;
                bindingEntry = newBindingData;
                dirty( true );
            }
                return;
        }

        DIVIDE_ASSERT( _impl._bindingCount < MAX_BINDINGS_PER_DESCRIPTOR_SET );
        _bindingOwners[newBindingData._slot].reset();
        _stableBindingRevisions[newBindingData._slot] = 0u;
        _impl._bindings[_impl._bindingCount++] = newBindingData;
        dirty( true );
    }

    void AccumulateGPUPassTimings( const std::span<const F32> timestampsMS, const std::span<const GPUPassTimingTable::Name> passNames, GPUPassTimingTable& table ) noexcept
    {
        if ( passNames.empty() || timestampsMS.size() < passNames.size() + 1u )
        {
            return;
        }

        for ( size_t i = 0u; i < passNames.size(); ++i )
        {
            const D64 durationMS = std::max( to_D64( timestampsMS[i + 1u] ) - to_D64( timestampsMS[i] ), 0.0 );

            size_t entry = 0u;
            while ( entry < table._entryCount && table._entries[entry]._name != passNames[i] )
            {
                ++entry;
            }

            if ( entry == table._entryCount )
            {
                if ( table._entryCount == table._entries.size() ) [[unlikely]]
                {
                    continue;
                }
                table._entries[entry]._name = passNames[i];
                table._entries[entry]._totalMS = 0.0;
                ++table._entryCount;
            }
            table._entries[entry]._totalMS += durationMS;
        }
        ++table._frameCount;
    }

    std::string_view NormalizeGPUScopeName( std::string_view scopeName ) noexcept
    {
        while ( !scopeName.empty() && (scopeName.front() == ' ' || scopeName.front() == '-') )
        {
            scopeName.remove_prefix( 1u );
        }

        const size_t paren = scopeName.find( " (" );
        const size_t bracket = scopeName.find( " [" );
        scopeName = scopeName.substr( 0u, std::min( paren, bracket ) );

        while ( !scopeName.empty() && scopeName.back() == ' ' )
        {
            scopeName.remove_suffix( 1u );
        }
        return scopeName;
    }

    void GFXDevice::writeGPUPassTimestamp( const GPUPassTimingTable::Name& name )
    {
        // The last slot is reserved for the closing timestamp written after the final command buffer.
        if ( _gpuScopeNames != nullptr && _gpuScopeNames->_count + 1u < GPU_PASS_TIMESTAMP_CAPACITY ) [[likely]]
        {
            _api->writePassTimestamp( _gpuScopeNames->_count );
            _gpuScopeNames->_names[_gpuScopeNames->_count++] = name;
        }
    }

    void GFXDevice::pushGPUScopeTimestamp( const std::string_view scopeName )
    {
        if ( _gpuScopeDepth < GPU_SCOPE_MAX_DEPTH ) [[likely]]
        {
            GPUPassTimingTable::Name& label = _gpuScopeStack[_gpuScopeDepth + 1u];
            label = _gpuScopeStack[0u];
            // Stay within the inline capacity: Str overflows to the heap.
            constexpr size_t MaxLabelLength = 63u;
            const std::string_view normalized = NormalizeGPUScopeName( scopeName );
            if ( label.size() + 1u < MaxLabelLength )
            {
                label.append( "/" );
                label.append( normalized.data(), std::min( normalized.size(), MaxLabelLength - label.size() ) );
            }
            if ( _gpuScopePendingPop )
            {
                _gpuScopePendingPop = false;
                // A repeated sibling scope (e.g. per-chunk culling) continues the previous one instead of spending
                // two more timestamps. Only barriers can separate them (see flushPendingGPUScopeTimestamp's caller).
                const bool repeatsLastScope = _gpuScopeNames != nullptr &&
                                              _gpuScopeNames->_count > 0u &&
                                              _gpuScopeNames->_names[_gpuScopeNames->_count - 1u] == label;
                if ( repeatsLastScope )
                {
                    ++_gpuScopeDepth;
                    return;
                }
                writeGPUScopeTimestamp( _gpuScopeStack[_gpuScopeDepth] );
            }
            writeGPUScopeTimestamp( label );
        }
        ++_gpuScopeDepth;
    }

    void GFXDevice::flushPendingGPUScopeTimestamp()
    {
        if ( _gpuScopePendingPop )
        {
            _gpuScopePendingPop = false;
            writeGPUScopeTimestamp( _gpuScopeStack[_gpuScopeDepth] );
        }
    }

    void GFXDevice::writeGPUScopeTimestamp( const GPUPassTimingTable::Name& name )
    {
        // Past this buffer's slot budget, the rest of its GPU time is attributed to the last timed scope.
        if ( _gpuScopeNames != nullptr && _gpuScopeNames->_count < _gpuScopeSlotLimit ) [[likely]]
        {
            writeGPUPassTimestamp( name );
        }
    }

    void GFXDevice::popGPUScopeTimestamp()
    {
        if ( _gpuScopeDepth == 0u ) [[unlikely]]
        {
            return;
        }
        --_gpuScopeDepth;
        // Time after a scope closes belongs to its parent (or to the command buffer itself at depth 0).
        // The parent's timestamp is deferred until the next non-barrier command so repeated siblings can merge.
        _gpuScopePendingPop = _gpuScopeDepth < GPU_SCOPE_MAX_DEPTH;
    }

    GFXDevice::GFXDevice( PlatformContext& context )
        : PlatformContextComponent( context )
        , FrameListener( "GFXDevice", context.kernel().frameListenerMgr(), 1u)
    {
        _queuedShadowSampleChange.fill( s_invalidQueueSampleCount );
    }

    GFXDevice::~GFXDevice()
    {
        closeRenderingAPI();
    }

    ErrorCode GFXDevice::createAPIInstance( const RenderAPI API )
    {
        DIVIDE_ASSERT( _api == nullptr, "GFXDevice error: initRenderingAPI called twice!" );

        ErrorCode err = ErrorCode::NO_ERR;
        switch ( API )
        {
            case RenderAPI::OpenGL:
            {
                _api = std::make_unique<GL_API>( *this );
            } break;
            case RenderAPI::Vulkan:
            {
                _api = std::make_unique<VK_API>( *this );
            } break;
            case RenderAPI::None:
            {
                _api = std::make_unique<NONE_API>( *this );
            } break;
            case RenderAPI::NRI_Vulkan:
            case RenderAPI::NRI_D3D12:
            case RenderAPI::NRI_D3D11:
            case RenderAPI::NRI_None:
            {
                _api = std::make_unique<NVIDIA_RENDER_INTERFACE_API>( *this, API );
            } break;
            default:
                err = ErrorCode::GFX_NON_SPECIFIED;
                break;
        };

        DIVIDE_ASSERT( _api != nullptr, LOCALE_STR( "ERROR_GFX_DEVICE_API" ) );
        renderAPI( API );

        return err;
    }

    ErrorCode GFXDevice::initRenderingAPI( const I32 argc, char** argv, const RenderAPI API )
    {
        ClearDebugMessages();

        ErrorCode hardwareState = createAPIInstance( API );
        Configuration& config = context().config();
        
        if ( hardwareState == ErrorCode::NO_ERR )
        {
            hardwareState = _api->initRenderingAPI( argc, argv, config );
        }

        if ( hardwareState != ErrorCode::NO_ERR )
        {
            return hardwareState;
        }

        if ( s_deviceInformation._maxTextureUnits <= 16 )
        {
            Console::errorfn( LOCALE_STR( "ERROR_INSUFFICIENT_TEXTURE_UNITS" ) );
            return ErrorCode::GFX_OLD_HARDWARE;
        }
        if ( to_base( AttribLocation::COUNT ) >= s_deviceInformation._maxVertAttributeBindings )
        {
            Console::errorfn( LOCALE_STR( "ERROR_INSUFFICIENT_ATTRIB_BINDS" ) );
            return ErrorCode::GFX_OLD_HARDWARE;
        }
        DIVIDE_GPU_ASSERT( Config::MAX_CLIP_DISTANCES <= s_deviceInformation._maxClipDistances, "SDLWindowWrapper error: incorrect combination of clip and cull distance counts" );
        DIVIDE_GPU_ASSERT( Config::MAX_CULL_DISTANCES <= s_deviceInformation._maxCullDistances, "SDLWindowWrapper error: incorrect combination of clip and cull distance counts" );
        DIVIDE_GPU_ASSERT( Config::MAX_CULL_DISTANCES + Config::MAX_CLIP_DISTANCES <= s_deviceInformation._maxClipAndCullDistances, "SDLWindowWrapper error: incorrect combination of clip and cull distance counts" );

        for ( const RequiredComputeWorkgroup& group : REQUIRED_COMPUTE_WORKGROUPS )
        {
            if ( !SupportsComputeWorkgroup( s_deviceInformation, group._x, group._y, group._z ) )
            {
                Console::errorfn( LOCALE_STR( "ERROR_INSUFFICIENT_COMPUTE_WORKGROUP" ),
                                  group._shader, group._x, group._y, group._z,
                                  s_deviceInformation._maxWorkgroupSize[0], s_deviceInformation._maxWorkgroupSize[1], s_deviceInformation._maxWorkgroupSize[2],
                                  s_deviceInformation._maxWorkgroupInvocations );
                return ErrorCode::GFX_OLD_HARDWARE;
            }
        }

        _uniformUploadArena = std::make_unique<UniformUploadArena>( *this );
        _uniformUploadFailurePolicy = {};
        _rtPool = std::make_unique<GFXRTPool>( *this );

        const I32 configuredLightsPerCluster = config.rendering.numLightsPerCluster;
        const I32 numLightsPerCluster = ClusteredLighting::ResolveLightsPerCluster( configuredLightsPerCluster );
        if ( configuredLightsPerCluster == 0 )
        {
            Console::warnfn( LOCALE_STR( "WARN_ZERO_LIGHTS_PER_CLUSTER" ), numLightsPerCluster );
        }
        if ( numLightsPerCluster != configuredLightsPerCluster )
        {
            config.rendering.numLightsPerCluster = numLightsPerCluster;
            config.changed( true );
        }
        {
            Configuration::Rendering::Decals& decals = config.rendering.decals;
            const U8 decalsPerCluster = to_U8( Decals::ResolveDecalsPerCluster( decals.decalsPerCluster ) );
            const U16 visibleCap = to_U16( Decals::ResolveVisibleCap( decals.visibleCap ) );
            const U8 parallaxQuality = std::min( decals.parallaxQuality, U8{ 2u } );
            if ( decalsPerCluster != decals.decalsPerCluster || visibleCap != decals.visibleCap || parallaxQuality != decals.parallaxQuality )
            {
                decals.decalsPerCluster = decalsPerCluster;
                decals.visibleCap = visibleCap;
                decals.parallaxQuality = parallaxQuality;
                config.changed( true );
            }
        }
        const U16 reflectionProbeRes = to_U16( nextPOW2( CLAMPED( to_U32( config.rendering.reflectionProbeResolution ), 16u, 4096u ) - 1u ) );
        if ( reflectionProbeRes != config.rendering.reflectionProbeResolution )
        {
            config.rendering.reflectionProbeResolution = reflectionProbeRes;
            config.changed( true );
        }


        hardwareState = ShaderProgram::OnStartup( context() );
        if ( hardwareState == ErrorCode::NO_ERR )
        {
            hardwareState = initDescriptorSets();
        }

        return hardwareState;
    }

    void GFXDevice::updateSceneDescriptorSet( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        _sceneData->updateSceneDescriptorSet( bufferInOut, memCmdInOut );
    }

    void GFXDevice::resizeGPUBlocks( size_t targetSizeCam, size_t targetSizeCullCounter )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if ( targetSizeCam == 0u )
        {
            targetSizeCam = 1u;
        }
        if ( targetSizeCullCounter == 0u )
        {
            targetSizeCullCounter = 1u;
        }

        const bool resizeCamBuffer = _gfxBuffers.crtBuffers()._camDataBuffer == nullptr || _gfxBuffers.crtBuffers()._camDataBuffer->queueLength() != targetSizeCam;
        const bool resizeCullCounter = _gfxBuffers.crtBuffers()._cullCounter == nullptr || _gfxBuffers.crtBuffers()._cullCounter->queueLength() != targetSizeCullCounter;

        if ( !resizeCamBuffer && !resizeCullCounter )
        {
            return;
        }

        DIVIDE_GPU_ASSERT( ValidateGPUDataStructure(), "GFXDevice::resizeBlock: GPUBlock does not meet alignment requirements!");

        _gfxBuffers.reset( resizeCamBuffer, resizeCullCounter );

        if ( resizeCamBuffer )
        {
            ShaderBufferDescriptor bufferDescriptor = {};
            bufferDescriptor._elementCount = 1;
            bufferDescriptor._usageType = BufferUsageType::CONSTANT_BUFFER;
            bufferDescriptor._updateFrequency = BufferUpdateFrequency::OFTEN;
            bufferDescriptor._ringBufferLength = to_U16( targetSizeCam );
            bufferDescriptor._elementSize = sizeof( GFXShaderData::CamData );
            bufferDescriptor._initialData = { (Byte*)&_gpuBlock._camData, bufferDescriptor._elementSize };

            for ( U8 i = 0u; i < GFXBuffers::PER_FRAME_BUFFER_COUNT; ++i )
            {
                Util::StringFormatTo( bufferDescriptor._name, "DVD_GPU_CAM_DATA_{}", i );
                _gfxBuffers._perFrameBuffers[i]._camDataBuffer = newShaderBuffer( bufferDescriptor );
                _gfxBuffers._perFrameBuffers[i]._camBufferWriteRanges.clear();
            }
        }

        if ( resizeCullCounter )
        {
            // Atomic counter for occlusion culling
            ShaderBufferDescriptor bufferDescriptor = {};
            bufferDescriptor._elementCount = 1;
            bufferDescriptor._ringBufferLength = to_U16( targetSizeCullCounter );
            bufferDescriptor._elementSize = 4 * sizeof( U32 );
            bufferDescriptor._usageType = BufferUsageType::UNBOUND_BUFFER;
            bufferDescriptor._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
            bufferDescriptor._hostVisible = true;
            bufferDescriptor._initialData = { (bufferPtr)&VECTOR4_ZERO._v[0], 4 * sizeof( U32 ) };
            for ( U8 i = 0u; i < GFXBuffers::PER_FRAME_BUFFER_COUNT; ++i )
            {
                Util::StringFormatTo( bufferDescriptor._name, "CULL_COUNTER_{}", i );
                _gfxBuffers._perFrameBuffers[i]._cullCounter = newShaderBuffer( bufferDescriptor );
                ShaderBuffer& counter = *_gfxBuffers._perFrameBuffers[i]._cullCounter;
                _gfxBuffers._perFrameBuffers[i]._cullCounterReadbacks.reset( counter.queueLength() );
                for ( U16 slot = 0u; slot < counter.queueLength(); ++slot )
                {
                    const BufferLock lock = counter.clearData( { 0u, 1u } );
                    DIVIDE_UNUSED( lock );
                    counter.incQueue();
                }
            }
        }
        _gpuBlock._camNeedsUpload = true;
    }

    ErrorCode GFXDevice::postInitRenderingAPI( const vec2<U16> renderResolution )
    {
        std::atomic_uint loadTasks = 0;
        const Configuration& config = context().config();

        IMPrimitive::InitStaticData();
        ShaderProgram::InitStaticData();
        ShaderCache::PruneStaleVariantsAsync( context() );
        Texture::OnStartup();
        RenderPassExecutor::OnStartup( *this );

        resizeGPUBlocks( TargetBufferSizeCam, Config::MAX_FRAMES_IN_FLIGHT + 1u );

        _shaderComputeQueue = std::make_unique<ShaderComputeQueue>();

        _defaultStateNoDepthTest._depthTestEnabled = false;

        _state2DRendering._cullMode = CullMode::NONE;
        _state2DRendering._depthTestEnabled = false;

        _stateDepthOnlyRendering._colourWrite.i = 0u;
        _stateDepthOnlyRendering._zFunc = ComparisonFunction::ALWAYS;

        // We need to create all of our attachments for the default render targets
        // Start with the screen render target: Try a half float, multisampled
        // buffer (MSAA + HDR rendering if possible)

        SamplerDescriptor defaultSampler = {};
        defaultSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        defaultSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        defaultSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        defaultSampler._minFilter = TextureFilter::NEAREST;
        defaultSampler._magFilter = TextureFilter::NEAREST;
        defaultSampler._mipSampling = TextureMipSampling::NONE;
        defaultSampler._anisotropyLevel = 0u;

        SamplerDescriptor defaultSamplerMips = {};
        defaultSamplerMips._wrapU = TextureWrap::CLAMP_TO_EDGE;
        defaultSamplerMips._wrapV = TextureWrap::CLAMP_TO_EDGE;
        defaultSamplerMips._wrapW = TextureWrap::CLAMP_TO_EDGE;
        defaultSamplerMips._anisotropyLevel = 0u;

        //PrePass
        TextureDescriptor depthDescriptor{};
        depthDescriptor._dataType = GFXDataFormat::FLOAT_32;
        depthDescriptor._baseFormat = GFXImageFormat::RED;
        depthDescriptor._packing = GFXImagePacking::DEPTH_STENCIL;
        depthDescriptor._mipMappingState = MipMappingState::OFF;

        TextureDescriptor velocityDescriptor{};
        velocityDescriptor._dataType = GFXDataFormat::FLOAT_16;
        velocityDescriptor._baseFormat = GFXImageFormat::RG;
        velocityDescriptor._packing = GFXImagePacking::UNNORMALIZED;
        velocityDescriptor._mipMappingState = MipMappingState::OFF;

        STUBBED( "ToDo: Prevent local shadow leaks when the camera prepass misses an edge-on, hidden or off-screen blocker." );
        //RG - packed normal, B - roughness, A - local caster view depth (zero for non-casters)
        TextureDescriptor normalsDescriptor{};
        normalsDescriptor._dataType = GFXDataFormat::FLOAT_16;
        normalsDescriptor._packing = GFXImagePacking::UNNORMALIZED;
        normalsDescriptor._mipMappingState =  MipMappingState::OFF;

        //MainPass
        TextureDescriptor screenDescriptor{};
        screenDescriptor._dataType = GFXDataFormat::FLOAT_16;
        screenDescriptor._packing = GFXImagePacking::UNNORMALIZED;
        screenDescriptor._mipMappingState = MipMappingState::OFF;
        AddImageUsageFlag( screenDescriptor, ImageUsage::SHADER_READ);

        // Normal, Previous and MSAA
        {
            InternalRTAttachmentDescriptors attachments
            {
                InternalRTAttachmentDescriptor{ screenDescriptor,   defaultSampler, RTAttachmentType::COLOUR, ScreenTargets::ALBEDO },
                InternalRTAttachmentDescriptor{ velocityDescriptor, defaultSampler, RTAttachmentType::COLOUR, ScreenTargets::VELOCITY },
                InternalRTAttachmentDescriptor{ normalsDescriptor,  defaultSampler, RTAttachmentType::COLOUR, ScreenTargets::NORMALS, false },
                InternalRTAttachmentDescriptor{ depthDescriptor,    defaultSampler, RTAttachmentType::DEPTH_STENCIL, RTColourAttachmentSlot::SLOT_0 }
            };

            RenderTargetDescriptor screenDesc = {};
            screenDesc._resolution = renderResolution;
            screenDesc._attachments = attachments;
            screenDesc._msaaSamples = config.rendering.MSAASamples;
            screenDesc._name = "Screen";
            RenderTargetNames::SCREEN = _rtPool->allocateRT(screenDesc)._targetID;
            _rtPool->getRenderTarget( RenderTargetNames::SCREEN )->allowSkippedDraws( true );

            auto& screenAttachment = attachments[to_base( ScreenTargets::ALBEDO )];
            screenAttachment._texDescriptor._mipMappingState = MipMappingState::MANUAL;
            AddImageUsageFlag( screenAttachment._texDescriptor, ImageUsage::SHADER_READ);
            screenAttachment._sampler = defaultSamplerMips;
            screenDesc._msaaSamples = 0u;
            screenDesc._attachments = { screenAttachment };

            for ( U8 player = 0u; player < Config::MAX_LOCAL_PLAYER_COUNT; ++player )
            {
                screenDesc._name = Util::StringFormat( "Screen Prev {}", player );
                RenderTargetNames::SCREEN_PREV[player] = _rtPool->allocateRT( screenDesc )._targetID;
            }

            screenDesc._name = "Screen Blur";
            RenderTargetNames::UTILS.BLUR  = _rtPool->allocateRT( screenDesc )._targetID;

            auto& normalAttachment = attachments[to_base( ScreenTargets::NORMALS )];
            normalAttachment._slot = RTColourAttachmentSlot::SLOT_0;
            normalAttachment._texDescriptor._mipMappingState = MipMappingState::OFF ;
            AddImageUsageFlag( normalAttachment._texDescriptor, ImageUsage::SHADER_READ );
            normalAttachment._sampler = defaultSampler;
            screenDesc._msaaSamples = 0u;
            screenDesc._name = "Normals Resolved";
            screenDesc._attachments = { normalAttachment };
            RenderTargetNames::NORMALS_RESOLVED = _rtPool->allocateRT( screenDesc )._targetID;
        }
        {
            SamplerDescriptor samplerBackBuffer = {};
            samplerBackBuffer._wrapU = TextureWrap::CLAMP_TO_EDGE;
            samplerBackBuffer._wrapV = TextureWrap::CLAMP_TO_EDGE;
            samplerBackBuffer._wrapW = TextureWrap::CLAMP_TO_EDGE;
            samplerBackBuffer._minFilter = TextureFilter::LINEAR;
            samplerBackBuffer._magFilter = TextureFilter::LINEAR;
            samplerBackBuffer._mipSampling = TextureMipSampling::NONE;
            samplerBackBuffer._anisotropyLevel = 0u;

            // This could've been RGB, but Vulkan doesn't seem to support VK_FORMAT_R8G8B8_UNORM in this situation, so ... well ... whatever.
            // This will contain the final tonemapped (linear) image plus UI overlays. Storing it as sRGB spends the 8 bits perceptually
            // (hardware encodes on write and decodes on read) which avoids banding in dark gradients. Blending still happens in linear space.
            // Unless we desire HDR output, RGBA8 here is fine as anything else will require changes to the swapchain images!
            TextureDescriptor backBufferDescriptor{};
            backBufferDescriptor._packing = GFXImagePacking::NORMALIZED_SRGB;
            backBufferDescriptor._mipMappingState = MipMappingState::OFF;
            AddImageUsageFlag( backBufferDescriptor, ImageUsage::SHADER_READ );
            InternalRTAttachmentDescriptors attachments
            {
                InternalRTAttachmentDescriptor{ backBufferDescriptor, samplerBackBuffer, RTAttachmentType::COLOUR, ScreenTargets::ALBEDO },
            };

            RenderTargetDescriptor screenDesc = {};
            screenDesc._resolution = renderResolution;
            screenDesc._attachments = attachments;
            screenDesc._msaaSamples = 0u;
            screenDesc._name = "BackBuffer";
            RenderTargetNames::BACK_BUFFER = _rtPool->allocateRT( screenDesc )._targetID;
        }
        {
            // Need bilinear filtering with edge clamping for down/up sampling
            // No mip sampling as we handle this manually
            SamplerDescriptor bloomSampler{};

            bloomSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
            bloomSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
            bloomSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
            bloomSampler._minFilter = TextureFilter::LINEAR;
            bloomSampler._magFilter = TextureFilter::LINEAR;
            bloomSampler._mipSampling = TextureMipSampling::NONE;

            // Use a floating point RGB mip-chain for down/up sampling
            TextureDescriptor bloomDescriptor{};
            bloomDescriptor._dataType = GFXDataFormat::FLOAT_16;
            bloomDescriptor._packing = GFXImagePacking::RGB_111110F;
            bloomDescriptor._baseFormat = GFXImageFormat::RGB;
            bloomDescriptor._mipMappingState = MipMappingState::MANUAL;

            RenderTargetDescriptor bloomDesc = {};
            bloomDesc._attachments =
            {
                InternalRTAttachmentDescriptor{ bloomDescriptor, bloomSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0}
            };

            bloomDesc._name = "Bloom Result";
            bloomDesc._resolution = renderResolution * 0.5f;
            bloomDesc._msaaSamples = 0u;
            RenderTargetNames::BLOOM_RESULT = _rtPool->allocateRT( bloomDesc )._targetID;
        }
        {
            SamplerDescriptor godRaysSampler{};
            godRaysSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
            godRaysSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
            godRaysSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
            godRaysSampler._minFilter = TextureFilter::LINEAR;
            godRaysSampler._magFilter = TextureFilter::LINEAR;
            godRaysSampler._mipSampling = TextureMipSampling::NONE;

            TextureDescriptor godRaysDescriptor{};
            godRaysDescriptor._dataType = GFXDataFormat::FLOAT_16;
            godRaysDescriptor._packing = GFXImagePacking::RGB_111110F;
            godRaysDescriptor._baseFormat = GFXImageFormat::RGB;
            godRaysDescriptor._mipMappingState = MipMappingState::OFF;

            RenderTargetDescriptor godRaysDesc = {};
            godRaysDesc._attachments =
            {
                InternalRTAttachmentDescriptor{ godRaysDescriptor, godRaysSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0}
            };

            godRaysDesc._name = "God Rays Result";
            godRaysDesc._resolution = renderResolution * 0.5f;
            godRaysDesc._msaaSamples = 0u;
            RenderTargetNames::GOD_RAYS_RESULT = _rtPool->allocateRT( godRaysDesc )._targetID;
        }
        {
            TextureDescriptor ssaoDescriptor{};
            ssaoDescriptor._dataType = GFXDataFormat::FLOAT_16;
            ssaoDescriptor._baseFormat = GFXImageFormat::RED;
            ssaoDescriptor._packing = GFXImagePacking::UNNORMALIZED;
            ssaoDescriptor._mipMappingState = MipMappingState::OFF;

            RenderTargetDescriptor ssaoDesc = {};
            ssaoDesc._attachments = 
            {
                InternalRTAttachmentDescriptor{ ssaoDescriptor, defaultSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0}
            };

            ssaoDesc._name = "SSAO Result";
            ssaoDesc._resolution = renderResolution;
            ssaoDesc._msaaSamples = 0u;
            RenderTargetNames::SSAO_RESULT = _rtPool->allocateRT( ssaoDesc )._targetID;
        }
        {
            TextureDescriptor ssrDescriptor{};
            ssrDescriptor._dataType = GFXDataFormat::FLOAT_16;
            ssrDescriptor._packing = GFXImagePacking::UNNORMALIZED;
            ssrDescriptor._mipMappingState = MipMappingState::OFF;

            RenderTargetDescriptor ssrResultDesc = {};
            ssrResultDesc._attachments = 
            {
                InternalRTAttachmentDescriptor{ ssrDescriptor, defaultSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 }
            };

            ssrResultDesc._name = "SSR Result";
            ssrResultDesc._resolution = renderResolution;
            ssrResultDesc._msaaSamples = 0u;
            RenderTargetNames::SSR_RESULT = _rtPool->allocateRT( ssrResultDesc )._targetID;

        }
        const U32 reflectRes = nextPOW2( CLAMPED( to_U32( config.rendering.reflectionPlaneResolution ), 16u, 4096u ) - 1u );
        const U32 refractRes = nextPOW2( CLAMPED( to_U32( config.rendering.reflectionPlaneResolution ), 16u, 4096u ) - 1u );

        TextureDescriptor hiZDescriptor{};
        hiZDescriptor._dataType = GFXDataFormat::FLOAT_32;
        hiZDescriptor._baseFormat = GFXImageFormat::RED;
        hiZDescriptor._packing = GFXImagePacking::UNNORMALIZED;
        hiZDescriptor._mipMappingState = MipMappingState::MANUAL;
        AddImageUsageFlag( hiZDescriptor, ImageUsage::SHADER_WRITE );

        SamplerDescriptor hiZSampler = {};
        hiZSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        hiZSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        hiZSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        hiZSampler._anisotropyLevel = 0u;
        hiZSampler._magFilter = TextureFilter::NEAREST;
        hiZSampler._minFilter = TextureFilter::NEAREST;
        hiZSampler._mipSampling = TextureMipSampling::NEAREST;
        hiZSampler._lod._min = 0.f;

        RenderTargetDescriptor hizRTDesc = {};
        hizRTDesc._attachments =
        {
            InternalRTAttachmentDescriptor{ hiZDescriptor, hiZSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 },
        };
        {
            hizRTDesc._name = "HiZ";
            hizRTDesc._resolution = renderResolution;
            RenderTargetNames::UTILS.HI_Z = _rtPool->allocateRT( hizRTDesc )._targetID;

            // Hi-Z's base level is dilated for culling, so temporal effects need the original depth separately.
            TextureDescriptor previousDepthDescriptor = hiZDescriptor;
            previousDepthDescriptor._mipMappingState = MipMappingState::OFF;

            RenderTargetDescriptor previousDepthRTDesc = {};
            previousDepthRTDesc._attachments =
            {
                InternalRTAttachmentDescriptor{ previousDepthDescriptor, hiZSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 }
            };
            previousDepthRTDesc._resolution = renderResolution;
            for ( U8 player = 0u; player < Config::MAX_LOCAL_PLAYER_COUNT; ++player )
            {
                previousDepthRTDesc._name = Util::StringFormat( "Previous Depth {}", player );
                RenderTargetNames::PREVIOUS_DEPTH[player] = _rtPool->allocateRT( previousDepthRTDesc )._targetID;
            }

            hizRTDesc._resolution.set( reflectRes, reflectRes );
            hizRTDesc._name = "HiZ_Reflect";
            RenderTargetNames::REFLECT::UTILS.HI_Z = _rtPool->allocateRT( hizRTDesc )._targetID;

            hizRTDesc._resolution.set(refractRes, refractRes);
            hizRTDesc._name = "HiZ_Refract";
            RenderTargetNames::REFRACT::UTILS.HI_Z = _rtPool->allocateRT(hizRTDesc)._targetID;
        }

        // Reflection Targets
        SamplerDescriptor reflectionSampler = {};
        reflectionSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        reflectionSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        reflectionSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        reflectionSampler._minFilter = TextureFilter::LINEAR;
        reflectionSampler._magFilter = TextureFilter::LINEAR;
        reflectionSampler._mipSampling = TextureMipSampling::NONE;
        {
            // Reflections/refractions hold lit (HDR, linear) scene colour that gets composited back into the HDR scene, so use a float format
            // to avoid clamping highlights to 1.0 and banding in dark areas.
            TextureDescriptor environmentDescriptorPlanar{};
            environmentDescriptorPlanar._dataType = GFXDataFormat::FLOAT_16;
            environmentDescriptorPlanar._packing = GFXImagePacking::UNNORMALIZED;
            environmentDescriptorPlanar._mipMappingState = MipMappingState::MANUAL;

            TextureDescriptor depthDescriptorPlanar{};
            depthDescriptorPlanar._dataType = GFXDataFormat::UNSIGNED_INT;
            depthDescriptorPlanar._baseFormat = GFXImageFormat::RED;
            depthDescriptorPlanar._packing = GFXImagePacking::DEPTH;
            depthDescriptorPlanar._mipMappingState = MipMappingState::OFF;

            {
                RenderTargetDescriptor refDesc = {};
                refDesc._attachments = 
                {
                    InternalRTAttachmentDescriptor{ environmentDescriptorPlanar, reflectionSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 },
                    InternalRTAttachmentDescriptor{ depthDescriptorPlanar,       reflectionSampler, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0 },
                };

                refDesc._resolution = vec2<U16>( reflectRes );
                for ( U32 i = 0; i < Config::MAX_REFLECTIVE_PLANAR_NODES_IN_VIEW; ++i )
                {
                    Util::StringFormatTo( refDesc._name, "Reflection_Planar_{}", i );
                    RenderTargetNames::REFLECT::PLANAR[i] = _rtPool->allocateRT( refDesc )._targetID;
                    _rtPool->getRenderTarget( RenderTargetNames::REFLECT::PLANAR[i] )->allowSkippedDraws( true );
                }

                // Water writes its foam edge into the refraction colour's alpha channel from a compute pass
                TextureDescriptor refractionDescriptorPlanar = environmentDescriptorPlanar;
                AddImageUsageFlag( refractionDescriptorPlanar, ImageUsage::SHADER_WRITE );
                refDesc._attachments =
                {
                    InternalRTAttachmentDescriptor{ refractionDescriptorPlanar, reflectionSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 },
                    InternalRTAttachmentDescriptor{ depthDescriptorPlanar,      reflectionSampler, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0 },
                };

                refDesc._resolution = vec2<U16>(refractRes);
                for ( U32 i = 0; i < Config::MAX_REFRACTIVE_PLANAR_NODES_IN_VIEW; ++i )
                {
                    Util::StringFormatTo( refDesc._name, "Refraction_Planar_{}", i );
                    RenderTargetNames::REFRACT::PLANAR[i] = _rtPool->allocateRT( refDesc )._targetID;
                    _rtPool->getRenderTarget( RenderTargetNames::REFRACT::PLANAR[i] )->allowSkippedDraws( true );
                }

                environmentDescriptorPlanar._mipMappingState = MipMappingState::OFF;
                refDesc._attachments =
                {//skip depth
                    InternalRTAttachmentDescriptor{ environmentDescriptorPlanar, reflectionSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 }
                };

                refDesc._name = "Reflection_blur";
                refDesc._resolution = vec2<U16>(reflectRes);
                RenderTargetNames::REFLECT::UTILS.BLUR = _rtPool->allocateRT(refDesc)._targetID;

                refDesc._resolution = vec2<U16>(refractRes);
                refDesc._name = "Refraction_blur";
                RenderTargetNames::REFRACT::UTILS.BLUR = _rtPool->allocateRT(refDesc)._targetID;
            }
        }
        {
            TextureDescriptor environmentDescriptorCube{};
            environmentDescriptorCube._texType = TextureType::TEXTURE_CUBE_ARRAY;
            environmentDescriptorCube._dataType = GFXDataFormat::FLOAT_16;
            environmentDescriptorCube._packing = GFXImagePacking::UNNORMALIZED;
            environmentDescriptorCube._mipMappingState = MipMappingState::OFF;

            TextureDescriptor depthDescriptorCube{};
            depthDescriptorCube._texType = TextureType::TEXTURE_CUBE_ARRAY;
            depthDescriptorCube._dataType = GFXDataFormat::UNSIGNED_INT;
            depthDescriptorCube._baseFormat = GFXImageFormat::RED;
            depthDescriptorCube._packing = GFXImagePacking::DEPTH;

            depthDescriptorCube._mipMappingState = MipMappingState::OFF;

            RenderTargetDescriptor refDesc = {};
            refDesc._attachments =
            {
                InternalRTAttachmentDescriptor{ environmentDescriptorCube, reflectionSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 },
                InternalRTAttachmentDescriptor{ depthDescriptorCube,       reflectionSampler, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0 },
            };

            refDesc._resolution = vec2<U16>(reflectRes);
            for (U32 i = 0; i < Config::MAX_REFLECTIVE_CUBE_NODES_IN_VIEW; ++i)
            {
                Util::StringFormatTo(refDesc._name, "Reflection_Cube_{}", i);
                RenderTargetNames::REFLECT::CUBE[i] = _rtPool->allocateRT(refDesc)._targetID;
                _rtPool->getRenderTarget( RenderTargetNames::REFLECT::CUBE[i] )->allowSkippedDraws( true );
            }

            refDesc._resolution = vec2<U16>(refractRes);
            for (U32 i = 0; i < Config::MAX_REFRACTIVE_CUBE_NODES_IN_VIEW; ++i)
            {
                Util::StringFormatTo(refDesc._name, "Refraction_Cube_{}", i);
                RenderTargetNames::REFRACT::CUBE[i] = _rtPool->allocateRT(refDesc)._targetID;
                _rtPool->getRenderTarget( RenderTargetNames::REFRACT::CUBE[i] )->allowSkippedDraws( true );
            }
        }
        {
            SamplerDescriptor accumulationSampler = {};
            accumulationSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
            accumulationSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
            accumulationSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
            accumulationSampler._minFilter = TextureFilter::NEAREST;
            accumulationSampler._magFilter = TextureFilter::NEAREST;
            accumulationSampler._mipSampling = TextureMipSampling::NONE;

            TextureDescriptor accumulationDescriptor{};
            accumulationDescriptor._dataType = GFXDataFormat::FLOAT_16;
            accumulationDescriptor._packing = GFXImagePacking::UNNORMALIZED;
            accumulationDescriptor._mipMappingState = MipMappingState::OFF;

            InternalRTAttachmentDescriptors oitAttachments
            {
                InternalRTAttachmentDescriptor{ accumulationDescriptor, accumulationSampler, RTAttachmentType::COLOUR, ScreenTargets::ACCUMULATION, false },
                InternalRTAttachmentDescriptor{ normalsDescriptor,      accumulationSampler, RTAttachmentType::COLOUR, ScreenTargets::NORMALS, false },
            };

            RenderTargetDescriptor oitDesc = {};
            oitDesc._attachments = oitAttachments;

            {
                const RenderTarget* screenTarget    = _rtPool->getRenderTarget( RenderTargetNames::SCREEN );
                RTAttachment* screenAttachment      = screenTarget->getAttachment( RTAttachmentType::COLOUR, ScreenTargets::ALBEDO );
                RTAttachment* screenDepthAttachment = screenTarget->getAttachment( RTAttachmentType::DEPTH );

                ExternalRTAttachmentDescriptors externalAttachments
                {
                    ExternalRTAttachmentDescriptor{ screenAttachment,  screenAttachment->_descriptor._sampler, RTAttachmentType::COLOUR, ScreenTargets::MODULATE },
                    ExternalRTAttachmentDescriptor{ screenDepthAttachment, screenDepthAttachment->_descriptor._sampler, RTAttachmentType::DEPTH_STENCIL, RTColourAttachmentSlot::SLOT_0, false }
                };

                oitDesc._name = "OIT";
                oitDesc._resolution = renderResolution;
                oitDesc._externalAttachments = externalAttachments;
                oitDesc._msaaSamples = config.rendering.MSAASamples;
                RenderTargetNames::OIT = _rtPool->allocateRT( oitDesc )._targetID;
                _rtPool->getRenderTarget( RenderTargetNames::OIT )->allowSkippedDraws( true );
            }
            {

                oitDesc._msaaSamples = 0;
                oitDesc._resolution = vec2<U16>(reflectRes);
                for ( U16 i = 0u; i < Config::MAX_REFLECTIVE_PLANAR_NODES_IN_VIEW; ++i )
                {
                    const RenderTarget* reflectTarget = _rtPool->getRenderTarget( RenderTargetNames::REFLECT::PLANAR[i] );
                    RTAttachment* screenAttachment = reflectTarget->getAttachment( RTAttachmentType::COLOUR );
                    RTAttachment* depthAttachment = reflectTarget->getAttachment( RTAttachmentType::DEPTH );

                    ExternalRTAttachmentDescriptors externalAttachments
                    {
                        ExternalRTAttachmentDescriptor{ screenAttachment, screenAttachment->_descriptor._sampler, RTAttachmentType::COLOUR, ScreenTargets::MODULATE },
                        ExternalRTAttachmentDescriptor{ depthAttachment,  depthAttachment->_descriptor._sampler, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0 }
                    };

                    Util::StringFormatTo( oitDesc._name, "OIT_REFLECT_PLANAR_{}", i );
                    oitDesc._externalAttachments = externalAttachments;
                    RenderTargetNames::REFLECT::PLANAR_OIT[i] = _rtPool->allocateRT( oitDesc )._targetID;
                    _rtPool->getRenderTarget( RenderTargetNames::REFLECT::PLANAR_OIT[i] )->allowSkippedDraws( true );
                }

                oitDesc._resolution = vec2<U16>(refractRes);
                for (U16 i = 0u; i < Config::MAX_REFRACTIVE_PLANAR_NODES_IN_VIEW; ++i)
                {
                    const RenderTarget* refractTarget = _rtPool->getRenderTarget(RenderTargetNames::REFRACT::PLANAR[i]);
                    RTAttachment* screenAttachment = refractTarget->getAttachment(RTAttachmentType::COLOUR);
                    RTAttachment* depthAttachment  = refractTarget->getAttachment(RTAttachmentType::DEPTH);

                    ExternalRTAttachmentDescriptors externalAttachments
                    {
                        ExternalRTAttachmentDescriptor{ screenAttachment, screenAttachment->_descriptor._sampler, RTAttachmentType::COLOUR, ScreenTargets::MODULATE },
                        ExternalRTAttachmentDescriptor{ depthAttachment,  depthAttachment->_descriptor._sampler, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0 }
                    };

                    Util::StringFormatTo(oitDesc._name, "OIT_REFRACT_PLANAR_{}", i);
                    oitDesc._externalAttachments = externalAttachments;
                    RenderTargetNames::REFRACT::PLANAR_OIT[i] = _rtPool->allocateRT(oitDesc)._targetID;
                    _rtPool->getRenderTarget( RenderTargetNames::REFRACT::PLANAR_OIT[i] )->allowSkippedDraws( true );
                }
            }
        }
        const D64 startupShadersBeginUS = Time::App::ElapsedMicroseconds();
        {
            ShaderModuleDescriptor compModule = {};
            compModule._moduleType = ShaderType::COMPUTE;
            compModule._defines.emplace_back( Util::StringFormat( "LOCAL_SIZE {}", DEPTH_REDUCE_LOCAL_SIZE ) );
            compModule._defines.emplace_back( "imageSizeIn PushData0[0].xy");
            compModule._defines.emplace_back( "imageSizeOut PushData0[0].zw");
            compModule._defines.emplace_back( "isBaseLevel (uint(PushData0[1].x) == 1u)");

            compModule._sourceFile = "HiZConstruct.glsl";

            ShaderProgramDescriptor shaderDescriptor = {};
            shaderDescriptor._modules.push_back( compModule );

            // Initialize our HierarchicalZ construction shader (takes a depth attachment and down-samples it for every mip level)
            ResourceDescriptor<ShaderProgram> descriptor1( "HiZConstruct", shaderDescriptor );
            descriptor1.waitForReady( false );
            _hIZConstructProgram = CreateResource( descriptor1, loadTasks );

            PipelineDescriptor pipelineDesc{};
            pipelineDesc._shaderProgramHandle = _hIZConstructProgram;
            pipelineDesc._primitiveTopology = PrimitiveTopology::COMPUTE;
            pipelineDesc._stateBlock = getNoDepthTestBlock();
            _hIZPipeline = newPipeline( pipelineDesc );
        }
        {
            ShaderModuleDescriptor compModule = {};
            compModule._moduleType = ShaderType::COMPUTE;
            compModule._defines.emplace_back( Util::StringFormat( "WORK_GROUP_SIZE {}", GROUP_SIZE_AABB ) );
            compModule._sourceFile = "HiZOcclusionCull.glsl";

            ShaderProgramDescriptor shaderDescriptor = {};
            shaderDescriptor._modules.push_back( compModule );

            ResourceDescriptor<ShaderProgram> descriptor2( "HiZOcclusionCull", shaderDescriptor );
            descriptor2.waitForReady( false );

            _hIZCullProgram = CreateResource( descriptor2, loadTasks );

            PipelineDescriptor pipelineDescriptor = {};
            pipelineDescriptor._shaderProgramHandle = _hIZCullProgram;
            pipelineDescriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
            _hIZCullPipeline = newPipeline( pipelineDescriptor );
        }
        {
            ShaderModuleDescriptor compModule = {};
            compModule._moduleType = ShaderType::COMPUTE;
            compModule._defines.emplace_back( Util::StringFormat( "WORK_GROUP_SIZE {}", INSTANCE_COUNT_PATCH_GROUP_SIZE ) );
            compModule._sourceFile = "instanceCountPatch.glsl";

            ShaderProgramDescriptor shaderDescriptor = {};
            shaderDescriptor._modules.push_back( compModule );

            ResourceDescriptor<ShaderProgram> descriptor( "InstanceCountPatch", shaderDescriptor );
            descriptor.waitForReady( false );
            _instanceCountPatchProgram = CreateResource( descriptor, loadTasks );

            PipelineDescriptor pipelineDescriptor = {};
            pipelineDescriptor._shaderProgramHandle = _instanceCountPatchProgram;
            pipelineDescriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
            _instanceCountPatchPipeline = newPipeline( pipelineDescriptor );
        }
        {
            ShaderModuleDescriptor vertModule = {};
            vertModule._moduleType = ShaderType::VERTEX;
            vertModule._sourceFile = "baseVertexShaders.glsl";
            vertModule._variant = "FullScreenQuad";

            ShaderModuleDescriptor fragModule = {};
            fragModule._moduleType = ShaderType::FRAGMENT;
            fragModule._sourceFile = "fbPreview.glsl";

            ShaderProgramDescriptor shaderDescriptor = {};
            shaderDescriptor._modules.push_back( vertModule );
            shaderDescriptor._modules.push_back( fragModule );

            ResourceDescriptor<ShaderProgram> previewRTShader( "fbPreview", shaderDescriptor );
            previewRTShader.waitForReady( false );

            _renderTargetDraw = CreateResource( previewRTShader, loadTasks );
            _previewRenderTargetColour = _renderTargetDraw;
        }
        {
            ShaderModuleDescriptor vertModule = {};
            vertModule._moduleType = ShaderType::VERTEX;
            vertModule._sourceFile = "baseVertexShaders.glsl";
            vertModule._variant = "FullScreenQuad";

            ShaderModuleDescriptor fragModule = {};
            fragModule._moduleType = ShaderType::FRAGMENT;
            fragModule._sourceFile = "fbPreview.glsl";
            fragModule._variant = "LinearDepth";

            ShaderProgramDescriptor shaderDescriptor = {};
            shaderDescriptor._modules.push_back( vertModule );
            shaderDescriptor._modules.push_back( fragModule );

            ResourceDescriptor<ShaderProgram> previewDepth( "fbPreviewLinearDepth", shaderDescriptor );
            previewDepth.waitForReady( false );
            _previewDepthMapShader = CreateResource( previewDepth, loadTasks );

            shaderDescriptor._modules.back()._variant = "LinearDepth.ScenePlanes";
            ResourceDescriptor<ShaderProgram> previewReflectionRefractionDepth( "fbPreviewLinearDepthScenePlanes", shaderDescriptor );
            previewReflectionRefractionDepth.waitForReady( false );
            _previewRenderTargetDepth = CreateResource( previewReflectionRefractionDepth, loadTasks );
        }
        ShaderModuleDescriptor blurVertModule = {};
        blurVertModule._moduleType = ShaderType::VERTEX;
        blurVertModule._sourceFile = "baseVertexShaders.glsl";
        blurVertModule._variant = "FullScreenQuad";
        {
            ShaderModuleDescriptor fragModule = {};
            fragModule._moduleType = ShaderType::FRAGMENT;
            fragModule._sourceFile = "blur.glsl";
            fragModule._variant = "Generic";
            fragModule._defines.emplace_back("layer uint(PushData0[0].x)" );
            fragModule._defines.emplace_back("size PushData0[0].yz");
            fragModule._defines.emplace_back("kernelSize int(PushData0[0].w)");
            fragModule._defines.emplace_back("verticalBlur uint(PushData0[1].x)");
            {
                ShaderProgramDescriptor shaderDescriptorSingle = {};
                shaderDescriptorSingle._modules.push_back( blurVertModule );
                shaderDescriptorSingle._modules.push_back( fragModule );

                ResourceDescriptor<ShaderProgram> blur( "BoxBlur_Single", shaderDescriptorSingle );
                blur.waitForReady( false );
                _blurBoxShaderSingle = CreateResource( blur, loadTasks );

                PipelineDescriptor pipelineDescriptor;
                pipelineDescriptor._stateBlock = get2DStateBlock();
                pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
                pipelineDescriptor._shaderProgramHandle = _blurBoxShaderSingle;
                _blurBoxPipelineSingleCmd._pipeline = newPipeline( pipelineDescriptor );
            }
            {
                ShaderProgramDescriptor shaderDescriptorLayered = {};
                shaderDescriptorLayered._modules.push_back( blurVertModule );
                shaderDescriptorLayered._modules.push_back( fragModule );
                shaderDescriptorLayered._modules.back()._variant += ".Layered";
                shaderDescriptorLayered._modules.back()._defines.emplace_back( "LAYERED" );

                ResourceDescriptor<ShaderProgram> blur( "BoxBlur_Layered", shaderDescriptorLayered );
                blur.waitForReady( false );
                _blurBoxShaderLayered = CreateResource( blur, loadTasks );

                PipelineDescriptor pipelineDescriptor;
                pipelineDescriptor._stateBlock = get2DStateBlock();
                pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
                pipelineDescriptor._shaderProgramHandle = _blurBoxShaderLayered;
                _blurBoxPipelineLayeredCmd._pipeline = newPipeline( pipelineDescriptor );
            }
        }
        {
            {
                ShaderModuleDescriptor geomModule = {};
                geomModule._moduleType = ShaderType::GEOMETRY;
                geomModule._sourceFile = "blur.glsl";
                geomModule._variant = "GaussBlur";

                geomModule._defines.emplace_back( "verticalBlur uint(PushData0[1].x)" );
                geomModule._defines.emplace_back( "layerCount int(PushData0[1].y)" );
                geomModule._defines.emplace_back( "layerOffsetRead int(PushData0[1].z)" );
                geomModule._defines.emplace_back( "layerOffsetWrite int(PushData0[1].w)" );

                ShaderModuleDescriptor fragModule = {};
                fragModule._moduleType = ShaderType::FRAGMENT;
                fragModule._sourceFile = "blur.glsl";
                fragModule._variant = "GaussBlur";

                {
                    ShaderProgramDescriptor shaderDescriptorSingle = {};
                    shaderDescriptorSingle._modules.push_back( blurVertModule );
                    shaderDescriptorSingle._modules.push_back( geomModule );
                    shaderDescriptorSingle._modules.push_back( fragModule );
                    shaderDescriptorSingle._globalDefines.emplace_back( "GS_MAX_INVOCATIONS 1" );

                    ResourceDescriptor<ShaderProgram> blur( "GaussBlur_Single", shaderDescriptorSingle );
                    blur.waitForReady( false );
                    _blurGaussianShaderSingle = CreateResource( blur, loadTasks );

                    PipelineDescriptor pipelineDescriptor;
                    pipelineDescriptor._stateBlock = get2DStateBlock();
                    pipelineDescriptor._shaderProgramHandle = _blurGaussianShaderSingle;
                    pipelineDescriptor._primitiveTopology = PrimitiveTopology::POINTS;
                    _blurGaussianPipelineSingleCmd._pipeline = newPipeline( pipelineDescriptor );
                }
                {
                    ShaderProgramDescriptor shaderDescriptorLayered = {};
                    shaderDescriptorLayered._modules.push_back( blurVertModule );
                    shaderDescriptorLayered._modules.push_back( geomModule );
                    shaderDescriptorLayered._modules.push_back( fragModule );
                    shaderDescriptorLayered._modules.back()._variant += ".Layered";
                    shaderDescriptorLayered._modules.back()._defines.emplace_back( "LAYERED" );
                    shaderDescriptorLayered._globalDefines.emplace_back( Util::StringFormat( "GS_MAX_INVOCATIONS {}", MAX_INVOCATIONS_BLUR_SHADER_LAYERED ) );

                    ResourceDescriptor<ShaderProgram> blur( "GaussBlur_Layered", shaderDescriptorLayered );
                    blur.waitForReady( false );
                    _blurGaussianShaderLayered = CreateResource( blur, loadTasks );

                    PipelineDescriptor pipelineDescriptor;
                    pipelineDescriptor._stateBlock = get2DStateBlock();
                    pipelineDescriptor._shaderProgramHandle = _blurGaussianShaderLayered;
                    pipelineDescriptor._primitiveTopology = PrimitiveTopology::POINTS;

                    _blurGaussianPipelineLayeredCmd._pipeline = newPipeline( pipelineDescriptor );
                }
            }
            // Create an immediate mode rendering shader that simulates the fixed function pipeline
            _imShaders = std::make_unique<ImShaders>( loadTasks );
        }
        {
            ShaderModuleDescriptor vertModule = {};
            vertModule._moduleType = ShaderType::VERTEX;
            vertModule._sourceFile = "baseVertexShaders.glsl";
            vertModule._variant = "FullScreenQuad";

            ShaderModuleDescriptor fragModule = {};
            fragModule._moduleType = ShaderType::FRAGMENT;
            fragModule._sourceFile = "display.glsl";
            fragModule._defines.emplace_back( "convertToSRGB uint(PushData0[0].x)" );
            fragModule._defines.emplace_back( "isUserInterface uint(PushData0[0].y)" );

            ShaderProgramDescriptor shaderDescriptor = {};
            shaderDescriptor._modules.push_back( vertModule );
            shaderDescriptor._modules.push_back( fragModule );

            {
                ResourceDescriptor<ShaderProgram> descriptor3( "display", shaderDescriptor );
                descriptor3.waitForReady( false );
                _displayShader = CreateResource( descriptor3, loadTasks );
            
                PipelineDescriptor pipelineDescriptor = {};
                pipelineDescriptor._stateBlock = get2DStateBlock();
                pipelineDescriptor._shaderProgramHandle = _displayShader;
                pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
                _drawFSTexturePipelineCmd._pipeline = newPipeline( pipelineDescriptor );

                BlendingSettings& blendState = pipelineDescriptor._blendStates._settings[0];
                blendState.enabled( true );
                // For render targets that start out transparent: blending into one leaves its colour multiplied by its alpha
                blendState.blendSrc( BlendProperty::ONE );
                blendState.blendDest( BlendProperty::INV_SRC_ALPHA );
                blendState.blendOp( BlendOperation::ADD );
                _drawFSTexturePipelineBlendCmd._pipeline = newPipeline( pipelineDescriptor );
            }
            {
                shaderDescriptor._modules.back()._defines.emplace_back( "DEPTH_ONLY" );
                ResourceDescriptor<ShaderProgram> descriptor3( "display_depth", shaderDescriptor );
                descriptor3.waitForReady( false );

                _depthShader = CreateResource( descriptor3, loadTasks );
                PipelineDescriptor pipelineDescriptor = {};
                pipelineDescriptor._stateBlock = _stateDepthOnlyRendering;
                pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
                pipelineDescriptor._shaderProgramHandle = _depthShader;

                _drawFSDepthPipelineCmd._pipeline = newPipeline( pipelineDescriptor );
            }
        }
        {
            RenderStateBlock primitiveStateBlock{};

            PipelineDescriptor pipelineDesc;
            pipelineDesc._primitiveTopology = PrimitiveTopology::TRIANGLES;
            pipelineDesc._shaderProgramHandle = _imShaders->imWorldShaderNoTexture();
            pipelineDesc._stateBlock = primitiveStateBlock;

            _debugGizmoPipeline = pipelineDesc;

            primitiveStateBlock._depthTestEnabled = false;
            pipelineDesc._stateBlock = primitiveStateBlock;
            _debugGizmoPipelineNoDepth = pipelineDesc;


            primitiveStateBlock._cullMode = CullMode::NONE;
            pipelineDesc._stateBlock = primitiveStateBlock;
            _debugGizmoPipelineNoCullNoDepth = pipelineDesc;


            primitiveStateBlock._depthTestEnabled = true;
            pipelineDesc._stateBlock = primitiveStateBlock;
            _debugGizmoPipelineNoCull = pipelineDesc;
        }

        _renderer = std::make_unique<Renderer>( context(), loadTasks );

        const D64 startupShadersQueuedUS = Time::App::ElapsedMicroseconds();
        WAIT_FOR_CONDITION( loadTasks.load() == 0 );
        const D64 startupShadersEndUS = Time::App::ElapsedMicroseconds();
        Console::printfn( "Startup shaders: queued in {:.2f} ms, waited {:.2f} ms, total {:.2f} ms",
                          ( startupShadersQueuedUS - startupShadersBeginUS ) / 1000.,
                          ( startupShadersEndUS - startupShadersQueuedUS ) / 1000.,
                          ( startupShadersEndUS - startupShadersBeginUS ) / 1000. );
        if ( ResourceCache::Inspect( _previewDepthMapShader )._state != ResourceState::RES_LOADED )
        {
            Console::errorfn( LOCALE_STR( "ERROR_STARTUP_SHADER_LOAD_FAILED" ), "fbPreviewLinearDepth" );
            return ErrorCode::GLSL_INIT_ERROR;
        }
        const DisplayWindow* mainWindow = context().app().windowManager().mainWindow();

        SizeChangeParams params{};
        params.width = _rtPool->getRenderTarget( RenderTargetNames::SCREEN )->getWidth();
        params.height = _rtPool->getRenderTarget( RenderTargetNames::SCREEN )->getHeight();
        params.winGUID = mainWindow->getGUID();
        params.isMainWindow = true;
        if ( context().app().onResolutionChange( params ) )
        {
            NOP();
        }

        _sceneData = std::make_unique<SceneShaderData>( *this );

        return ErrorCode::NO_ERR;
    }

    /// Revert everything that was set up in initRenderingAPI()
    void GFXDevice::closeRenderingAPI()
    {
        if ( _api == nullptr )
        {
            //closeRenderingAPI called without init!
            return;
        }

        if ( !TeardownAfterGPUCompletion( _uniformUploadArena != nullptr,
                                          [this] { return _api->waitForGPUIdle(); },
                                          [this] { releaseRenderingResources(); } ) )
        {
            Console::errorfn( "Renderer: GPU completion failed during uniform upload arena teardown" );
            if ( RenderSmokeTest::Enabled() )
            {
                RenderSmokeTest::Fail( "gpu_completion", "GPU completion failed during uniform upload arena teardown",
                                       RenderSmokeTest::CAPTURE_FAILURE_EXIT );
            }
            Console::Flush();
            std::_Exit( EXIT_FAILURE );
        }
    }

    void GFXDevice::releaseRenderingResources()
    {
        for ( auto& set : _descriptorSets )
        {
            set.clear();
        }
        _debugLines.reset();
        _debugBoxes.reset();
        _debugOBBs.reset();
        _debugFrustums.reset();
        _debugCones.reset();
        _debugSpheres.reset();
        _debugViews.clear();

        Console::printfn( LOCALE_STR( "CLOSING_RENDERER" ) );
        _renderer.reset( nullptr );

        _rtPool.reset();

        DestroyResource(_previewDepthMapShader );
        DestroyResource(_previewRenderTargetColour );
        DestroyResource(_previewRenderTargetDepth );
        DestroyResource(_renderTargetDraw );
        DestroyResource(_hIZConstructProgram );
        DestroyResource(_hIZCullProgram );
        DestroyResource( _instanceCountPatchProgram );
        DestroyResource(_displayShader );
        DestroyResource(_depthShader );
        DestroyResource(_blurBoxShaderSingle );
        DestroyResource(_blurBoxShaderLayered );
        DestroyResource(_blurGaussianShaderSingle );
        DestroyResource(_blurGaussianShaderLayered );

        _imShaders.reset();
        _gfxBuffers.reset( true, true );
        _sceneData.reset();
        _shaderComputeQueue.reset();
        DIVIDE_EXPECTED_CALL( ShaderProgram::OnShutdown() );

        RenderPassExecutor::OnShutdown( *this );
        Texture::OnShutdown();
        ShaderProgram::DestroyStaticData();
        DIVIDE_ASSERT( ShaderProgram::ShaderProgramCount() == 0 );
        _uniformUploadArena.reset();
        _api->closeRenderingAPI();
        _api.reset();
        ShaderCache::LogStats();
        ClearDebugMessages();
        LockGuard<Mutex> lock( _graphicsResourceMutex );
        if ( !_graphicResources.empty() )
        {
            string list = " [ ";
            for ( const auto& [type, guid, nameHash] : _graphicResources )
            {
                list.append( Util::StringFormat("\n{}_{}_{},", TypeUtil::GraphicResourceTypeToName( type ), guid, nameHash) );
            }
            list.pop_back();
            list.append("\n ]");

            Console::errorfn( LOCALE_STR( "ERROR_GFX_LEAKED_RESOURCES" ), _graphicResources.size() );
            Console::errorfn( list.c_str() );
        }
        _graphicResources.clear();
    }

    void GFXDevice::onThreadCreated(const size_t threadIndex, const std::thread::id& threadID ) const
    {
        _api->onThreadCreated( threadIndex, threadID );
    }

#pragma endregion

#pragma region Main frame loop
    /// Useful CPU work while the GPU/display catches up: called by Kernel after FRAME_EVENT_ENDED, and once from
    /// frameStarted when the backend reports that its next frame slot is still in use by the GPU.
    void GFXDevice::idle( const bool fast, const U64 deltaTimeUSGame, [[maybe_unused]] const U64 deltaTimeUSApp )
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Graphics );

        _api->idle( fast );

        _shaderComputeQueue->idle();
        _renderer->idle( deltaTimeUSGame );
        ShaderProgram::Idle( context(), fast );
    }

    void GFXDevice::update( const U64 deltaTimeUSFixed, const U64 deltaTimeUSApp )
    {
        getRenderer().postFX().update( deltaTimeUSFixed, deltaTimeUSApp );
    }

    void GFXDevice::drawToWindow( DisplayWindow& window )
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Graphics);
        const Time::ScopedMainThreadPhase gpuWaitPhase{ context().kernel().mainThreadTimings(), Time::MainThreadPhase::GPU_WAIT };
        if ( !_api->drawToWindow( window ) && RenderSmokeTest::FixedCaptureStepRequested() && window.getGUID() == context().mainWindow().getGUID() )
        {
            RenderSmokeTest::SkipCaptureFrame();
        }
    }

    void GFXDevice::noteIncompleteFrame() noexcept
    {
        _incompleteFrame = true;
        if ( Warmup::GetRevealGate().armed() )
        {
            Warmup::GetRevealGate().noteUnsettled();
        }
    }

    void GFXDevice::noteBindFailed( std::atomic_bool* const failure ) noexcept
    {
        noteIncompleteFrame();
        if ( _passBindFailure != nullptr )
        {
            _passBindFailure->store( true, std::memory_order_relaxed );
        }
        if ( failure != nullptr )
        {
            failure->store( true, std::memory_order_relaxed );
        }
    }

    bool GFXDevice::executeQueuedCommandBuffers( DisplayWindow& window )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const Time::ScopedMainThreadPhase translationPhase{ context().kernel().mainThreadTimings(), Time::MainThreadPhase::TRANSLATION };
        const bool canFlush = _api->prepareFlushWindow( window );
        if ( canFlush )
        {
            const vec2<U16> windowDimensions = window.getDrawableSize();
            setViewport( { 0, 0, windowDimensions.width, windowDimensions.height } );
            setScissor( { 0, 0, windowDimensions.width, windowDimensions.height } );
        }

        {
            LockGuard<Mutex> w_lock( _queuedCommandbufferLock );
            GFX::CommandBufferQueue& queue = window.getCurrentCommandBufferQueue();
            if ( canFlush )
            {
                const bool isMainWindow = window.getGUID() == context().mainWindow().getGUID();
                const bool timePasses = isMainWindow && queryPerformanceStats();
                GPUPassNameFrame& passNames = _gpuPassNames[FrameCount() % GPU_PASS_NAME_HISTORY];
                // A second batch before presentation appends to the same timestamp sequence.
                if ( timePasses && passNames._frameNumber != FrameCount() )
                {
                    U64 resolvedFrame = U64_MAX;
                    const U32 timestampCount = _api->readPassTimestamps( _gpuPassTimestampScratch, resolvedFrame );
                    const GPUPassNameFrame& resolvedNames = _gpuPassNames[resolvedFrame % GPU_PASS_NAME_HISTORY];
                    if ( timestampCount > 0u && resolvedNames._frameNumber == resolvedFrame && resolvedNames._count + 1u == timestampCount )
                    {
                        AccumulateGPUPassTimings( { _gpuPassTimestampScratch.data(), timestampCount },
                                                  { resolvedNames._names.data(), resolvedNames._count },
                                                  _gpuPassTimings );
                    }
                    passNames._frameNumber = FrameCount();
                    passNames._count = 0u;

                    U64 finishedFrame = 0u;
                    if ( const U64 finishedNS = _api->readFrameFinishedNS( finishedFrame ); finishedNS != 0u )
                    {
                        context().kernel().mainThreadTimings().gpuFinished( finishedFrame, finishedNS );
                    }
                }
                _gpuScopeNames = timePasses ? &passNames : nullptr;
                _gpuScopeTimingActive = timePasses && queryGPUScopeTimings();

                const size_t bufferCount = queue._commandBuffers.size();
                for ( size_t bufferIdx = 0u; bufferIdx < bufferCount; ++bufferIdx )
                {
                    const GFX::CommandBufferQueue::Entry& entry = queue._commandBuffers[bufferIdx];
                    const GFX::CommandBuffer* buffer = GFX::Get( entry._buffer );
#if USE_OPTICK
                    Str<96> submitScopeName{ "Submit: " };
                    submitScopeName.append( buffer->name().c_str() );
                    PROFILE_SCOPE_DYNAMIC( submitScopeName.c_str() );
#endif //USE_OPTICK
                    // Past capacity, the remaining GPU time is attributed to the last timed entry.
                    if ( timePasses )
                    {
                        _gpuScopeStack[0u] = buffer->name();
                        _gpuScopeDepth = 0u;
                        _gpuScopePendingPop = false;
                        writeGPUPassTimestamp( _gpuScopeStack[0u] );
                        if ( _gpuScopeTimingActive )
                        {
                            // Split the free slots evenly between this and the remaining buffers so a scope-heavy
                            // stage (e.g. SHADOW) cannot starve later buffers of their boundary timestamps.
                            const U32 remainingBuffers = to_U32( bufferCount - bufferIdx - 1u );
                            const U32 reserved = passNames._count + remainingBuffers + 1u;
                            const U32 freeSlots = reserved < GPU_PASS_TIMESTAMP_CAPACITY ? GPU_PASS_TIMESTAMP_CAPACITY - reserved : 0u;
                            _gpuScopeSlotLimit = passNames._count + freeSlots / (remainingBuffers + 1u);
                        }
                    }
                    flushCommandBufferInternal( entry._buffer );
                }

                _gpuScopeNames = nullptr;
                _gpuScopeTimingActive = false;
            }
            ResetCommandBufferQueue(queue);
        }
        return canFlush;
    }

    bool GFXDevice::flushWindow( DisplayWindow& window )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );
        const bool executed = executeQueuedCommandBuffers( window );
        if ( executed && window.getGUID() == context().mainWindow().getGUID() && queryPerformanceStats() )
        {
            GPUPassNameFrame& passNames = _gpuPassNames[FrameCount() % GPU_PASS_NAME_HISTORY];
            if ( passNames._count > 0u )
            {
                _api->writePassTimestamp( passNames._count );
            }
        }
        const Time::ScopedMainThreadPhase presentPhase{ context().kernel().mainThreadTimings(), Time::MainThreadPhase::PRESENT };
        return executed && _api->flushWindow( window );
    }

    void GFXDevice::framesInFlight( const U8 count ) noexcept
    {
        _framesInFlight = std::clamp( count, U8_ONE, Config::MAX_FRAMES_IN_FLIGHT );
    }

    void GFXDevice::queueMaterialDebugFlag( const MaterialDebugFlag flag ) noexcept
    {
        _queuedMaterialDebugFlag = flag;
    }

    bool GFXDevice::framePreRender( [[maybe_unused]] const FrameEvent& evt )
    {
        return true;
    }

    void GFXDevice::reportUniformUploadFailure( const std::string_view shaderName, const std::string_view blockName, const UniformUploadResult result ) noexcept
    {
        switch ( result )
        {
            case UniformUploadResult::INVALID_BLOCK:
                Console::errorfn( "Renderer: uniform block '{}' of shader '{}' can never be uploaded; draws using it are skipped", blockName, shaderName );
                break;
            case UniformUploadResult::ALLOCATION_FAILED:
                if ( _uniformUploadFailurePolicy.onFailure( result ) )
                {
                    Console::warnfn( "Renderer: uniform upload allocation failed for shader '{}' block '{}'; retrying every frame", shaderName, blockName );
                }
                break;
            case UniformUploadResult::INTERNAL_ERROR:
                DIVIDE_UNUSED( _uniformUploadFailurePolicy.onFailure( result ) );
                DIVIDE_ASSERT( false, "Renderer: uniform upload arena bookkeeping failed" );
                Console::errorfn( "Renderer: uniform upload arena bookkeeping failed for shader '{}' block '{}'", shaderName, blockName );
                break;
            default:
                break;
        }
    }

    bool GFXDevice::frameStarted( [[maybe_unused]] const FrameEvent& evt )
    {
        if ( _api->frameSlotBusy() )
        {
            PROFILE_SCOPE( "Idle while waiting for a frame slot", Profiler::Category::Graphics );
            const D64 idleStartUS = Time::App::ElapsedMicroseconds();
            context().idle( true, 0u, 0u );
            _frameSlotIdleStats.record( to_U64( Time::App::ElapsedMicroseconds() - idleStartUS ) );
        }

        _resourceBindingMetrics.beginFrame( RenderSmokeTest::PerfModeRequested() );
        _drawBatchingMetrics.beginFrame( RenderSmokeTest::PerfModeRequested() );
        for ( GFXDescriptorSet& set : _descriptorSets )
        {
            set.clear();
        }
        // The camera block binding was just cleared. A frame that never sets a camera (loading frames) still draws with it.
        _gpuBlock._camNeedsUpload = true;

        if ( _queuedScreenSampleChange != s_invalidQueueSampleCount )
        {
            setScreenMSAASampleCountInternal( _queuedScreenSampleChange );
            _queuedScreenSampleChange = s_invalidQueueSampleCount;
        }
        for ( U8 i = 0u; i < to_base( ShadowType::COUNT ); ++i )
        {
            if ( _queuedShadowSampleChange[i] != s_invalidQueueSampleCount )
            {
                setShadowMSAASampleCountInternal( static_cast<ShadowType>(i), _queuedShadowSampleChange[i] );
                _queuedShadowSampleChange[i] = s_invalidQueueSampleCount;
            }
        }
        if ( _queuedMaterialDebugFlag.has_value() )
        {
            materialDebugFlag( *_queuedMaterialDebugFlag );
            if ( RenderSmokeTest::FixedCaptureStepRequested() )
            {
                // The first captured pose has no simulation tick to publish the queued view.
                _sceneData->setMaterialDebugFlag( *_queuedMaterialDebugFlag );
            }
            Material::SelectDebugView( *_queuedMaterialDebugFlag );
            _queuedMaterialDebugFlag.reset();
        }

        const Time::ScopedMainThreadPhase gpuWaitPhase{ context().kernel().mainThreadTimings(), Time::MainThreadPhase::GPU_WAIT };
        if ( _api->frameStarted() )
        {
            if ( !_uniformUploadArena->beginFrame( FrameCount() ) )
            {
                return false;
            }
            _displayStageDrawSubmittedThisFrame = false;
            _uniformUploadFailurePolicy.beginFrame();
            const U64 ringFrame = FrameCount();
            Memory::ResetFrameRingSlot( to_U8( ringFrame % Config::MAX_FRAMES_IN_FLIGHT ), ringFrame );
            _context.app().windowManager().drawToWindow(context().mainWindow());
            return true;
        }

        return false;
    }

    bool GFXDevice::frameEnded( [[maybe_unused]] const FrameEvent& evt ) noexcept
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        bool splashScenePresented = false;
        bool presentSucceeded = false;
        lastFramePresented( false );
        _incompleteFrame = false;
        {
            Attorney::AllocationTrackerGFX::ScopedPresentationResume allocPresentResume{};
            const Memory::ScopedAllocationTag presentTag{ Memory::AllocationPhase::PRESENTATION };

            const bool editorRunning = Config::Build::ENABLE_EDITOR && context().editor().running();
            const bool splashPresenting = Attorney::KernelGFXDevice::splashPresenting( context().kernel() );
            splashScenePresented = splashPresenting &&
                                   Attorney::KernelGFXDevice::scenePresentationPending( context().kernel() );
            // Present the scene only for the selected handoff frame; otherwise keep the splash.
            if ( splashScenePresented || (!editorRunning && !splashPresenting) )
            {
                PROFILE_SCOPE("Blit Backbuffer", Profiler::Category::Graphics);

                Handle<GFX::CommandBuffer> bufferHandle = GFX::AllocateCommandBuffer("Blit Backbuffer");
                GFX::CommandBuffer* buffer = GFX::Get(bufferHandle);

                GFX::BeginRenderPassCommand beginRenderPassCmd{};
                beginRenderPassCmd._target = SCREEN_TARGET_ID;
                beginRenderPassCmd._name = "Blit Backbuffer";
                beginRenderPassCmd._clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = { DefaultColours::BLACK, true };
                beginRenderPassCmd._descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;
                GFX::EnqueueCommand( *buffer, beginRenderPassCmd );

                const auto& screenAtt = renderTargetPool().getRenderTarget( RenderTargetNames::BACK_BUFFER )->getAttachment( RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::ALBEDO );
                const auto& texData = Get(screenAtt->texture())->getView();

                // The back buffer holds linear values (sRGB storage is decoded on read). If the screen can't encode to sRGB, do it in the shader.
                drawTextureInViewport( texData, screenAtt->_descriptor._sampler, context().mainWindow().renderingViewport(), !GetDeviceInformation()._screenSRGB, false, false, *buffer );

                GFX::EnqueueCommand<GFX::EndRenderPassCommand>( *buffer );
                flushCommandBuffer( MOV(bufferHandle) );
            }

            // Include the final blit in the selected frame. A failed bind queues the splash over it,
            // unless the reveal wait was waived.
            if ( splashScenePresented )
            {
                const bool executed = executeQueuedCommandBuffers( context().mainWindow() );
                if ( executed && _incompleteFrame )
                {
                    splashScenePresented = Attorney::KernelGFXDevice::AcceptIncompleteFrame( context().kernel() );
                }
            }

            Memory::EndFrameRingSlot( to_U8( FrameCount() % Config::MAX_FRAMES_IN_FLIGHT ) );
            presentSucceeded = context().app().windowManager().flushWindow();
            lastFramePresented( presentSucceeded );
            if ( splashPresenting && !splashScenePresented && presentSucceeded )
            {
                Attorney::KernelGFXDevice::splashPresented( context().kernel() );
            }
        }
        _debugViews.releaseRetired();

        {
            LockGuard<Mutex> counterLock( _cullCounterLock );
            for ( GFXBuffers::PerFrameBuffers& frameBuffers : _gfxBuffers._perFrameBuffers )
            {
                frameBuffers._cullCounterReadbacks.releaseReserved();
            }
        }

        frameDrawCallsPrev( frameDrawCalls() );
        _resourceBindingMetrics.endFrame();
        _drawBatchingMetrics.endFrame();
        GFX::CommandMemory::EndFrame();
        if ( RenderSmokeTest::PerfModeRequested() )
        {
            const auto stats = GFX::CommandMemory::GetStats();
            Console::printfn( "[CommandMemory] heapAllocs={} liveBytes={} retainedBytes={}",
                              stats._heapAllocations, stats._liveBytes, stats._retainedBytes );
        }
        frameDrawCalls( 0u );

        if ( _gfxBuffers._needsResizeCam )
        {
            PROFILE_SCOPE( "Resize GFX Blocks", Profiler::Category::Graphics );

            const GFXBuffers::PerFrameBuffers& frameBuffers = _gfxBuffers.crtBuffers();
            const U32 currentSizeCam = frameBuffers._camDataBuffer->queueLength();
            const U32 currentSizeCullCounter = frameBuffers._cullCounter->queueLength();
            resizeGPUBlocks( _gfxBuffers._needsResizeCam ? currentSizeCam + TargetBufferSizeCam : currentSizeCam, currentSizeCullCounter );
            _gfxBuffers._needsResizeCam = false;
        }

        _gfxBuffers.onEndFrame();
        _performanceMetrics._uniformBufferVRAMUsage = _uniformUploadArena->totalBufferSize();

        const bool keepRunning = _uniformUploadFailurePolicy.endFrame();
        if ( _uniformUploadFailurePolicy.recovered() )
        {
            Console::printfn( "Renderer: uniform uploads recovered" );
        }
        else if ( !keepRunning && !_uniformUploadFailurePolicy.fatal() )
        {
            Console::errorfn( "Renderer: uniform uploads failed for {} consecutive frames", _uniformUploadFailurePolicy.consecutiveFailureFrames() );
        }

        if ( !_api->frameEnded() || !keepRunning )
        {
            return false;
        }

        if ( Config::Startup::ShouldCompleteSplashHandoff( splashScenePresented,
                                                           _displayStageDrawSubmittedThisFrame,
                                                           presentSucceeded ) )
        {
            Attorney::KernelGFXDevice::scenePresented( context().kernel() );
        }

        {
            PROFILE_SCOPE( "Lifetime updates", Profiler::Category::Graphics );

            DecrementPrimitiveLifetime( _debugLines );
            DecrementPrimitiveLifetime( _debugBoxes );
            DecrementPrimitiveLifetime( _debugOBBs );
            DecrementPrimitiveLifetime( _debugFrustums );
            DecrementPrimitiveLifetime( _debugCones );
            DecrementPrimitiveLifetime( _debugSpheres );

            _performanceMetrics._scratchBufferQueueUsage[0] = to_U32( _gfxBuffers.crtBuffers()._camWritesThisFrame );
            _performanceMetrics._scratchBufferQueueUsage[1] = to_U32( _gfxBuffers.crtBuffers()._renderWritesThisFrame );
            s_frameCount.fetch_add(1u, std::memory_order_relaxed);
        }
 
        return true;
    }
#pragma endregion

#pragma region Utility functions
    /// Generate a cube texture and store it in the provided RenderTarget
    void GFXDevice::generateCubeMap( RenderPassParams& params,
                                     const U16 arrayOffset,
                                     const float3& pos,
                                     const float2 zPlanes,
                                     GFX::CommandBuffer& commandsInOut,
                                     GFX::MemoryBarrierCommand& memCmdInOut,
                                     mat4<F32>* viewProjectionOut)
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Graphics);

        // Only the first colour attachment or the depth attachment is used for now and it must be a cube map texture
        RenderTarget* cubeMapTarget = _rtPool->getRenderTarget( params._target );

        // Colour attachment takes precedent over depth attachment
        bool isValidFB = false;
        if ( cubeMapTarget->hasAttachment( RTAttachmentType::COLOUR ) )
        {
            // We only need the colour attachment
            isValidFB = IsCubeTexture( Get(cubeMapTarget->getAttachment( RTAttachmentType::COLOUR )->texture())->descriptor()._texType );
        }
        else if ( cubeMapTarget->hasAttachment( RTAttachmentType::DEPTH ) )
        {
            // We don't have a colour attachment, so we require a cube map depth attachment
            isValidFB = IsCubeTexture( Get(cubeMapTarget->getAttachment( RTAttachmentType::DEPTH )->texture())->descriptor()._texType );
        }

        if ( !isValidFB )
        {
            // Future formats must be added later (e.g. cube map arrays)
            Console::errorfn( LOCALE_STR( "ERROR_GFX_DEVICE_INVALID_FB_CUBEMAP" ) );
            return;
        }

        constexpr const char* PassNames[] =         { "CUBEMAP_X+",  "CUBEMAP_X-",     "CUBEMAP_Y+",  "CUBEMAP_Y-",      "CUBEMAP_Z+",  "CUBEMAP_Z-"     };

        DIVIDE_ASSERT( cubeMapTarget->getWidth() == cubeMapTarget->getHeight());

        auto& passMgr = context().kernel().renderPassManager();

        Camera* camera = Camera::GetUtilityCamera( Camera::UtilityCamera::CUBE, params._stagePass._stage );

        // For each of the environment's faces (TOP, DOWN, NORTH, SOUTH, EAST, WEST)
        for ( U8 i = 0u; i < 6u; ++i )
        {
            params._passName = PassNames[i];
            params._stagePass._pass = static_cast<RenderStagePass::PassIndex>(i);

            const DrawLayerEntry layer
            {
                ._layer = {
                    ._offset = arrayOffset,
                    ._count = 1
                },
                ._cubeFace = i
            };

            params._targetDescriptorPrePass._writeLayers[RT_DEPTH_ATTACHMENT_IDX] = layer;
            params._targetDescriptorPrePass._writeLayers[to_base( RTColourAttachmentSlot::SLOT_0 )] = layer;
            params._targetDescriptorMainPass._writeLayers[RT_DEPTH_ATTACHMENT_IDX] = layer;
            params._targetDescriptorMainPass._writeLayers[to_base( RTColourAttachmentSlot::SLOT_0 )] = layer;

            // Set a 90 degree horizontal FoV perspective projection
            camera->setProjection( 1.f, Angle::to_VerticalFoV( Angle::DEGREES_F( 90.f ), 1.f ), zPlanes );
            const float3& direction = CubeFaceDirection( i );
            camera->lookAt( pos, pos + (direction * zPlanes.max), CubeFaceUp( direction ) );
            passMgr->doCustomPass( camera, params, commandsInOut, memCmdInOut );

            if ( viewProjectionOut != nullptr )
            {
                viewProjectionOut[i] = camera->viewProjectionMatrix();
            }
        }
    }

    void GFXDevice::generateDualParaboloidMap( RenderPassParams& params,
                                               const U16 arrayOffset,
                                               const float3& pos,
                                               const float2 zPlanes,
                                               GFX::CommandBuffer& bufferInOut,
                                               GFX::MemoryBarrierCommand& memCmdInOut,
                                               mat4<F32>* viewProjectionOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        RenderTarget* paraboloidTarget = _rtPool->getRenderTarget( params._target );
        // Colour attachment takes precedent over depth attachment
        const bool hasColour = paraboloidTarget->hasAttachment( RTAttachmentType::COLOUR );
        const bool hasDepth = paraboloidTarget->hasAttachment( RTAttachmentType::DEPTH );
        const vec2<U16> targetResolution = paraboloidTarget->getResolution();

        bool isValidFB = false;
        if ( hasColour )
        {
            RTAttachment* colourAttachment = paraboloidTarget->getAttachment( RTAttachmentType::COLOUR );
            // We only need the colour attachment
            isValidFB = IsArrayTexture( Get(colourAttachment->texture())->descriptor()._texType );
        }
        else
        {
            RTAttachment* depthAttachment = paraboloidTarget->getAttachment( RTAttachmentType::DEPTH );
            // We don't have a colour attachment, so we require a cube map depth attachment
            isValidFB = hasDepth && IsArrayTexture( Get(depthAttachment->texture())->descriptor()._texType );
        }
        if ( !isValidFB )
        {
            // Future formats must be added later (e.g. cube map arrays)
            Console::errorfn( LOCALE_STR( "ERROR_GFX_DEVICE_INVALID_FB_DP" ) );
            return;
        }

        params._passName = "DualParaboloid";
        const D64 aspect = to_D64( targetResolution.width ) / targetResolution.height;
        auto& passMgr = context().kernel().renderPassManager();

        Camera* camera = Camera::GetUtilityCamera( Camera::UtilityCamera::DUAL_PARABOLOID, params._stagePass._stage );

        for ( U8 i = 0u; i < 2u; ++i )
        {
            const U16 layer = arrayOffset + i;

            params._targetDescriptorPrePass._writeLayers[RT_DEPTH_ATTACHMENT_IDX]._layer._offset = layer;
            params._targetDescriptorPrePass._writeLayers[to_base( RTColourAttachmentSlot::SLOT_0 )]._layer._offset = layer;
            params._targetDescriptorMainPass._writeLayers[RT_DEPTH_ATTACHMENT_IDX]._layer._offset = layer;
            params._targetDescriptorMainPass._writeLayers[to_base( RTColourAttachmentSlot::SLOT_0 )]._layer._offset = layer;

            camera->lookAt( pos, pos + (i == 0 ? WORLD_Z_NEG_AXIS : WORLD_Z_AXIS) * zPlanes.y );
            // Set a 180 degree vertical FoV perspective projection
            camera->setProjection( to_F32( aspect ), Angle::to_VerticalFoV( Angle::DEGREES_F( 180.0f ), aspect ), zPlanes );
            params._stagePass._pass = static_cast<RenderStagePass::PassIndex>(i);

            passMgr->doCustomPass( camera, params, bufferInOut, memCmdInOut );

            if ( viewProjectionOut != nullptr )
            {
                viewProjectionOut[i] = camera->viewProjectionMatrix();
            }
        }
    }

    void GFX::RecordBlurDrawCommands( CommandBuffer& buffer,
                                     PushConstantsStruct pushData,
                                     const bool gaussian,
                                     const U8 layerCount )
    {
        const U8 loopCount = gaussian ? 1u : layerCount;
        for ( U8 loop = 0u; loop < loopCount; ++loop )
        {
            pushData.data[0]._vec[0].x = gaussian ? 0.f : to_F32( loop );
            GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( buffer )->_fastData = pushData;
            GFX::EnqueueCommand<GFX::DrawCommand>( buffer )->_drawCommands.emplace_back();
        }
    }

    void GFXDevice::blurTarget( RenderTargetHandle& blurSource,
                                RenderTargetHandle& blurBuffer,
                                const RenderTargetHandle& blurTarget,
                                const RTAttachmentType att,
                                const RTColourAttachmentSlot slot,
                                const I32 kernelSize,
                                const bool gaussian,
                                const U8 layerCount,
                                GFX::CommandBuffer& bufferInOut )
    {
        const auto& inputAttachment = blurSource._rt->getAttachment( att, slot );
        const auto& bufferAttachment = blurBuffer._rt->getAttachment( att, slot );

        PushConstantsStruct pushData{};
        pushData.data[0]._vec[0].w = to_F32( kernelSize );
        pushData.data[0]._vec[1].y = to_F32( layerCount );
        pushData.data[0]._vec[1].z = 0.f;
        pushData.data[0]._vec[1].w = 0.f;

        {// Blur horizontally
            pushData.data[0]._vec[0].x = 0.f;
            pushData.data[0]._vec[1].x = 0.f;
            pushData.data[0]._vec[0].yz = float2( blurBuffer._rt->getResolution() );
            pushData.data[0]._vec[2].xy.set( 1.f / blurBuffer._rt->getResolution().width, 1.f / blurBuffer._rt->getResolution().height );

            GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
            renderPassCmd->_target = blurBuffer._targetID;
            renderPassCmd->_name = "BLUR_RENDER_TARGET_HORIZONTAL";
            renderPassCmd->_clearDescriptor[to_base(RTColourAttachmentSlot::SLOT_0)] = DEFAULT_CLEAR_ENTRY;
            renderPassCmd->_descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;

            GFX::EnqueueCommand( bufferInOut, gaussian ? (layerCount > 1 ? _blurGaussianPipelineLayeredCmd : _blurGaussianPipelineSingleCmd)
                                 : (layerCount > 1 ? _blurBoxPipelineLayeredCmd : _blurBoxPipelineSingleCmd) );

            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, inputAttachment->texture(), inputAttachment->_descriptor._sampler );

            GFX::RecordBlurDrawCommands( bufferInOut, pushData, gaussian, layerCount );

            GFX::EnqueueCommand( bufferInOut, GFX::EndRenderPassCommand{} );
        }
        {// Blur vertically
            pushData.data[0]._vec[0].x = 0.f;
            pushData.data[0]._vec[1].x = 1.f;
            pushData.data[0]._vec[0].yz = float2( blurTarget._rt->getResolution() );
            pushData.data[0]._vec[2].xy.set( 1.0f / blurTarget._rt->getResolution().width, 1.0f / blurTarget._rt->getResolution().height );

            GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
            renderPassCmd->_target = blurTarget._targetID;
            renderPassCmd->_name = "BLUR_RENDER_TARGET_VERTICAL";
            // The blur never tests depth: keep the target's depth (water foam reads the refraction depth after the blur)
            renderPassCmd->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = DEFAULT_CLEAR_ENTRY;
            renderPassCmd->_descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;

            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, bufferAttachment->texture(), bufferAttachment->_descriptor._sampler );

            GFX::RecordBlurDrawCommands( bufferInOut, pushData, gaussian, layerCount );

            GFX::EnqueueCommand( bufferInOut, GFX::EndRenderPassCommand{} );
        }
    }
#pragma endregion

#pragma region Resolution, viewport and window management

    void GFXDevice::SetPreferredGPU( Configuration& config, const GPUAdapterInfo* adapter )
    {
        if ( adapter != nullptr && !adapter->supported() )
        {
            return;
        }

        const string uuid = adapter != nullptr ? string{ adapter->uuid().data(), adapter->uuid().size() } : string{};
        const string name = adapter != nullptr ? adapter->_name : string{};
        if ( config.runtime.preferredGPU != uuid || config.runtime.preferredGPUName != name )
        {
            config.runtime.preferredGPU = uuid;
            config.runtime.preferredGPUName = name;
            config.changed( true );
        }
    }

    void GFXDevice::setScreenMSAASampleCount( const U8 sampleCount )
    {
        _queuedScreenSampleChange = sampleCount;
    }

    void GFXDevice::setShadowMSAASampleCount( const ShadowType type, const U8 sampleCount )
    {
        _queuedShadowSampleChange[to_base( type )] = sampleCount;
    }

    RTAttachment* GFXDevice::displayNormalsAttachment() const
    {
        const RenderTarget* screenTarget = _rtPool->getRenderTarget( RenderTargetNames::SCREEN );
        const bool useResolvedNormals = screenTarget->getSampleCount() > 0u;
        const RenderTarget* normalsSource = useResolvedNormals
            ? _rtPool->getRenderTarget( RenderTargetNames::NORMALS_RESOLVED )
            : screenTarget;
        return normalsSource->getAttachment(
            RTAttachmentType::COLOUR,
            useResolvedNormals ? RTColourAttachmentSlot::SLOT_0 : ScreenTargets::NORMALS );
    }

    void GFXDevice::setScreenMSAASampleCountInternal( U8 sampleCount )
    {
        CLAMP( sampleCount, U8_ZERO, DisplayManager::MaxMSAASamples() );
        if ( _context.config().rendering.MSAASamples != sampleCount )
        {
            _context.config().rendering.MSAASamples = sampleCount;
            _rtPool->getRenderTarget( RenderTargetNames::SCREEN )->updateSampleCount( sampleCount );
            _rtPool->getRenderTarget( RenderTargetNames::OIT )->updateSampleCount( sampleCount );
            Material::RecomputeShaders();
        }
    }

    void GFXDevice::setShadowMSAASampleCountInternal( const ShadowType type, U8 sampleCount )
    {
        CLAMP( sampleCount, U8_ZERO, DisplayManager::MaxMSAASamples() );

        const auto& shadowSettings = _context.config().rendering.shadowMapping;
        const auto usesMSAA = [&shadowSettings, type]() noexcept
        {
            switch ( type )
            {
                case ShadowType::CSM:    return shadowSettings.csm.MSAASamples > 0u;
                case ShadowType::SINGLE: return shadowSettings.spot.MSAASamples > 0u;
                default:                 return false;
            }
        };

        const bool usedMSAA = usesMSAA();
        ShadowMap::setMSAASampleCount( type, sampleCount );
        if ( usesMSAA() != usedMSAA )
        {
            // Alpha-tested shadow casters switch between alpha-to-coverage and a plain alpha test
            Material::RecomputeShaders();
        }
    }

    /// The main entry point for any resolution change request
    void GFXDevice::onWindowSizeChange( const SizeChangeParams& params )
    {
        if ( params.isMainWindow )
        {
            fitViewportInWindow();
        }
    }

    void GFXDevice::onResolutionChange( const SizeChangeParams& params )
    {
        if ( !params.isMainWindow )
        {
            return;
        }

        const U16 w = params.width;
        const U16 h = params.height;

        // Update resolution only if it's different from the current one.
        // Avoid resolution change on minimize so we don't thrash render targets
        if ( w < 1 || h < 1 || _renderingResolution == vec2<U16>( w, h ) )
        {
            return;
        }

        Configuration& config = context().config();

        const F32 aspectRatio = to_F32( w ) / h;
        const Angle::DEGREES_F vFoV = Angle::to_VerticalFoV( Angle::DEGREES_F(config.runtime.horizontalFOV), to_D64( aspectRatio ) );
        const float2 zPlanes( Camera::s_minNearZ, config.runtime.cameraViewDistance );

        // Update the 2D camera so it matches our new rendering viewport
        if ( Camera::GetUtilityCamera( Camera::UtilityCamera::_2D )->setProjection( float4( 0, to_F32( w ), 0, to_F32( h ) ), float2( -1, 1 ) ) )
        {
            Camera::GetUtilityCamera( Camera::UtilityCamera::_2D )->updateLookAt();
        }
        if ( Camera::GetUtilityCamera( Camera::UtilityCamera::_2D_FLIP_Y )->setProjection( float4( 0, to_F32( w ), to_F32( h ), 0 ), float2( -1, 1 ) ) )
        {
            Camera::GetUtilityCamera( Camera::UtilityCamera::_2D_FLIP_Y )->updateLookAt();
        }
        Camera& defaultCamera = *Camera::GetUtilityCamera( Camera::UtilityCamera::DEFAULT );
        if ( _renderingResolution.x == 0 || _renderingResolution.y == 0 )
        {
            defaultCamera.setProjection( aspectRatio, vFoV, zPlanes );
            defaultCamera.updateLookAt();
        }
        else
        {
            ResizePerspectiveCamera( defaultCamera, aspectRatio );
        }

        _rtPool->getRenderTarget( RenderTargetNames::BACK_BUFFER )->resize( w, h );
        _rtPool->getRenderTarget( RenderTargetNames::SCREEN )->resize( w, h );
        _rtPool->getRenderTarget( RenderTargetNames::NORMALS_RESOLVED )->resize( w, h );
        for ( const RenderTargetID previousScreen : RenderTargetNames::SCREEN_PREV )
        {
            _rtPool->getRenderTarget( previousScreen )->resize( w, h );
        }
        _rtPool->getRenderTarget( RenderTargetNames::SSAO_RESULT )->resize( w, h );
        _rtPool->getRenderTarget( RenderTargetNames::SSR_RESULT )->resize( w, h );
        _rtPool->getRenderTarget( RenderTargetNames::UTILS.HI_Z )->resize( w, h );
        for ( const RenderTargetID historyTarget : RenderTargetNames::PREVIOUS_DEPTH )
        {
            _rtPool->getRenderTarget( historyTarget )->resize( w, h );
        }
        _previousDepthHistoryValid.fill( false );
        _rtPool->getRenderTarget( RenderTargetNames::UTILS.BLUR )->resize( w, h );
        _rtPool->getRenderTarget( RenderTargetNames::OIT )->resize( w, h );

        _rtPool->getRenderTarget( RenderTargetNames::BLOOM_RESULT )->resize( w / 2, h / 2);
        _rtPool->getRenderTarget( RenderTargetNames::GOD_RAYS_RESULT )->resize( w / 2, h / 2);

        _renderer->updateResolution( w, h );
        _renderingResolution.set( w, h );

        fitViewportInWindow();
    }

    void GFXDevice::fitViewportInWindow()
    {
        DisplayWindow& window = context().mainWindow();
        const auto drawable = window.getDrawableSize();
        if ( drawable.x > 0 && drawable.y > 0 )
        {
            window.renderingViewport( FitRenderViewport( drawable, _renderingResolution ) );
        }
    }
#pragma endregion

#pragma region GPU State

    bool GFXDevice::uploadGPUBlock()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        // Put the viewport update here as it is the most common source of gpu data invalidation and not always
        // needed for rendering

        const float4 tempViewport{ activeViewport() };
        if ( _gpuBlock._camData.dvd_ViewPort != tempViewport )
        {
            _gpuBlock._camData.dvd_ViewPort.set( tempViewport );
            const U32 clustersX = to_U32( std::ceil( to_F32( tempViewport.sizeX ) / Config::Lighting::ClusteredForward::CLUSTERS_X ) );
            const U32 clustersY = to_U32( std::ceil( to_F32( tempViewport.sizeY ) / Config::Lighting::ClusteredForward::CLUSTERS_Y ) );
            if ( clustersX != to_U32( _gpuBlock._camData.dvd_renderTargetInfo.z ) ||
                 clustersY != to_U32( _gpuBlock._camData.dvd_renderTargetInfo.w ) )
            {
                _gpuBlock._camData.dvd_renderTargetInfo.z = to_F32( clustersX );
                _gpuBlock._camData.dvd_renderTargetInfo.w = to_F32( clustersY );
            }
            _gpuBlock._camNeedsUpload = true;
        }

        if ( _gpuBlock._camNeedsUpload )
        {
            GFXBuffers::PerFrameBuffers& frameBuffers = _gfxBuffers.crtBuffers();
            _gpuBlock._camNeedsUpload = false;
            frameBuffers._camDataBuffer->incQueue();
            if ( ++frameBuffers._camWritesThisFrame >= frameBuffers._camDataBuffer->queueLength() )
            {
                //We've wrapped around this buffer inside of a single frame so sync performance will degrade unless we increase our buffer size
                _gfxBuffers._needsResizeCam = true;
                //Because we are now overwriting existing data, we need to make sure that any fences that could possibly protect us have been flushed
                DIVIDE_ASSERT( frameBuffers._camBufferWriteRanges.empty() );
            }

            const BufferRange<> writtenRange = frameBuffers._camDataBuffer->writeData( &_gpuBlock._camData )._range;

            bool mergedWriteRange = false;
            for ( BufferRange<>& range : frameBuffers._camBufferWriteRanges )
            {
                if ( Overlaps( range, writtenRange ) )
                {
                    Merge( range, writtenRange );
                    mergedWriteRange = true;
                    break;
                }
            }

            if ( !mergedWriteRange )
            {
                frameBuffers._camBufferWriteRanges.push_back( writtenRange );
            }

            DescriptorSetBinding binding{};
            binding._shaderStageVisibility = to_base( ShaderStageVisibility::ALL );
            binding._slot = to_base( PerBatchSlot::CAM_BLOCK );
            Set( binding._data, _gfxBuffers.crtBuffers()._camDataBuffer.get(), { 0, 1 } );

            _descriptorSets[to_base( DescriptorSetUsage::PER_BATCH )].update( DescriptorSetUsage::PER_BATCH, binding );
            return true;
        }

        return false;
    }

    /// set a new list of clipping planes. The old one is discarded
    void GFXDevice::setClipPlanes( const FrustumClipPlanes& clipPlanes )
    {
        if ( clipPlanes != _clippingPlanes )
        {
            _clippingPlanes = clipPlanes;

            auto& planes = _clippingPlanes.planes();
            auto& states = _clippingPlanes.planeState();

            U8 count = 0u;
            for ( U8 i = 0u; i < to_U8( ClipPlaneIndex::COUNT ); ++i )
            {
                if ( states[i] )
                {
                    _gpuBlock._camData.dvd_clipPlanes[count++].set( planes[i]._equation );
                    if ( count == Config::MAX_CLIP_DISTANCES )
                    {
                        break;
                    }
                }
            }

            _gpuBlock._camData.dvd_camProperties.w = to_F32( count );
            _gpuBlock._camNeedsUpload = true;
        }
    }

    void GFXDevice::setDepthRange( const float2 depthRange )
    {
        GFXShaderData::CamData& data = _gpuBlock._camData;
        if ( data.dvd_renderTargetInfo.xy != depthRange )
        {
            data.dvd_renderTargetInfo.xy = depthRange;
            _gpuBlock._camNeedsUpload = true;
        }
    }

    void GFXDevice::renderFromCamera( const CameraSnapshot& cameraSnapshot )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        GFXShaderData::CamData& data = _gpuBlock._camData;

        bool projectionDirty = false, viewDirty = false;

        // Consecutive orthographic shadow cameras can differ by less than a float epsilon
        // per component. Upload the same transform used to key and sample the depth map.
        const auto changed = [&cameraSnapshot]( const mat4<F32>& current, const mat4<F32>& uploaded ) noexcept
        {
            return cameraSnapshot._isOrthoCamera ? !std::ranges::equal( current.mat, uploaded.mat ) : current != uploaded;
        };

        if ( changed( cameraSnapshot._projectionMatrix, data.dvd_ProjectionMatrix ) )
        {
            const F32 zNear = cameraSnapshot._zPlanes.min;
            const F32 zFar = cameraSnapshot._zPlanes.max;

            data.dvd_ProjectionMatrix.set( cameraSnapshot._projectionMatrix );
            data.dvd_camProperties.xyz.set( zNear, zFar, cameraSnapshot._fov );

            // Exponential depth slices (ref: http://www.aortiz.me/2018/12/21/CG.html). Clustered passes require valid planes
            // (enforced in Renderer::prepareLighting); other cameras, such as shadow passes, never sample the light grid.
            if ( ClusteredLighting::IsValidClusterDepthRange( zNear, zFar ) )
            {
                constexpr F32 CLUSTERS_Z = to_F32( Config::Lighting::ClusteredForward::CLUSTERS_Z );
                const F32 zLogRatio = std::log( zFar / zNear );

                data.dvd_lightingTweakValues.x = CLUSTERS_Z / zLogRatio; //scale
                data.dvd_lightingTweakValues.y = -(CLUSTERS_Z * std::log( zNear ) / zLogRatio); //bias
            }
            else
            {
                data.dvd_lightingTweakValues.x = 1.f; //scale
                data.dvd_lightingTweakValues.y = 0.f; //bias
            }
            projectionDirty = true;
        }

        if ( changed( cameraSnapshot._viewMatrix, data.dvd_ViewMatrix ) )
        {
            data.dvd_ViewMatrix.set( cameraSnapshot._viewMatrix );
            data.dvd_InverseViewMatrix.set( cameraSnapshot._invViewMatrix );
            viewDirty = true;
        }

        // Set for every camera, not only a changed view: the Vulkan backend resets it at the end of each frame
        _api->setFrontFaceFlipped( Camera::IsMirroredView( cameraSnapshot._viewMatrix ) );

        if ( projectionDirty || viewDirty )
        {
            mat4<F32>::Multiply(data.dvd_ProjectionMatrix, data.dvd_ViewMatrix, data.dvd_ViewProjectionMatrix);

            _gpuBlock._camNeedsUpload = true;
            _activeCameraSnapshot = cameraSnapshot;
        }
    }

    void GFXDevice::shadowingSettings( const F32 lightBleedBias, const F32 minShadowVariance ) noexcept
    {
        GFXShaderData::CamData& data = _gpuBlock._camData;

        const I32 localSamples = _context.config().rendering.shadowMapping.lowQualityLocalShadows ? 16 : 32;
        if ( data.dvd_shadowSettings.x != localSamples ||
             !COMPARE( data.dvd_lightingTweakValues.z, lightBleedBias ) ||
             !COMPARE_TOLERANCE_ACCURATE( data.dvd_lightingTweakValues.w, minShadowVariance, 0.f ) )
        {
            data.dvd_shadowSettings.x = localSamples;
            data.dvd_lightingTweakValues.zw = { lightBleedBias, minShadowVariance };
            _gpuBlock._camNeedsUpload = true;
        }
    }

    void GFXDevice::prevViewProjectionMatrix( const mat4<F32>& vpMatrix ) noexcept
    {
        GFXShaderData::CamData& data = _gpuBlock._camData;
        if ( data.dvd_PrevViewProjectionMatrix != vpMatrix )
        {
            data.dvd_PrevViewProjectionMatrix = vpMatrix;
            _gpuBlock._camNeedsUpload = true;
        }
    } 
    

    void GFXDevice::setPreviousViewProjectionMatrix( const PlayerIndex index, const mat4<F32>& prevViewMatrix, const mat4<F32> prevProjectionMatrix )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );


        bool projectionDirty = false, viewDirty = false;

        GFXShaderData::PrevFrameData& frameData = _gpuBlock._prevFrameData[index];

        if ( frameData._previousViewMatrix != prevViewMatrix )
        {
            frameData._previousViewMatrix = prevViewMatrix;
            viewDirty = true;
        }
        if ( frameData._previousProjectionMatrix != prevProjectionMatrix )
        {
            frameData._previousProjectionMatrix = prevProjectionMatrix;
            projectionDirty = true;
        }

        if ( projectionDirty || viewDirty )
        {
            mat4<F32>::Multiply( frameData._previousProjectionMatrix, frameData._previousViewMatrix, frameData._previousViewProjectionMatrix );
        }
    }

    bool GFXDevice::setViewport( const Rect<I32>& viewport )
    {
        _activeViewport.set( viewport );
        return _api->setViewportInternal( viewport );
    }

    bool GFXDevice::setScissor( const Rect<I32>& scissor )
    {
        _activeScissor.set( scissor );
        return _api->setScissorInternal( scissor );
    }

    void GFXDevice::setCameraSnapshot( const PlayerIndex index, const CameraSnapshot& snapshot ) noexcept
    {
        _cameraSnapshotHistory[index] = snapshot;
    }

    CameraSnapshot& GFXDevice::getCameraSnapshot( const PlayerIndex index ) noexcept
    {
        return _cameraSnapshotHistory[index];
    }

    const CameraSnapshot& GFXDevice::getCameraSnapshot( const PlayerIndex index ) const noexcept
    {
        return _cameraSnapshotHistory[index];
    }

    void GFXDevice::recordCameraTrail( const PlayerIndex index, const float3& eye, const U64 appTimeUS, const I64 cameraGUID ) noexcept
    {
        _cameraTrails[index].record( eye, appTimeUS, cameraGUID );
        _activeCameraTrail = index;
    }

    const CameraTrail& GFXDevice::activeCameraTrail() const noexcept
    {
        return _cameraTrails[_activeCameraTrail];
    }

    const GFXShaderData::CamData& GFXDevice::cameraData() const noexcept
    {
        return _gpuBlock._camData;
    }

    const GFXShaderData::PrevFrameData& GFXDevice::previousFrameData( const PlayerIndex index ) const noexcept
    {
        return _gpuBlock._prevFrameData[index];
    }

    bool GFXDevice::previousDepthHistoryValid( const PlayerIndex player ) const noexcept
    {
        return _previousDepthHistoryValid[player];
    }

    void GFXDevice::invalidatePreviousDepthHistory( const PlayerIndex player ) noexcept
    {
        _previousDepthHistoryValid[player] = false;
    }

    void GFXDevice::storePreviousDepthHistory( const PlayerIndex player, const RenderTargetID source, GFX::CommandBuffer& bufferInOut )
    {
        DIVIDE_ASSERT( source != INVALID_RENDER_TARGET_ID );
        (void)constructHIZ( source, RenderTargetNames::PREVIOUS_DEPTH[player], bufferInOut, false );
        _previousDepthHistoryValid[player] = true;
    }
#pragma endregion

#pragma region Command buffers, occlusion culling, etc
    bool GFXDevice::validateAndUploadDescriptorSets()
    {
        if ( _uniformUploadFailurePolicy.fatal() )
        {
            return false;
        }

        if (!uploadGPUBlock())
        {
            NOP();
        }

        thread_local DescriptorSetEntries setEntries{};

        // DescriptorSetUsage is already sorted by update frequency (PER_FRAME first, PER_DRAW last)
        for ( U8 i = 0u; i < to_base( DescriptorSetUsage::COUNT ); ++i )
        {
            const DescriptorSetUsage usage = static_cast<DescriptorSetUsage>(i);
            GFXDescriptorSet& set = _descriptorSets[to_base( usage )];
            DescriptorSetEntry& entry = setEntries[to_base(usage)];
            entry._set = &set.impl();
            entry._usage = usage;
            entry._isDirty = set.dirty();
            entry._stableBindingRevisions = &set.stableBindingRevisions();
            set.dirty( false );
        }

        if ( !_api->bindShaderResources( setEntries ) )
        {
            for ( auto& set : _descriptorSets )
            {
                set.dirty( true );
            }
            return false;
        }
        return true;
    }

    void GFXDevice::flushCommandBuffer( Handle<GFX::CommandBuffer>&& commandBuffer )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        LockGuard<Mutex> w_lock( _queuedCommandbufferLock );
        GFX::CommandBufferQueue& queue = context().activeWindow().getCurrentCommandBufferQueue();
        AddCommandBufferToQueue( queue, MOV(commandBuffer) );
    }

    void GFXDevice::flushCommandBufferInternal( Handle<GFX::CommandBuffer> commandBuffer )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const GFX::CommandBuffer* const buffer = GFX::Get( commandBuffer );
        const bool displayStageBuffer = std::strcmp( buffer->name().c_str(),
                                                     TypeUtil::RenderStageToString( RenderStage::DISPLAY ) ) == 0;
        const Rect<I32> initialViewport = activeViewport();
        const Rect<I32> initialScissor = activeScissor();

        _api->preFlushCommandBuffer( commandBuffer );

        const GFX::CommandBuffer::CommandList& commands = buffer->commands();
        for ( size_t commandIndex = 0u; commandIndex < commands.size(); ++commandIndex )
        {
            GFX::CommandBase* cmd = commands[commandIndex];
            if ( _gpuScopeTimingActive ) [[unlikely]]
            {
                switch ( cmd->type() )
                {
                    case GFX::CommandType::BEGIN_DEBUG_SCOPE: pushGPUScopeTimestamp( cmd->As<GFX::BeginDebugScopeCommand>()->_scopeName.c_str() ); break;
                    case GFX::CommandType::END_DEBUG_SCOPE: popGPUScopeTimestamp(); break;
                    case GFX::CommandType::MEMORY_BARRIER: break;
                    default: flushPendingGPUScopeTimestamp(); break;
                }
            }

            if ( IsSubmitCommand( cmd->type() ) && !validateAndUploadDescriptorSets() )
            {
                continue;
            }

            if ( cmd->type() == GFX::CommandType::DRAW_COMMANDS )
            {
                const GFX::DrawCommand& draw = *cmd->As<GFX::DrawCommand>();
                const bool trackBatching = _drawBatchingMetrics.enabled();

                GFX::IndirectBatchStop stop = GFX::IndirectBatchStop::NEXT_COMMANDS;
                if ( commandIndex > 0u && commands.size() - commandIndex > 2u &&
                     commands[commandIndex - 1u]->type() == GFX::CommandType::SEND_PUSH_CONSTANTS &&
                     commands[commandIndex + 1u]->type() == GFX::CommandType::SEND_PUSH_CONSTANTS &&
                     commands[commandIndex + 2u]->type() == GFX::CommandType::DRAW_COMMANDS )
                {
                    if ( draw._drawCommands.size() == 1u && _api->supportsIndirectDrawBatching( draw._drawCommands.front() ) )
                    {
                        GenericDrawCommand batch{};
                        const size_t consumed = GFX::CollectIndirectDrawBatch( commands, commandIndex, true,
                                                                                GetDeviceInformation()._maxDrawIndirectCount, batch,
                                                                                trackBatching ? &stop : nullptr );
                        if ( consumed > 0u )
                        {
                            if ( trackBatching )
                            {
                                _drawBatchingMetrics.observeDraw( commands, commandIndex, draw, consumed, batch._drawCount, stop );
                            }

                            PROFILE_SCOPE( "Batched indirect draw", Profiler::Category::Graphics );
                            GFX::DrawCommand combined{ MOV( batch ) };
                            const bool drawSubmitted = _api->flushCommand( &combined );
                            if ( displayStageBuffer && drawSubmitted )
                            {
                                _displayStageDrawSubmittedThisFrame = true;
                            }
                            commandIndex += consumed;
                            continue;
                        }
                    }
                    else
                    {
                        stop = GFX::IndirectBatchStop::UNSUPPORTED;
                    }
                }
                else if ( trackBatching && commands.size() - commandIndex <= 2u )
                {
                    stop = GFX::IndirectBatchStop::END_OF_BUFFER;
                }

                if ( trackBatching )
                {
                    _drawBatchingMetrics.observeDraw( commands, commandIndex, draw, 0u, 0u, stop );
                }
            }

            switch ( cmd->type() )
            {
                case GFX::CommandType::BEGIN_RENDER_PASS:
                    _passBindFailure = cmd->As<GFX::BeginRenderPassCommand>()->_descriptor._bindFailure;
                    break;
                case GFX::CommandType::END_RENDER_PASS:
                    _passBindFailure = nullptr;
                    break;
                case GFX::CommandType::READ_BUFFER_DATA:
                {
                    PROFILE_SCOPE( "READ_BUFFER_DATA", Profiler::Category::Graphics );

                    const GFX::ReadBufferDataCommand& crtCmd = *cmd->As<GFX::ReadBufferDataCommand>();
                    const U16 queueIndex = crtCmd._queueIndex == U16_MAX ? crtCmd._buffer->queueIndex() : crtCmd._queueIndex;

                    BufferReadbackRequest readback{};
                    readback._buffer = crtCmd._buffer;
                    readback._offsetElementCount = crtCmd._offsetElementCount;
                    readback._elementCount = crtCmd._elementCount;
                    readback._target = crtCmd._target;
                    readback._queueIndex = queueIndex;
                    readback._windowGUID = context().activeWindow().getGUID();

                    GFXBuffers::PerFrameBuffers* owner = nullptr;
                    {
                        LockGuard<Mutex> counterLock( _cullCounterLock );
                        for ( GFXBuffers::PerFrameBuffers& frameBuffers : _gfxBuffers._perFrameBuffers )
                        {
                            if ( frameBuffers._cullCounter.get() == crtCmd._buffer &&
                                 frameBuffers._cullCounterReadbacks.markInFlight( queueIndex ) )
                            {
                                owner = &frameBuffers;
                                readback._target = { frameBuffers._cullCounterReadbacks.readbackData( queueIndex ), sizeof( uint4 ) };
                                readback._completion = [this, owner, queueIndex]( const bool readSucceeded )
                                {
                                    LockGuard<Mutex> completionLock( _cullCounterLock );
                                    DIVIDE_UNUSED( owner->_cullCounterReadbacks.complete( queueIndex,
                                                                                           readSucceeded,
                                                                                           _lastCullCount,
                                                                                           _lastCompletedCullCounterSequence ) );
                                };
                                break;
                            }
                        }
                    }

                    const bool queued = _api->queueBufferReadback( MOV( readback ) );
                    if ( !queued && readback._completion )
                    {
                        readback._completion( false );
                    }
                } break;
                case GFX::CommandType::CLEAR_BUFFER_DATA:
                {
                    PROFILE_SCOPE( "CLEAR_BUFFER_DATA", Profiler::Category::Graphics );

                    const GFX::ClearBufferDataCommand& crtCmd = *cmd->As<GFX::ClearBufferDataCommand>();
                    if ( crtCmd._buffer != nullptr )
                    {
                        GFX::MemoryBarrierCommand memCmd{};
                        const U16 queueIndex = crtCmd._queueIndex == U16_MAX ? crtCmd._buffer->queueIndex() : crtCmd._queueIndex;
                        memCmd._bufferLocks.push_back( crtCmd._buffer->clearData( { crtCmd._offsetElementCount, crtCmd._elementCount }, queueIndex ) );
                        _api->flushCommand( &memCmd );
                    }
                } break;
                case GFX::CommandType::SET_VIEWPORT:
                {
                    PROFILE_SCOPE( "SET_VIEWPORT", Profiler::Category::Graphics );

                    setViewport( cmd->As<GFX::SetViewportCommand>()->_viewport );
                } break;
                case GFX::CommandType::PUSH_VIEWPORT:
                {
                    PROFILE_SCOPE( "PUSH_VIEWPORT", Profiler::Category::Graphics );

                    const GFX::PushViewportCommand* crtCmd = cmd->As<GFX::PushViewportCommand>();
                    _viewportStack.push( activeViewport() );
                    setViewport( crtCmd->_viewport );
                } break;
                case GFX::CommandType::POP_VIEWPORT:
                {
                    PROFILE_SCOPE( "POP_VIEWPORT", Profiler::Category::Graphics );

                    setViewport( _viewportStack.top() );
                    _viewportStack.pop();
                } break;
                case GFX::CommandType::SET_SCISSOR:
                {
                    PROFILE_SCOPE( "SET_SCISSOR", Profiler::Category::Graphics );
                    setScissor( cmd->As<GFX::SetScissorCommand>()->_rect );
                } break;
                case GFX::CommandType::SET_CAMERA:
                {
                    PROFILE_SCOPE( "SET_CAMERA", Profiler::Category::Graphics );

                    const GFX::SetCameraCommand* crtCmd = cmd->As<GFX::SetCameraCommand>();
                    renderFromCamera( crtCmd->_cameraSnapshot );
                } break;
                case GFX::CommandType::PUSH_CAMERA:
                {
                    PROFILE_SCOPE( "PUSH_CAMERA", Profiler::Category::Graphics );

                    const GFX::PushCameraCommand* crtCmd = cmd->As<GFX::PushCameraCommand>();
                    DIVIDE_ASSERT( _cameraSnapshots.size() < MAX_CAMERA_SNAPSHOTS, "GFXDevice::flushCommandBuffer error: PUSH_CAMERA stack too deep!" );

                    _cameraSnapshots.push( _activeCameraSnapshot );
                    renderFromCamera( crtCmd->_cameraSnapshot );
                } break;
                case GFX::CommandType::POP_CAMERA:
                {
                    PROFILE_SCOPE( "POP_CAMERA", Profiler::Category::Graphics );

                    renderFromCamera( _cameraSnapshots.top() );
                    _cameraSnapshots.pop();
                } break;
                case GFX::CommandType::SET_PREVIOUS_VIEW_PROJECTION:
                {
                    PROFILE_SCOPE( "SET_PREVIOUS_VIEW_PROJECTION", Profiler::Category::Graphics );

                    prevViewProjectionMatrix( cmd->As<GFX::SetPreviousViewProjectionCommand>()->_viewProjectionMatrix );
                } break;
                case GFX::CommandType::SET_CLIP_PLANES:
                {
                    PROFILE_SCOPE( "SET_CLIP_PLANES", Profiler::Category::Graphics );

                    setClipPlanes( cmd->As<GFX::SetClipPlanesCommand>()->_clippingPlanes );
                } break;
                case GFX::CommandType::SEND_PUSH_CONSTANTS:
                {
                    PROFILE_SCOPE("SEND_PUSH_CONSTANTS", Profiler::Category::Graphics);

                    cmd->As<GFX::SendPushConstantsCommand>()->_fastData.computeFlags();
                } break;
                case GFX::CommandType::BIND_SHADER_RESOURCES:
                {
                    PROFILE_SCOPE( "BIND_SHADER_RESOURCES", Profiler::Category::Graphics );

                    const auto resCmd = cmd->As<GFX::BindShaderResourcesCommand>();
                    if ( _resourceBindingMetrics.enabled() )
                    {
                        auto& counters = _resourceBindingMetrics.current();
                        ++counters._commands;
                        counters._materialCommands += resCmd->_resources != nullptr ? 1u : 0u;
                        counters._overrideSlots += resCmd->_set._bindingCount;
                    }
                    descriptorSet( resCmd->_usage ).update( *resCmd );

                } break;
                case GFX::CommandType::DRAW_COMMANDS:
                {
                    DIVIDE_ASSERT(!cmd->As<GFX::DrawCommand>()->_drawCommands.empty());
                } break;
                default: break;
            }

            const bool drawSubmitted = _api->flushCommand( cmd );
            if ( displayStageBuffer && drawSubmitted )
            {
                _displayStageDrawSubmittedThisFrame = true;
            }
        }

        GFXBuffers::PerFrameBuffers& frameBuffers = _gfxBuffers.crtBuffers();
        if ( !frameBuffers._camBufferWriteRanges.empty() )
        {
            for ( const BufferRange<>& writeRange : frameBuffers._camBufferWriteRanges )
            {
                GFX::MemoryBarrierCommand writeMemCmd{};
                BufferLock& lock = writeMemCmd._bufferLocks.emplace_back();
                lock._buffer = frameBuffers._camDataBuffer->getBufferImpl();
                lock._range = writeRange;
                lock._type = BufferSyncUsage::CPU_WRITE_TO_GPU_READ;
                _api->flushCommand( &writeMemCmd );
            }

            frameBuffers._camBufferWriteRanges.clear();
        }

        _api->postFlushCommandBuffer( commandBuffer );

        setViewport( initialViewport );
        setScissor( initialScissor );

        // Descriptor sets are only valid per command buffer they are submitted in. If we finish the command buffer submission,
        // we mark them as dirty so that the next command buffer can bind them again even if the data is the same
        // We always check the dirty flags before any draw/compute command by calling "validateAndUploadDescriptorSets" beforehand
        for ( auto& set : _descriptorSets )
        {
            set.dirty( true );
        }
        descriptorSet( DescriptorSetUsage::PER_DRAW ).clear();
    }

    void GFXDevice::AddDebugMessage(const char* message, const U32 id)
    {
        s_lastInsertedDebugMessage = { message, id };
    }

    void GFXDevice::PushDebugMessage(const char* message, const U32 id)
    {
        DIVIDE_ASSERT(s_debugScopeDepth < Config::MAX_DEBUG_SCOPE_DEPTH);
        s_debugScope[s_debugScopeDepth++] = { message, id };
    }

    void GFXDevice::PopDebugMessage()
    {
        DIVIDE_ASSERT(s_debugScopeDepth > 0u);
        s_debugScope[--s_debugScopeDepth] = {};
    }

    void GFXDevice::ClearDebugMessages()
    {
        s_lastInsertedDebugMessage = {};
        for (auto& scope : s_debugScope)
        {
            scope = {};
        }
        s_debugScopeDepth = 0u;
    }

    /// Transform our depth buffer to a HierarchicalZ buffer (for occlusion queries and screen space reflections)
    /// Based on RasterGrid implementation: http://rastergrid.com/blog/2010/10/hierarchical-z-map-based-occlusion-culling/
    /// Modified with nVidia sample code: https://github.com/nvpro-samples/gl_occlusion_culling
    std::pair<Handle<Texture>, SamplerDescriptor> GFXDevice::constructHIZ( RenderTargetID depthBuffer, RenderTargetID HiZTarget, GFX::CommandBuffer& cmdBufferInOut, const bool dilateBaseLevel )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        DIVIDE_ASSERT( depthBuffer != HiZTarget );

        const RTAttachment* SrcAtt = _rtPool->getRenderTarget( depthBuffer )->getAttachment( RTAttachmentType::DEPTH );
        const RTAttachment* HiZAtt = _rtPool->getRenderTarget( HiZTarget )->getAttachment( RTAttachmentType::COLOUR );
        ResourcePtr<Texture> HiZTex = Get(HiZAtt->texture());
        DIVIDE_ASSERT( HiZTex->descriptor()._mipMappingState == (dilateBaseLevel ? MipMappingState::MANUAL : MipMappingState::OFF) );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( cmdBufferInOut )->_scopeName = dilateBaseLevel ? "Construct Hi-Z" : "Capture Previous Depth";
        GFX::EnqueueCommand<GFX::BindPipelineCommand>( cmdBufferInOut )->_pipeline = _hIZPipeline;

        U32 twidth = HiZTex->width();
        U32 theight = HiZTex->height();
        // Level 0 reads the depth buffer, so start from its real size; each later level reads the previous HiZ mip.
        U32 owidth = Get( SrcAtt->texture() )->width();
        U32 oheight = Get( SrcAtt->texture() )->height();
        DIVIDE_ASSERT( dilateBaseLevel || (HiZTex->mipCount() == 1u && owidth == twidth && oheight == theight) );

        for ( U16 i = 0u; i < HiZTex->mipCount(); ++i )
        {
            twidth = twidth < 1u ? 1u : twidth;
            theight = theight < 1u ? 1u : theight;

            ImageView outImage = HiZTex->getView( { i, 1u } );

            const ImageView inImage = i == 0u ? Get(SrcAtt->texture())->getView( ) 
                                              : HiZTex->getView( { to_U16(i - 1u), 1u }, { 0u, 1u });

            
            GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( cmdBufferInOut )->_textureLayoutChanges.emplace_back(TextureLayoutChange
            {
                ._targetView = outImage,
                ._sourceLayout = ImageUsage::SHADER_READ,
                ._targetLayout = ImageUsage::SHADER_WRITE
            });
            
            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( cmdBufferInOut );
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::IMAGE_0, ShaderStageVisibility::COMPUTE );
                Set(binding._data, outImage, ImageUsage::SHADER_WRITE);
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::COMPUTE );
                Set( binding._data, inImage, HiZAtt->_descriptor._sampler );
            }

            PushConstantsStruct& pushConstants = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( cmdBufferInOut )->_fastData;
            pushConstants.data[0]._vec[0].set( owidth, oheight, twidth, theight );
            pushConstants.data[0]._vec[1].x = i == 0u && dilateBaseLevel ? 1.f : 0.f;

            GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( cmdBufferInOut )->_workGroupSize =
            {
                getGroupCount( twidth, DEPTH_REDUCE_LOCAL_SIZE ),
                getGroupCount( theight, DEPTH_REDUCE_LOCAL_SIZE ),
                1u
            };

            owidth = twidth;
            oheight = theight;
            twidth /= 2;
            theight /= 2;

            GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( cmdBufferInOut )->_textureLayoutChanges.emplace_back(TextureLayoutChange
            {
                ._targetView = outImage,
                ._sourceLayout = ImageUsage::SHADER_WRITE,
                ._targetLayout = ImageUsage::SHADER_READ
            });
        }

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( cmdBufferInOut );

        return { HiZAtt->texture(), HiZAtt->_descriptor._sampler };
    }

    void GFXDevice::occlusionCull( const RenderPass::PassData& passData,
                                   const Handle<Texture> hizBuffer,
                                   const SamplerDescriptor sampler,
                                   const CameraSnapshot& cameraSnapshot,
                                   const bool countCulledNodes,
                                   GFX::CommandBuffer& bufferInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const U32 cmdCount = *passData._lastCommandCount;
        if ( cmdCount == 0u || !enableOcclusionCulling() )
        {
            GFX::EnqueueCommand<GFX::AddDebugMessageCommand>( bufferInOut )->_msg = "Occlusion Culling Skipped";
            return;
        }

        OcclusionCullDispatch dispatch{};
        const DeviceInformation& deviceInfo = GetDeviceInformation();
        if ( !TryPlanOcclusionCullDispatch( cmdCount, deviceInfo._maxWorkgroupCount[0], deviceInfo._maxWorkgroupCount[1], dispatch ) )
        {
            Console::warnfn( "Hi-Z occlusion skipped: {} commands exceed compute dispatch limits ({} x {})",
                             cmdCount, deviceInfo._maxWorkgroupCount[0], deviceInfo._maxWorkgroupCount[1] );
            GFX::EnqueueCommand<GFX::AddDebugMessageCommand>( bufferInOut )->_msg = "Occlusion Culling Skipped: Dispatch Limit";
            return;
        }

        ResourcePtr<Texture> hizTex = Get(hizBuffer);

        LockGuard<Mutex> counterLock( _cullCounterLock );
        GFXBuffers::PerFrameBuffers& frameBuffers = _gfxBuffers.crtBuffers();
        ShaderBuffer* cullBuffer = frameBuffers._cullCounter.get();
        bool collectStats = queryPerformanceStats() && countCulledNodes;
        U16 counterQueueIndex = U16_MAX;
        if ( collectStats )
        {
            const U64 sequence = _nextCullCounterSequence + 1u;
            const U16 reserved = frameBuffers._cullCounterReadbacks.reserve( cullBuffer->queueIndex(), sequence );
            if ( reserved != U16_MAX )
            {
                while ( cullBuffer->queueIndex() != reserved )
                {
                    cullBuffer->incQueue();
                }
                counterQueueIndex = reserved;
                _nextCullCounterSequence = sequence;
            }
            collectStats = counterQueueIndex != U16_MAX;
        }
        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Occlusion Cull";

        if ( collectStats )
        {
            GFX::ClearBufferDataCommand clearAtomicCounter{};
            clearAtomicCounter._buffer = cullBuffer;
            clearAtomicCounter._offsetElementCount = 0u;
            clearAtomicCounter._elementCount = 1u;
            clearAtomicCounter._queueIndex = counterQueueIndex;
            GFX::EnqueueCommand( bufferInOut, clearAtomicCounter );
        }

        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _hIZCullPipeline;
        {
            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::COMPUTE );
            Set( binding._data, hizTex->getView(), sampler );
        }
        {
            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::ATOMIC_COUNTER, ShaderStageVisibility::COMPUTE );
            Set( binding._data, cullBuffer, { 0u, 1u });
        }

        passData._uniforms->set( _ID( "dvd_countCulledItems" ), PushConstantType::UINT, collectStats ? 1u : 0u );
        passData._uniforms->set( _ID( "dvd_numEntities" ), PushConstantType::UINT, cmdCount );
        passData._uniforms->set( _ID( "dvd_viewSize" ), PushConstantType::VEC2, float2( hizTex->width(), hizTex->height() ) );
        passData._uniforms->set( _ID( "dvd_frustumPlanes" ), PushConstantType::VEC4, cameraSnapshot._frustumPlanes );

        auto pushConstantsCmd = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut );

        pushConstantsCmd->_uniformData = passData._uniforms;

        PushConstantsStruct& fastConstants = pushConstantsCmd->_fastData;
        mat4<F32>::Multiply( cameraSnapshot._projectionMatrix, cameraSnapshot._viewMatrix, fastConstants.data[0] );
        fastConstants.data[1] = cameraSnapshot._viewMatrix;

        GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize = { dispatch._groupsX, dispatch._groupsY, 1u };

        if ( collectStats )
        {
            // Occlusion counter writes must be visible to the deferred host read.
            GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back(BufferLock
            {
                ._range = {0u, U32_MAX },
                ._type = BufferSyncUsage::GPU_WRITE_TO_CPU_READ,
                ._buffer = cullBuffer->getBufferImpl()
            });
        }

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );

        if ( collectStats )
        {
            GFX::ReadBufferDataCommand readAtomicCounter;
            readAtomicCounter._buffer = cullBuffer;
            readAtomicCounter._target = { frameBuffers._cullCounterReadbacks.readbackData( counterQueueIndex ), sizeof( uint4 ) };
            readAtomicCounter._offsetElementCount = 0;
            readAtomicCounter._elementCount = 1;
            readAtomicCounter._queueIndex = counterQueueIndex;
            GFX::EnqueueCommand( bufferInOut, readAtomicCounter );

            cullBuffer->incQueue();
        }
    }

    void GFXDevice::patchInstanceCounts( ShaderBuffer* countBuffer, const U32 recordOffset, const U32 recordCount, GFX::CommandBuffer& bufferInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if ( countBuffer == nullptr || recordCount == 0u )
        {
            return;
        }

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Patch Instance Counts";
        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _instanceCountPatchPipeline;
        {
            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::SSBO_0, ShaderStageVisibility::COMPUTE );
            Set( binding._data, countBuffer, { 0u, countBuffer->getPrimitiveCount() } );
        }

        // Fast constants are copied into the command, so consecutive passes cannot overwrite each other's ranges.
        auto pushConstantsCmd = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut );
        pushConstantsCmd->_fastData.data[0] = MAT4_ZERO;
        pushConstantsCmd->_fastData.data[0].m[0][0] = to_F32( recordOffset );
        pushConstantsCmd->_fastData.data[0].m[0][1] = to_F32( recordCount );

        GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize =
        {
            (recordCount + INSTANCE_COUNT_PATCH_GROUP_SIZE - 1u) / INSTANCE_COUNT_PATCH_GROUP_SIZE, 1u, 1u
        };
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }
#pragma endregion

#pragma region Drawing functions
    void GFXDevice::drawTextureInViewport( const ImageView& texture, const SamplerDescriptor sampler, const Rect<I32>& viewport, const bool convertToSrgb, const bool drawToDepthOnly, bool isUserInterface, GFX::CommandBuffer& bufferInOut )
    {
        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Draw Texture In Viewport";
        GFX::EnqueueCommand<GFX::PushCameraCommand>( bufferInOut )->_cameraSnapshot = Camera::GetUtilityCamera( Camera::UtilityCamera::_2D )->snapshot();
        GFX::EnqueueCommand( bufferInOut, drawToDepthOnly ? _drawFSDepthPipelineCmd : isUserInterface ? _drawFSTexturePipelineBlendCmd : _drawFSTexturePipelineCmd );

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
        Set( binding._data, texture, sampler );

        GFX::EnqueueCommand<GFX::PushViewportCommand>( bufferInOut )->_viewport = viewport;

        if ( !drawToDepthOnly )
        {
            auto& settings = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut)->_fastData.data[0]._vec[0];
            settings.x = convertToSrgb ? 1.f : 0.f;
            settings.y = isUserInterface ? 1.f : 0.f;
        }

        GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();
        GFX::EnqueueCommand<GFX::PopViewportCommand>( bufferInOut );
        GFX::EnqueueCommand<GFX::PopCameraCommand>( bufferInOut );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }
#pragma endregion

#pragma region Debug utilities
    void GFXDevice::renderDebugUI( const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        constexpr I32 padding = 5;

        if constexpr( Config::ENABLE_GPU_VALIDATION )
        {
            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Render Debug Views";

            renderDebugViews(
                Rect<I32>( targetViewport.x + padding,
                           targetViewport.y + padding,
                           targetViewport.z - padding,
                           targetViewport.w - padding ),
                padding,
                bufferInOut,
                memCmdInOut);

            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }
    }

    void GFXDevice::initDebugViews()
    {
        if ( _debugViews.beginDefaultViewInitialization() )
        {
            const auto attachmentSource = []( const RTAttachment* attachment ) -> DebugView::AttachmentSource
            {
                return [attachment]()
                {
                    return attachment;
                };
            };

            DebugView_ptr HiZ = std::make_shared<DebugView>();
            HiZ->_shader = _renderTargetDraw;
            HiZ->_attachmentSource = attachmentSource( renderTargetPool().getRenderTarget( RenderTargetNames::UTILS.HI_Z )->getAttachment( RTAttachmentType::COLOUR ) );
            HiZ->_name = "Hierarchical-Z";
            HiZ->_shaderData.set( _ID( "lodLevel" ), PushConstantType::FLOAT, 0.f );
            HiZ->_shaderData.set( _ID( "channelsArePacked" ), PushConstantType::UINT, 0u );
            HiZ->_shaderData.set( _ID( "startChannel" ), PushConstantType::UINT, 0u );
            HiZ->_shaderData.set( _ID( "channelCount" ), PushConstantType::UINT, 1u );
            HiZ->_shaderData.set( _ID( "skipLinearisation" ), PushConstantType::UINT, 1u );
            HiZ->_cycleMips = true;

            DebugView_ptr DepthPreview = std::make_shared<DebugView>();
            DepthPreview->_shader = _previewDepthMapShader;
            DepthPreview->_attachmentSource = attachmentSource( renderTargetPool().getRenderTarget( RenderTargetNames::SCREEN )->getAttachment( RTAttachmentType::DEPTH ) );
            DepthPreview->_name = "Depth Buffer";
            DepthPreview->_shaderData.set( _ID( "lodLevel" ), PushConstantType::FLOAT, 0.0f );
            DepthPreview->_shaderData.set( _ID( "_zPlanes" ), PushConstantType::VEC2, float2( Camera::s_minNearZ, _context.config().runtime.cameraViewDistance ) );

            DebugView_ptr NormalPreview = std::make_shared<DebugView>();
            NormalPreview->_shader = _renderTargetDraw;
            NormalPreview->_attachmentSource = [this]()
            {
                return displayNormalsAttachment();
            };
            NormalPreview->_name = "Normals";
            NormalPreview->_shaderData.set( _ID( "lodLevel" ), PushConstantType::FLOAT, 0.0f );
            NormalPreview->_shaderData.set( _ID( "channelsArePacked" ), PushConstantType::UINT, 1u );
            NormalPreview->_shaderData.set( _ID( "startChannel" ), PushConstantType::UINT, 0u );
            NormalPreview->_shaderData.set( _ID( "channelCount" ), PushConstantType::UINT, 2u );
            NormalPreview->_shaderData.set( _ID( "multiplier" ), PushConstantType::FLOAT, 1.0f );
            NormalPreview->_shaderData.set( _ID( "scaleAndBias" ), PushConstantType::UINT, 1u );
            NormalPreview->_shaderData.set( _ID( "skipLinearisation" ), PushConstantType::UINT, 1u );

            DebugView_ptr VelocityPreview = std::make_shared<DebugView>();
            VelocityPreview->_shader = _renderTargetDraw;
            VelocityPreview->_attachmentSource = attachmentSource( renderTargetPool().getRenderTarget( RenderTargetNames::SCREEN )->getAttachment( RTAttachmentType::COLOUR, ScreenTargets::VELOCITY ) );
            VelocityPreview->_name = "Velocity Map";
            VelocityPreview->_shaderData.set( _ID( "lodLevel" ), PushConstantType::FLOAT, 0.0f );
            VelocityPreview->_shaderData.set( _ID( "scaleAndBias" ), PushConstantType::UINT, 1u );
            VelocityPreview->_shaderData.set( _ID( "normalizeOutput" ), PushConstantType::UINT, 0u );
            VelocityPreview->_shaderData.set( _ID( "channelsArePacked" ), PushConstantType::UINT, 0u );
            VelocityPreview->_shaderData.set( _ID( "startChannel" ), PushConstantType::UINT, 0u );
            VelocityPreview->_shaderData.set( _ID( "channelCount" ), PushConstantType::UINT, 2u );
            VelocityPreview->_shaderData.set( _ID( "multiplier" ), PushConstantType::FLOAT, 5.0f );
            VelocityPreview->_shaderData.set( _ID( "skipLinearisation" ), PushConstantType::UINT, 1u );

            DebugView_ptr SSAOPreview = std::make_shared<DebugView>();
            SSAOPreview->_shader = _renderTargetDraw;
            SSAOPreview->_attachmentSource = attachmentSource( renderTargetPool().getRenderTarget( RenderTargetNames::SSAO_RESULT )->getAttachment( RTAttachmentType::COLOUR ) );
            SSAOPreview->_name = "SSAO Map";
            SSAOPreview->_shaderData.set( _ID( "lodLevel" ), PushConstantType::FLOAT, 0.0f );
            SSAOPreview->_shaderData.set( _ID( "channelsArePacked" ), PushConstantType::UINT, 0u );
            SSAOPreview->_shaderData.set( _ID( "startChannel" ), PushConstantType::UINT, 0u );
            SSAOPreview->_shaderData.set( _ID( "channelCount" ), PushConstantType::UINT, 1u );
            SSAOPreview->_shaderData.set( _ID( "multiplier" ), PushConstantType::FLOAT, 1.0f );  
            SSAOPreview->_shaderData.set( _ID( "skipLinearisation" ), PushConstantType::UINT, 1u );
            
            DebugView_ptr BloomPreview = std::make_shared<DebugView>();
            BloomPreview->_shader = _renderTargetDraw;
            BloomPreview->_attachmentSource = attachmentSource( renderTargetPool().getRenderTarget( RenderTargetNames::BLOOM_RESULT )->getAttachment( RTAttachmentType::COLOUR ) );
            BloomPreview->_name = "BLOOM Map";
            BloomPreview->_shaderData.set(_ID("lodLevel"), PushConstantType::FLOAT, 0.0f);
            BloomPreview->_shaderData.set(_ID("channelsArePacked"), PushConstantType::UINT, 0u);
            BloomPreview->_shaderData.set(_ID("startChannel"), PushConstantType::UINT, 0u);
            BloomPreview->_shaderData.set(_ID("channelCount"), PushConstantType::UINT, 3u);
            BloomPreview->_shaderData.set( _ID( "multiplier" ), PushConstantType::FLOAT, 1.0f );
            BloomPreview->_shaderData.set( _ID( "skipLinearisation" ), PushConstantType::UINT, 1u );

            DebugView_ptr AlphaAccumulationHigh = std::make_shared<DebugView>();
            AlphaAccumulationHigh->_shader = _renderTargetDraw;
            AlphaAccumulationHigh->_attachmentSource = attachmentSource( renderTargetPool().getRenderTarget( RenderTargetNames::OIT )->getAttachment( RTAttachmentType::COLOUR, ScreenTargets::ALBEDO ) );
            AlphaAccumulationHigh->_name = "Alpha Accumulation High";
            AlphaAccumulationHigh->_shaderData.set( _ID( "lodLevel" ), PushConstantType::FLOAT, 0.0f );
            AlphaAccumulationHigh->_shaderData.set( _ID( "channelsArePacked" ), PushConstantType::UINT, 0u );
            AlphaAccumulationHigh->_shaderData.set( _ID( "startChannel" ), PushConstantType::UINT, 0u );
            AlphaAccumulationHigh->_shaderData.set( _ID( "channelCount" ), PushConstantType::UINT, 4u );
            AlphaAccumulationHigh->_shaderData.set( _ID( "multiplier" ), PushConstantType::FLOAT, 1.0f );
            AlphaAccumulationHigh->_shaderData.set( _ID( "skipLinearisation" ), PushConstantType::UINT, 1u );

            DebugView_ptr AlphaRevealageHigh = std::make_shared<DebugView>();
            AlphaRevealageHigh->_shader = _renderTargetDraw;
            AlphaRevealageHigh->_attachmentSource = attachmentSource( renderTargetPool().getRenderTarget( RenderTargetNames::OIT )->getAttachment( RTAttachmentType::COLOUR, ScreenTargets::NORMALS ) );
            AlphaRevealageHigh->_name = "Alpha Revealage High";
            AlphaRevealageHigh->_shaderData.set( _ID( "lodLevel" ), PushConstantType::FLOAT, 0.0f );
            AlphaRevealageHigh->_shaderData.set( _ID( "channelsArePacked" ), PushConstantType::UINT, 0u );
            AlphaRevealageHigh->_shaderData.set( _ID( "startChannel" ), PushConstantType::UINT, 3u );
            AlphaRevealageHigh->_shaderData.set( _ID( "channelCount" ), PushConstantType::UINT, 1u );
            AlphaRevealageHigh->_shaderData.set( _ID( "multiplier" ), PushConstantType::FLOAT, 1.0f );
            AlphaRevealageHigh->_shaderData.set( _ID( "skipLinearisation" ), PushConstantType::UINT, 1u );

            SamplerDescriptor lumaSampler = {};
            lumaSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
            lumaSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
            lumaSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
            lumaSampler._minFilter = TextureFilter::NEAREST;
            lumaSampler._magFilter = TextureFilter::NEAREST;
            lumaSampler._mipSampling = TextureMipSampling::NONE;
            lumaSampler._anisotropyLevel = 0u;

            const RenderTargetHandle& edgeRTHandle = getRenderer().postFX().getFilterBatch().edgesRT();

            DebugView_ptr Edges = std::make_shared<DebugView>();
            Edges->_shader = _renderTargetDraw;
            Edges->_texture = renderTargetPool().getRenderTarget( edgeRTHandle._targetID )->getAttachment( RTAttachmentType::COLOUR )->texture();
            Edges->_sampler = renderTargetPool().getRenderTarget( edgeRTHandle._targetID )->getAttachment( RTAttachmentType::COLOUR )->_descriptor._sampler;
            Edges->_name = "Edges";
            Edges->_shaderData.set( _ID( "lodLevel" ), PushConstantType::FLOAT, 0.0f );
            Edges->_shaderData.set( _ID( "channelsArePacked" ), PushConstantType::UINT, 0u );
            Edges->_shaderData.set( _ID( "startChannel" ), PushConstantType::UINT, 0u );
            Edges->_shaderData.set( _ID( "channelCount" ), PushConstantType::UINT, 4u );
            Edges->_shaderData.set( _ID( "multiplier" ), PushConstantType::FLOAT, 1.0f );
            Edges->_shaderData.set( _ID( "skipLinearisation" ), PushConstantType::UINT, 1u );

            addDebugView( HiZ );
            addDebugView( DepthPreview );
            addDebugView( NormalPreview );
            addDebugView( VelocityPreview );
            addDebugView( SSAOPreview );
            addDebugView( BloomPreview );
            addDebugView( AlphaAccumulationHigh );
            addDebugView( AlphaRevealageHigh );
            for ( PlayerIndex player = 0u; player < Config::MAX_LOCAL_PLAYER_COUNT; ++player )
            {
                DebugView_ptr Luminance = std::make_shared<DebugView>();
                Luminance->_shader = _renderTargetDraw;
                Luminance->_texture = getRenderer().postFX().getFilterBatch().luminanceTex( player );
                Luminance->_sampler = lumaSampler;
                Luminance->_name = Util::StringFormat( "Luminance (player {})", player + 1u );
                Luminance->_availability = [this, player]() { return getRenderer().postFX().getFilterBatch().viewActive( player ); };
                Luminance->_shaderData.set( _ID( "lodLevel" ), PushConstantType::FLOAT, 0.0f );
                Luminance->_shaderData.set( _ID( "channelsArePacked" ), PushConstantType::UINT, 0u );
                Luminance->_shaderData.set( _ID( "startChannel" ), PushConstantType::UINT, 0u );
                Luminance->_shaderData.set( _ID( "channelCount" ), PushConstantType::UINT, 1u );
                Luminance->_shaderData.set( _ID( "multiplier" ), PushConstantType::FLOAT, 1.0f );
                Luminance->_shaderData.set( _ID( "skipLinearisation" ), PushConstantType::UINT, 1u );
                addDebugView( Luminance );
            }
            addDebugView( Edges );
        }
    }

    void GFXDevice::renderDebugViews( const Rect<I32> targetViewport, const I32 padding, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        static size_t labelStyleHash = TextLabelStyle( Font::DROID_SERIF_BOLD, UColour4( 196 ), 96 ).getHash();

        thread_local vector<std::tuple<string, I32, Rect<I32>>> labelStack;

        initDebugViews();

        LockGuard<Mutex> lock( _debugViews._lock );
        const auto& views = _debugViews._active;
        constexpr I32 columnCount = 6u;
        I32 viewCount = to_I32( views.size() );
        for ( const auto& view : views )
        {
            if ( !view->_enabled || !view->available() )
            {
                --viewCount;
            }
        }

        if ( viewCount == 0 )
        {
            return;
        }

        labelStack.resize( 0 );

        const I32 screenWidth = targetViewport.z - targetViewport.x;
        const I32 screenHeight = targetViewport.w - targetViewport.y;
        const F32 aspectRatio = to_F32( screenWidth ) / screenHeight;

        const I32 viewportWidth = (screenWidth / columnCount) - (padding * (columnCount - 1u));
        const I32 viewportHeight = to_I32( viewportWidth / aspectRatio ) - padding;
        Rect<I32> viewport( targetViewport.z - viewportWidth, targetViewport.y, viewportWidth, viewportHeight );

        const I32 initialOffsetX = viewport.x;

        PipelineDescriptor pipelineDesc{};
        pipelineDesc._stateBlock = _state2DRendering;
        pipelineDesc._shaderProgramHandle = INVALID_HANDLE<ShaderProgram>;
        pipelineDesc._primitiveTopology = PrimitiveTopology::TRIANGLES;

        const Rect<I32> previousViewport = activeViewport();

        Pipeline* crtPipeline = nullptr;
        U16 idx = 0u;
        const I32 mipTimer = to_I32( std::ceil( Time::App::ElapsedMilliseconds() / 750.0f ) );
        for ( U16 i = 0; i < to_U16( views.size() ); ++i )
        {
            if ( !views[i]->_enabled || !views[i]->available() )
            {
                continue;
            }

            const DebugView_ptr& view = views[i];

            if ( view->_attachmentSource )
            {
                const RTAttachment* attachment = view->_attachmentSource();
                view->_texture = attachment->texture();
                view->_sampler = attachment->_descriptor._sampler;
            }

            // The preview shader reads a sampler2D; multisampled attachments that skip auto-resolve (OIT under MSAA) cannot be shown.
            if ( Get( view->_texture )->descriptor()._msaaSamples > 0u )
            {
                continue;
            }

            if ( view->_cycleMips )
            {
                const F32 lodLevel = to_F32( mipTimer % Get(view->_texture)->mipCount() );
                view->_shaderData.set( _ID( "lodLevel" ), PushConstantType::FLOAT, lodLevel );
                labelStack.emplace_back( Util::StringFormat( "Mip level: {}", to_U8( lodLevel ) ), viewport.sizeY * 4, viewport );
            }
            const Handle<ShaderProgram> crtShader = pipelineDesc._shaderProgramHandle;
            const Handle<ShaderProgram> newShader = view->_shader;

            if ( crtShader != newShader )
            {
                pipelineDesc._shaderProgramHandle = view->_shader;
                crtPipeline = newPipeline( pipelineDesc );
            }

            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = crtPipeline;
            GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_uniformData = &view->_shaderData;
            GFX::EnqueueCommand<GFX::SetViewportCommand>( bufferInOut )->_viewport.set( viewport );

            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            DescriptorSetBinding& binding = AddBinding( *cmd, view->_textureBindSlot, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, view->_texture, view->_sampler );

            GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();

            if ( !view->_name.empty() )
            {
                labelStack.emplace_back( view->_name, viewport.sizeY, viewport );
            }
            if ( idx > 0 && idx % (columnCount - 1) == 0 )
            {
                viewport.y += viewportHeight + targetViewport.y;
                viewport.x = initialOffsetX;
                idx = 0u;
            }
            else
            {
                viewport.x -= viewportWidth + targetViewport.x;
                ++idx;
            }
        }

        GFX::EnqueueCommand<GFX::PushCameraCommand>( bufferInOut )->_cameraSnapshot = Camera::GetUtilityCamera( Camera::UtilityCamera::_2D )->snapshot();
        // Draw labels at the end to reduce number of state changes
        TextElement text( labelStyleHash, RelativePosition2D{ ._x = RelativeValue{ ._scale = 0.1f, ._offset = 0.0f }, ._y = RelativeValue{ ._scale = 0.1f, ._offset = 0.0f } } );
        for ( const auto& [labelText, viewportOffsetY, viewportIn] : labelStack )
        {
            GFX::EnqueueCommand<GFX::SetViewportCommand>( bufferInOut )->_viewport.set( viewportIn );

            text.position()._y._offset = to_F32( viewportOffsetY );
            text.text( labelText.c_str(), false );
            _context.gui().drawText( TextElementBatch{ text }, viewportIn, bufferInOut, memCmdInOut, false );
        }
        GFX::EnqueueCommand<GFX::PopCameraCommand>( bufferInOut );
        GFX::EnqueueCommand<GFX::SetViewportCommand>( bufferInOut )->_viewport.set( previousViewport );
    }

    bool DebugViewRegistry::beginDefaultViewInitialization()
    {
        LockGuard<Mutex> lock( _lock );
        return !std::exchange( _defaultViewsInitialized, true );
    }

    DebugView* DebugViewRegistry::add( const DebugView_ptr& view )
    {
        LockGuard<Mutex> lock( _lock );

        _active.push_back( view );

        if ( _active.back()->_sortIndex == -1 )
        {
            _active.back()->_sortIndex = to_I16( _active.size() );
        }

        eastl::sort( eastl::begin( _active ),
                     eastl::end( _active ),
                     []( const std::shared_ptr<DebugView>& a, const std::shared_ptr<DebugView>& b ) noexcept -> bool
                     {
                         return std::pair{ a->_groupID, a->_sortIndex } < std::pair{ b->_groupID, b->_sortIndex };
                     } );

        return view.get();
    }

    bool DebugViewRegistry::remove( const DebugView* view )
    {
        LockGuard<Mutex> lock( _lock );
        if ( view == nullptr )
        {
            return false;
        }

        bool removed = false;
        for ( auto it = _active.begin(); it != _active.end(); )
        {
            if ( it->get() == view )
            {
                _retired.push_back( *it );
                it = _active.erase( it );
                removed = true;
            }
            else
            {
                ++it;
            }
        }
        return removed;
    }

    void DebugViewRegistry::releaseRetired()
    {
        LockGuard<Mutex> lock( _lock );
        _retired.clear();
    }

    void DebugViewRegistry::clear()
    {
        LockGuard<Mutex> lock( _lock );
        _active.clear();
        _retired.clear();
        _defaultViewsInitialized = false;
    }

    void DebugViewRegistry::getNames( vector<std::tuple<string, I16, I16, bool>>& namesOut ) const
    {
        LockGuard<Mutex> lock( _lock );
        namesOut.clear();
        for ( const auto& view : _active )
        {
            if ( view->available() )
            {
                namesOut.emplace_back( view->_name, view->_groupID, view->_sortIndex, view->_enabled.load( std::memory_order_relaxed ) );
            }
        }
    }

    DebugView* GFXDevice::addDebugView( const std::shared_ptr<DebugView>& view )
    {
        return _debugViews.add( view );
    }

    bool GFXDevice::removeDebugView( DebugView* view )
    {
        return _debugViews.remove( view );
    }

    void GFXDevice::toggleDebugView( const I16 index, const bool state )
    {
        LockGuard<Mutex> lock( _debugViews._lock );
        for ( auto& view : _debugViews._active )
        {
            if ( view->_sortIndex == index )
            {
                view->_enabled = state;
                break;
            }
        }
    }

    void GFXDevice::toggleDebugGroup( I16 group, const bool state )
    {
        LockGuard<Mutex> lock( _debugViews._lock );
        for ( auto& view : _debugViews._active )
        {
            if ( view->_groupID == group )
            {
                view->_enabled = state;
            }
        }
    }

    bool GFXDevice::getDebugGroupState( I16 group ) const
    {
        LockGuard<Mutex> lock( _debugViews._lock );
        for ( const auto& view : _debugViews._active )
        {
            if ( view->_groupID == group )
            {
                if ( !view->_enabled )
                {
                    return false;
                }
            }
        }

        return true;
    }

    void GFXDevice::getDebugViewNames( vector<std::tuple<string, I16, I16, bool>>& namesOut )
    {
        _debugViews.getNames( namesOut );
    }

    PipelineDescriptor& GFXDevice::getDebugPipeline( const IM::BaseDescriptor& descriptor ) noexcept
    {
        if ( descriptor.noDepth )
        {
            return (descriptor.noCull ? _debugGizmoPipelineNoCullNoDepth : _debugGizmoPipelineNoDepth);
        }
        else if ( descriptor.noCull )
        {
            return _debugGizmoPipelineNoCull;
        }

        return _debugGizmoPipeline;
    }

    void GFXDevice::debugDrawLines( const I64 ID, const IM::LineDescriptor descriptor ) noexcept
    {
        _debugLines.add( ID, descriptor );
    }

    void GFXDevice::debugDrawLines( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        LockGuard<Mutex> r_lock( _debugLines._dataLock );

        const size_t lineCount = _debugLines.size();
        for ( size_t f = 0u; f < lineCount; ++f )
        {
            auto& data = _debugLines._debugData[f];
            if ( data._frameLifeTime == 0u )
            {
                continue;
            }

            IMPrimitive*& linePrimitive = _debugLines._debugPrimitives[f];
            if ( linePrimitive == nullptr )
            {
                linePrimitive = newIMP( Util::StringFormat( "DebugLine_{}", f ).c_str() );
            }
            // Slots are reused across descriptors, so the depth and cull state is picked per draw
            linePrimitive->setPipelineDescriptor( getDebugPipeline( data._descriptor ) );

            linePrimitive->forceWireframe( data._descriptor.wireframe );
            linePrimitive->fromLines( data._descriptor );
            linePrimitive->getCommandBuffer( data._descriptor.worldMatrix, bufferInOut, memCmdInOut );
        }
    }

    void GFXDevice::debugDrawBox( const I64 ID, const IM::BoxDescriptor descriptor ) noexcept
    {
        _debugBoxes.add( ID, descriptor );
    }

    void GFXDevice::debugDrawBoxes( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        LockGuard<Mutex> r_lock( _debugBoxes._dataLock );
        const size_t boxesCount = _debugBoxes.size();
        for ( U32 f = 0u; f < boxesCount; ++f )
        {
            auto& data = _debugBoxes._debugData[f];
            if ( data._frameLifeTime == 0u )
            {
                continue;
            }

            IMPrimitive*& boxPrimitive = _debugBoxes._debugPrimitives[f];
            if ( boxPrimitive == nullptr )
            {
                boxPrimitive = newIMP( Util::StringFormat( "DebugBox_{}", f ).c_str() );
            }
            // Slots are reused across descriptors, so the depth and cull state is picked per draw
            boxPrimitive->setPipelineDescriptor( getDebugPipeline( data._descriptor ) );

            boxPrimitive->forceWireframe( data._descriptor.wireframe );
            boxPrimitive->fromBox( data._descriptor );
            boxPrimitive->getCommandBuffer( data._descriptor.worldMatrix, bufferInOut, memCmdInOut );
        }
    }

    void GFXDevice::debugDrawOBB( const I64 ID, const IM::OBBDescriptor descriptor ) noexcept
    {
        _debugOBBs.add( ID, descriptor );
    }

    void GFXDevice::debugDrawOBBs( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        LockGuard<Mutex> r_lock( _debugOBBs._dataLock );
        const size_t boxesCount = _debugOBBs.size();
        for ( U32 f = 0u; f < boxesCount; ++f )
        {
            auto& data = _debugOBBs._debugData[f];
            if ( data._frameLifeTime == 0u )
            {
                continue;
            }

            IMPrimitive*& boxPrimitive = _debugOBBs._debugPrimitives[f];
            if ( boxPrimitive == nullptr )
            {
                boxPrimitive = newIMP( Util::StringFormat( "DebugOBB_{}", f ).c_str() );
            }
            // Slots are reused across descriptors, so the depth and cull state is picked per draw
            boxPrimitive->setPipelineDescriptor( getDebugPipeline( data._descriptor ) );

            boxPrimitive->forceWireframe( data._descriptor.wireframe );
            boxPrimitive->fromOBB( data._descriptor );
            boxPrimitive->getCommandBuffer( data._descriptor.worldMatrix, bufferInOut, memCmdInOut );
        }
    }
    void GFXDevice::debugDrawSphere( const I64 ID, const IM::SphereDescriptor descriptor ) noexcept
    {
        _debugSpheres.add( ID, descriptor );
    }

    void GFXDevice::debugDrawSpheres( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        LockGuard<Mutex> r_lock( _debugSpheres._dataLock );
        const size_t spheresCount = _debugSpheres.size();
        for ( size_t f = 0u; f < spheresCount; ++f )
        {
            auto& data = _debugSpheres._debugData[f];
            if ( data._frameLifeTime == 0u )
            {
                continue;
            }

            IMPrimitive*& spherePrimitive = _debugSpheres._debugPrimitives[f];
            if ( spherePrimitive == nullptr )
            {
                spherePrimitive = newIMP( Util::StringFormat( "DebugSphere_{}", f ).c_str() );
            }
            // Slots are reused across descriptors, so the depth and cull state is picked per draw
            spherePrimitive->setPipelineDescriptor( getDebugPipeline( data._descriptor ) );

            spherePrimitive->forceWireframe( data._descriptor.wireframe );
            spherePrimitive->fromSphere( data._descriptor );
            spherePrimitive->getCommandBuffer( data._descriptor.worldMatrix, bufferInOut, memCmdInOut );
        }
    }

    void GFXDevice::debugDrawCone( const I64 ID, const IM::ConeDescriptor descriptor ) noexcept
    {
        _debugCones.add( ID, descriptor );
    }

    void GFXDevice::debugDrawCones( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        LockGuard<Mutex> r_lock( _debugCones._dataLock );

        const size_t conesCount = _debugCones.size();
        for ( size_t f = 0u; f < conesCount; ++f )
        {
            auto& data = _debugCones._debugData[f];
            if ( data._frameLifeTime == 0u )
            {
                continue;
            }

            IMPrimitive*& conePrimitive = _debugCones._debugPrimitives[f];
            if ( conePrimitive == nullptr )
            {
                conePrimitive = newIMP( Util::StringFormat( "DebugCone_{}", f ).c_str() );
            }
            // Slots are reused across descriptors, so the depth and cull state is picked per draw
            conePrimitive->setPipelineDescriptor( getDebugPipeline( data._descriptor ) );

            conePrimitive->forceWireframe( data._descriptor.wireframe );
            conePrimitive->fromCone( data._descriptor );
            conePrimitive->getCommandBuffer( data._descriptor.worldMatrix, bufferInOut, memCmdInOut );
        }
    }

    void GFXDevice::debugDrawFrustum( const I64 ID, const IM::FrustumDescriptor descriptor ) noexcept
    {
        _debugFrustums.add( ID, descriptor );
    }

    void GFXDevice::debugDrawFrustums( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        LockGuard<Mutex> r_lock( _debugFrustums._dataLock );

        const size_t frustumCount = _debugFrustums.size();
        for ( size_t f = 0u; f < frustumCount; ++f )
        {
            auto& data = _debugFrustums._debugData[f];
            if ( data._frameLifeTime == 0u )
            {
                continue;
            }

            IMPrimitive*& frustumPrimitive = _debugFrustums._debugPrimitives[f];
            if ( frustumPrimitive == nullptr )
            {
                frustumPrimitive = newIMP( Util::StringFormat( "DebugFrustum_{}", f ).c_str() );
            }
            // Slots are reused across descriptors, so the depth and cull state is picked per draw
            frustumPrimitive->setPipelineDescriptor( getDebugPipeline( data._descriptor ) );

            frustumPrimitive->forceWireframe( data._descriptor.wireframe );
            frustumPrimitive->fromFrustum( data._descriptor );
            frustumPrimitive->getCommandBuffer( data._descriptor.worldMatrix, bufferInOut, memCmdInOut );
        }
    }

    /// Render all of our immediate mode primitives. This isn't very optimised and most are recreated per frame!
    void GFXDevice::debugDraw( [[maybe_unused]] const SceneRenderState& sceneRenderState, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        debugDrawFrustums( bufferInOut, memCmdInOut );
        debugDrawLines( bufferInOut, memCmdInOut );
        debugDrawBoxes( bufferInOut, memCmdInOut );
        debugDrawOBBs( bufferInOut, memCmdInOut );
        debugDrawSpheres( bufferInOut, memCmdInOut );
        debugDrawCones( bufferInOut, memCmdInOut );
    }
#pragma endregion

#pragma region GPU Object instantiation
    RenderTarget_uptr GFXDevice::newRenderTarget( const RenderTargetDescriptor& descriptor )
    {
        RenderTarget_uptr ret = _api->newRenderTarget(descriptor);
        if ( nullptr != ret && ret->create() )
        {
            return MOV(ret);
        }

        DIVIDE_UNEXPECTED_GPU_CALL_MSG("Failed to create render target!");
        return nullptr;
    }

    IMPrimitive* GFXDevice::newIMP( const std::string_view name )
    {
        LockGuard<Mutex> w_lock( _imprimitiveMutex );
        return s_IMPrimitivePool.newElement( *this, name );
    }

    bool GFXDevice::destroyIMP( IMPrimitive*& primitive )
    {
        if ( primitive != nullptr )
        {
            LockGuard<Mutex> w_lock( _imprimitiveMutex );
            s_IMPrimitivePool.deleteElement( primitive );
            primitive = nullptr;
            return true;
        }

        return false;
    }

    Pipeline* GFXDevice::newPipeline( const PipelineDescriptor& descriptor )
    {
        // Pipeline with no shader is no pipeline at all
        DIVIDE_ASSERT( descriptor._shaderProgramHandle != INVALID_HANDLE<ShaderProgram>, "Missing shader handle during pipeline creation!" );
        DIVIDE_ASSERT( descriptor._primitiveTopology != PrimitiveTopology::COUNT, "Missing primitive topology during pipeline creation!" );

        const size_t hash = GetHash( descriptor );

        LockGuard<Mutex> lock( _pipelineCacheLock );
        const hashMap<size_t, Pipeline, NoHash<size_t>>::iterator it = _pipelineCache.find( hash );
        if ( it == std::cend( _pipelineCache ) )
        {
            return &insert( _pipelineCache, hash, Pipeline( descriptor ) ).first->second;
        }

        return &it->second;
    }

    void DestroyIMP(IMPrimitive*& primitive)
    {
        if (primitive != nullptr && !primitive->context().destroyIMP(primitive) )
        {
            DebugBreak();
        }
        primitive = nullptr;
    }

    VertexBuffer_uptr GFXDevice::newVB( const VertexBuffer::Descriptor& descriptor )
    {
        return std::make_unique<VertexBuffer>( *this, descriptor );
    }
#pragma endregion

    ShaderComputeQueue& GFXDevice::shaderComputeQueue() noexcept
    {
        DIVIDE_ASSERT( _shaderComputeQueue != nullptr );
        return *_shaderComputeQueue;
    }

    const ShaderComputeQueue& GFXDevice::shaderComputeQueue() const noexcept
    {
        DIVIDE_ASSERT( _shaderComputeQueue != nullptr );
        return *_shaderComputeQueue;
    }

    /// Extract the pixel data from the main render target's first colour attachment and save it as a PNG image
    void GFXDevice::screenshot( const std::string_view fileName, GFX::CommandBuffer& bufferInOut ) const
    {
        const RenderTarget* screenRT = _rtPool->getRenderTarget( RenderTargetNames::BACK_BUFFER );
        auto readTextureCmd = GFX::EnqueueCommand<GFX::ReadTextureCommand>( bufferInOut );
        readTextureCmd->_texture = screenRT->getAttachment(RTAttachmentType::COLOUR, ScreenTargets::ALBEDO )->texture();
        readTextureCmd->_pixelPackAlignment._alignment = 1u;
        readTextureCmd->_callback = [name = string{ fileName }]( const ImageReadbackData& data )
        {
            if ( !data._data.empty() )
            {
                DIVIDE_ASSERT(data._bpp > 0u && data._numComponents > 0u);
                if ( createDirectory( Paths::g_screenshotPath ) != FileError::NONE )
                {
                    NOP();
                }

                DIVIDE_EXPECTED_CALL
                (
                    ImageTools::SaveImage( ResourcePath( Util::StringFormat( "{}/{}_Date_{}.png", Paths::g_screenshotPath, name, CurrentDateTimeString().c_str() )),
                                           data._width,
                                           data._height,
                                           data._numComponents,
                                           data._bpp,
                                           data._sourceIsBGR,
                                           data._data.data(),
                                           ImageTools::SaveImageFormat::PNG )
                );
            }
        };
    }
};
