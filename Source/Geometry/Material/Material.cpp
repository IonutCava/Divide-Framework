// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/Material.h"
#include "Rendering/RenderPass/Headers/PassFeatures.h"
#include "Headers/LegacyMaterialConversion.h"
#include "Headers/ShaderComputeQueue.h"
#include "Headers/SurfaceHeight.h"

#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/RenderStateBlock.h"
#include "Utility/Headers/Localization.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/RenderPass/Headers/NodeBufferedData.h"

namespace Divide
{

    namespace
    {
        constexpr size_t g_materialXMLVersion = 1u;

        [[nodiscard]] XML::Node FindIndexed( const XML::Node& parent, const std::string_view name, const U32 index )
        {
            for ( const XML::Node child : parent.children( name ) )
            {
                if ( child.attribute<U32>( "index", U32_MAX ) == index )
                {
                    return child;
                }
            }
            return {};
        }

        constexpr std::array<const char*, to_base( TextureSlot::COUNT )> g_textureUseDefines
        {
            "USE_UNIT0_TEXTURE",
            "USE_OPACITY_TEXTURE",
            "USE_NORMALMAP_TEXTURE",
            "USE_HEIGHTMAP_TEXTURE",
            "USE_SPECULAR_TEXTURE",
            "USE_METALNESS_TEXTURE",
            "USE_ROUGHNESS_TEXTURE",
            "USE_OCCLUSION_TEXTURE",
            "USE_EMISSIVE_TEXTURE",
            "USE_UNIT1_TEXTURE"
        };

        [[nodiscard]] bool HasDefine( const ModuleDefines& defines, const std::string_view name ) noexcept
        {
            return std::ranges::any_of( defines, [name]( const ModuleDefine& define )
            {
                const std::string_view text{ define._define.c_str() };
                return define._addPrefix && text.starts_with( name ) &&
                       ( text.size() == name.size() || text[name.size()] == ' ' || text[name.size()] == '\t' );
            } );
        }

        [[nodiscard]] bool HasShaderDefine( const ShaderProgramDescriptor& descriptor, const std::string_view name ) noexcept
        {
            if ( HasDefine( descriptor._globalDefines, name ) )
            {
                return true;
            }

            return std::ranges::any_of( descriptor._modules, [name]( const ShaderModuleDescriptor& module )
            {
                return HasDefine( module._defines, name );
            } );
        }

        [[nodiscard]] bool HasRawShaderText( const ShaderProgramDescriptor& descriptor ) noexcept
        {
            const auto hasRaw = []( const ModuleDefines& defines )
            {
                return std::ranges::any_of( defines, []( const ModuleDefine& define )
                {
                    return !define._addPrefix && define._define != "DEFINE_PLACEHOLDER";
                } );
            };
            if ( hasRaw( descriptor._globalDefines ) )
            {
                return true;
            }
            return std::ranges::any_of( descriptor._modules, [&hasRaw]( const ShaderModuleDescriptor& module )
            {
                return hasRaw( module._defines );
            } );
        }

        [[nodiscard]] bool HasBinding( const DescriptorSet& descriptor, const U8 slot ) noexcept
        {
            for ( U8 i = 0u; i < descriptor._bindingCount; ++i )
            {
                if ( descriptor._bindings[i]._slot == slot )
                {
                    return true;
                }
            }
            return false;
        }
    };

    namespace TypeUtil
    {
        const char* MaterialDebugFlagToString( const MaterialDebugFlag materialFlag ) noexcept
        {
            return Names::materialDebugFlag[to_base( materialFlag )];
        }

        MaterialDebugFlag StringToMaterialDebugFlag( const std::string_view name )
        {
            for ( U8 i = 0; i < to_U8( MaterialDebugFlag::COUNT ); ++i )
            {
                if ( name == Names::materialDebugFlag[i] )
                {
                    return static_cast<MaterialDebugFlag>(i);
                }
            }

            return MaterialDebugFlag::COUNT;
        }

        const char* TextureSlotToString( const TextureSlot texUsage ) noexcept
        {
            return Names::textureSlot[to_base( texUsage )];
        }

        TextureSlot StringToTextureSlot( const std::string_view name )
        {
            for ( U8 i = 0; i < to_U8( TextureSlot::COUNT ); ++i )
            {
                if (  name == Names::textureSlot[i] )
                {
                    return static_cast<TextureSlot>(i);
                }
            }

            return TextureSlot::COUNT;
        }

        const char* BumpMethodToString( const BumpMethod bumpMethod ) noexcept
        {
            return Names::bumpMethod[to_base( bumpMethod )];
        }

        BumpMethod StringToBumpMethod( const std::string_view name )
        {
            for ( U8 i = 0; i < to_U8( BumpMethod::COUNT ); ++i )
            {
                if ( name == Names::bumpMethod[i] )
                {
                    return static_cast<BumpMethod>(i);
                }
            }

            return BumpMethod::COUNT;
        }

        const char* ShadingModeToString( const ShadingMode shadingMode ) noexcept
        {
            return Names::shadingMode[to_base( shadingMode )];
        }

        ShadingMode StringToShadingMode( const std::string_view name )
        {
            for ( U8 i = 0; i < to_U8( ShadingMode::COUNT ); ++i )
            {
                if ( name == Names::shadingMode[i] )
                {
                    return static_cast<ShadingMode>(i);
                }
            }

            return ShadingMode::COUNT;
        }

        const char* SkinningModeToString(const SkinningMode skinningMode) noexcept
        {
            return Names::skinningMode[to_base( skinningMode )];
        }

        SkinningMode StringToSkinningMode(const std::string_view name)
        {
            for (U8 i = 0; i < to_U8(SkinningMode::COUNT); ++i)
            {
                if (name == Names::skinningMode[i])
                {
                    return static_cast<SkinningMode>(i);
                }
            }

            return SkinningMode::COUNT;
        }

        const char* TextureOperationToString( const TextureOperation textureOp ) noexcept
        {
            return Names::textureOperation[to_base( textureOp )];
        }

        TextureOperation StringToTextureOperation( const std::string_view operation )
        {
            for ( U8 i = 0; i < to_U8( TextureOperation::COUNT ); ++i )
            {
                if ( operation == Names::textureOperation[i] )
                {
                    return static_cast<TextureOperation>(i);
                }
            }

            return TextureOperation::COUNT;
        }

        const char* ReflectorTypeToString(const ReflectorType reflectorType) noexcept
        {
            return Names::reflectorType[to_base( reflectorType )];
        }

        ReflectorType StringToReflectorType(std::string_view name)
        {
            for (U8 i = 0; i < to_U8(ReflectorType::COUNT); ++i)
            {
                if (name == Names::reflectorType[i])
                {
                    return static_cast<ReflectorType>(i);
                }
            }

            return ReflectorType::COUNT;
        }

        const char* RefractorTypeToString(const RefractorType refractorType) noexcept
        {
            return Names::refractorType[to_base(refractorType)];
        }

        RefractorType StringToRefractorType(std::string_view name)
        {
            for (U8 i = 0; i < to_U8(RefractorType::COUNT); ++i)
            {
                if (name == Names::refractorType[i])
                {
                    return static_cast<RefractorType>(i);
                }
            }

            return RefractorType::COUNT;
        }
    }; //namespace TypeUtil

    // NodeMaterialData keeps one UV set bit per texture slot in the top 16 bits of _textureOperations.w
    static_assert( to_base( TextureSlot::COUNT ) <= 16u );
    static_assert( to_base( TextureSlot::COUNT ) <= MaterialExtensions::MAX_TRANSFORM_SLOTS );

    std::atomic<U32> Material::s_shaderEpoch{ 0u };
    std::atomic<MaterialDebugFlag> Material::s_debugView{ MaterialDebugFlag::COUNT };
    Material::DebugViewObserver Material::s_debugViewObserver = nullptr;
    std::atomic_bool Material::s_hasDebugViews{ false };
    std::atomic<U32> Material::s_debugViewEpoch{ 0u };
    MaterialExtensionPool Material::s_extensionPool;

    void Material::OnStartup( const MaterialDebugFlag flag, const DebugViewObserver observer ) noexcept
    {
        s_debugViewObserver = DrawnByMaterialShaders( flag ) ? observer : nullptr;
        SelectDebugView( flag );
    }

    void Material::OnShutdown()
    {
        s_debugViewObserver = nullptr;
        SelectDebugView( MaterialDebugFlag::COUNT );
        s_extensionPool.clear();
    }

    MaterialExtensionPool& Material::ExtensionPool() noexcept
    {
        return s_extensionPool;
    }

    bool Material::DrawnByMaterialShaders( const MaterialDebugFlag flag ) noexcept
    {
        switch ( flag )
        {
            case MaterialDebugFlag::COUNT:
            case MaterialDebugFlag::DEPTH:
            case MaterialDebugFlag::VELOCITY:
            case MaterialDebugFlag::SSR:
            case MaterialDebugFlag::SSR_BLEND: return false;
            default: break;
        }
        return true;
    }

    bool Material::ShownOnOneMaterial( const MaterialDebugFlag flag ) noexcept
    {
        return DrawnByMaterialShaders( flag ) && flag != MaterialDebugFlag::VOLUMETRIC_SCATTERING;
    }

    void Material::ClearDebugViews() noexcept
    {
        s_debugViewEpoch.fetch_add( 1u, std::memory_order_relaxed );
        s_hasDebugViews.store( false, std::memory_order_relaxed );
    }

    bool Material::HasDebugViews() noexcept
    {
        return s_hasDebugViews.load( std::memory_order_relaxed );
    }

    void Material::debugView( const MaterialDebugFlag flag ) noexcept
    {
        _debugView = ShownOnOneMaterial( flag ) ? flag : MaterialDebugFlag::COUNT;
        _debugViewEpoch = s_debugViewEpoch.load( std::memory_order_relaxed );
        if ( _debugView != MaterialDebugFlag::COUNT )
        {
            s_hasDebugViews.store( true, std::memory_order_relaxed );
        }
    }

    MaterialDebugFlag Material::debugView() const noexcept
    {
        return _debugViewEpoch == s_debugViewEpoch.load( std::memory_order_relaxed ) ? _debugView : MaterialDebugFlag::COUNT;
    }

    void Material::SelectDebugView( const MaterialDebugFlag flag ) noexcept
    {
        s_debugView.store( flag, std::memory_order_relaxed );
    }

    MaterialDebugFlag Material::shaderDebugView() const noexcept
    {
        const MaterialDebugFlag sceneView = s_debugView.load( std::memory_order_relaxed );
        if ( sceneView == MaterialDebugFlag::COUNT )
        {
            return debugView();
        }
        return DrawnByMaterialShaders( sceneView ) ? sceneView : MaterialDebugFlag::COUNT;
    }

    bool Material::usesDebugProgram( const RenderStagePass stagePass ) const noexcept
    {
        return _debugViewPrograms &&
               shaderDebugView() != MaterialDebugFlag::COUNT &&
               stagePass._stage == RenderStage::DISPLAY &&
               !IsDepthPass( stagePass );
    }

    void Material::computeShaderCBK( ComputeShaderCBK callback )
    {
        _computeShaderCBK = MOV( callback );
        _hasOwnShaders = true;
        properties()._needsNewShader = true;
    }

    bool Material::usesStandardShaders() const noexcept
    {
        return !_hasOwnShaders && _baseShaderData == ShaderData{};
    }

    void Material::RecomputeShaders()
    {
        s_shaderEpoch.fetch_add( 1u, std::memory_order_relaxed );
    }

    bool Material::ShadesReliefForward( const Configuration& config ) noexcept
    {
        return config.rendering.parallax.quality != 0u && !PostFX::ReadsSceneNormals( config );
    }

    Material::Material( const ResourceDescriptor<Material>& descriptor )
        : CachedResource( descriptor, "Material")
    {
        // Could just direct copy the arrays, but this looks cool
        for ( U8 s = 0u; s < to_U8( RenderStage::COUNT ); ++s )
        {
            auto& perPassStates = _defaultRenderStates[s];

            for ( U8 p = 0u; p < to_U8( RenderPassType::COUNT ); ++p )
            {
                perPassStates[p].fill( {{}, false});
            }
        }

        _computeShaderCBK = []( Material* material, const RenderStagePass renderStagePass )
        {

            const bool isDepthPass = IsDepthPass( renderStagePass );
            const bool isZPrePass = isDepthPass && renderStagePass._stage == RenderStage::DISPLAY;
            const bool isShadowPass = renderStagePass._stage == RenderStage::SHADOW;

            const Str<64> vertSource = isDepthPass ? material->baseShaderData()._depthShaderVertSource : material->baseShaderData()._colourShaderVertSource;
            const Str<64> fragSource = isDepthPass ? material->baseShaderData()._depthShaderFragSource : material->baseShaderData()._colourShaderFragSource;

            Str<32> vertVariant = isDepthPass ? isShadowPass ? material->baseShaderData()._shadowShaderVertVariant
                                                           : material->baseShaderData()._depthShaderVertVariant
                                            : material->baseShaderData()._colourShaderVertVariant;

            Str<32> fragVariant = isDepthPass ? material->baseShaderData()._depthShaderFragVariant
                                            : material->baseShaderData()._colourShaderFragVariant;

            ShaderProgramDescriptor shaderDescriptor{};
            shaderDescriptor._name = Str<256>(vertSource.c_str()) + "_" + fragSource.c_str();

            if ( isShadowPass )
            {
                vertVariant += "Shadow";
                // World AO is a depth-only target. Every other shadow map stores moments.
                fragVariant += ShadowMap::IsWorldAOPass( renderStagePass ) ? "Shadow" : "Shadow.VSM";
            }
            else if ( isDepthPass )
            {
                vertVariant += "PrePass";
                fragVariant += "PrePass";
            }

            ShaderModuleDescriptor vertModule = {};
            vertModule._variant = vertVariant.c_str();
            vertModule._sourceFile = (vertSource + ".glsl").c_str();
            vertModule._moduleType = ShaderType::VERTEX;
            shaderDescriptor._modules.push_back( vertModule );

            if ( !isDepthPass || isZPrePass || isShadowPass || material->hasTransparency() )
            {
                ShaderModuleDescriptor fragModule = {};
                fragModule._variant = fragVariant.c_str();
                fragModule._sourceFile = (fragSource + ".glsl").c_str();
                fragModule._moduleType = ShaderType::FRAGMENT;

                shaderDescriptor._modules.push_back( fragModule );
            }

            return shaderDescriptor;
        };

        _recomputeShadersCBK = []()
        {
            NOP();
        };
    }

    bool Material::load( PlatformContext& context )
    {
        _context = &context.gfx();

        return CachedResource::load( context );
    }

    bool Material::Clone(Handle<Material> src, Handle<Material>& dst, const std::string_view nameSuffix, const bool allowXMLOverrides)
    {
        DIVIDE_ASSERT( !nameSuffix.empty(), "Material error: clone called without a valid name suffix!" );
        DIVIDE_ASSERT(src != INVALID_HANDLE<Material>, "Material error: clone called on an invalid source material!");

        Material* srcMat = Get(src);
        DIVIDE_ASSERT(srcMat != nullptr);

        dst = CreateResource( ResourceDescriptor<Material>(srcMat->resourceName() + nameSuffix ) );
        DIVIDE_ASSERT(dst != INVALID_HANDLE<Material>);

        ResourcePtr<Material> cloneMat = Get(dst);

        cloneMat->_baseMaterial = src;

        cloneMat->_properties = srcMat->_properties;
        // The shader slots copied below may predate a global rebuild that the source has not applied yet
        cloneMat->_shaderEpoch = srcMat->_shaderEpoch;
        cloneMat->_extensionsDirty.store( true, std::memory_order_release );
        cloneMat->_baseShaderData = srcMat->_baseShaderData;
        cloneMat->_extraShaderDefines = srcMat->_extraShaderDefines;
        cloneMat->_computeShaderCBK = srcMat->_computeShaderCBK;
        cloneMat->_lateRelief     = srcMat->_lateRelief;
        cloneMat->_reliefEligible = srcMat->_reliefEligible;
        cloneMat->_hasOwnShaders = srcMat->_hasOwnShaders;
        cloneMat->_debugViewPrograms = srcMat->_debugViewPrograms;
        cloneMat->_computeRenderStateCBK = srcMat->_computeRenderStateCBK;
        cloneMat->_defaultRenderStates = srcMat->_defaultRenderStates;
        cloneMat->_renderStateEdits = srcMat->_renderStateEdits;
        cloneMat->_topology = srcMat->_topology;
        cloneMat->_shaderAttributes = srcMat->_shaderAttributes;
        cloneMat->_shaderAttributesHash = srcMat->_shaderAttributesHash;
        // Each material holds its own reference into the extension pool, so the clone acquires one even without textures
        cloneMat->_extensionsDirty.store( true, std::memory_order_release );

        cloneMat->ignoreXMLData( !allowXMLOverrides && srcMat->ignoreXMLData() );
        cloneMat->updatePriorirty(srcMat->updatePriorirty() );

        for ( U8 i = 0u; i < to_U8(srcMat->_textures.size() ); ++i )
        {
            const TextureInfo& texInfo = srcMat->_textures[i];
            if ( texInfo._ptr != INVALID_HANDLE<Texture> )
            {
                const Handle<Texture> cloneTex = GetResourceRef( texInfo._ptr );
                cloneMat->setTexture(
                    static_cast<TextureSlot>(i),
                    cloneTex,
                    texInfo._sampler,
                    texInfo._operation,
                    texInfo._useInGeometryPasses );
                cloneMat->setTextureUVMapping( static_cast<TextureSlot>(i), texInfo._uvSet, texInfo._uvTransform );
                cloneMat->_textures[i]._importedUvSet       = texInfo._importedUvSet;
                cloneMat->_textures[i]._importedUvTransform = texInfo._importedUvTransform;
                cloneMat->_textures[i]._label               = texInfo._label;
            }
        }

        for ( U8 s = 0u; s < to_U8( RenderStage::COUNT ); ++s )
        {
            for ( U8 p = 0u; p < to_U8( RenderPassType::COUNT ); ++p )
            {
                const auto& variantMapSrc = srcMat->_shaderInfo[s][p];
                      auto& variantMapDst = cloneMat->_shaderInfo[s][p];
                for ( U8 v = 0u; v < to_U8( RenderStagePass::VariantType::COUNT ); ++v )
                {
                          if ( variantMapDst[v]._shaderQueued.load( std::memory_order_acquire ) )
                          {
                              cloneMat->_context->shaderComputeQueue().cancel( variantMapDst[v] );
                          }
                          if ( variantMapDst[v]._shaderRef != INVALID_HANDLE<ShaderProgram> )
                          {
                              if ( ResourceCache::Inspect( variantMapDst[v]._shaderRef )._state != ResourceState::RES_LOADED )
                              {
                                  cloneMat->_context->shaderComputeQueue().waitForPendingLoads();
                              }
                          }
                          variantMapDst[v] = variantMapSrc[v].clone();
                      }
            }
        }

        LockGuard<SharedMutex> w_lock(srcMat->_instanceLock );
        srcMat->_instances.emplace_back(dst);

        return true;
    }

    U32 Material::update( [[maybe_unused]] const U64 deltaTimeUS )
    {
        U32 ret = to_U32( MaterialUpdateResult::OK );

        if ( properties()._transparencyUpdated )
        {
            ret |= to_base( MaterialUpdateResult::NEW_TRANSPARENCY );
            // Cleared first: a content alpha-test change made by updateTransparency asks for another pass next update
            properties()._transparencyUpdated = false;
            {
                LockGuard<SharedMutex> w_lock( _textureLock );
                const TranslucencySource previousSource = properties().translucencySource();
                updateTransparency();
                if ( previousSource != properties().translucencySource() )
                {
                    invalidateDescriptorSets();
                }
            }
        }
        if ( properties()._cullUpdated )
        {
            ret |= to_base( MaterialUpdateResult::NEW_CULL );
            properties()._cullUpdated = false;
        }
        if ( _renderStatesUpdated )
        {
            ret |= to_base( MaterialUpdateResult::NEW_RENDER_STATE );
            _renderStatesUpdated = false;
        }
        if ( properties()._extensionsUpdated )
        {
            properties()._extensionsUpdated = false;
            _extensionsDirty.store( true, std::memory_order_release );
        }
        if ( _extensionsDirty.exchange( false, std::memory_order_acq_rel ) )
        {
            updateExtensionBlock();
        }
        // Snapshot the route before queue preparation. The pass, shader and depth state
        // must change together when the global quality crosses Off.
        if ( shadersOutdated() )
        {
            _reliefEligible = ( properties().parallaxDepthOffset() || properties().parallaxClipUV() || properties().parallaxCurvature() ) &&
                              properties().bumpMethod() == BumpMethod::PARALLAX_OCCLUSION &&
                              !_hasOwnShaders &&
                              ( _baseShaderData._colourShaderVertSource == "baseVertexShaders" ||
                                HasDefine( _extraShaderDefines[to_base( ShaderType::VERTEX )], "SHARE_NORMAL_MAP_SLOT" ) ) &&
                              _baseShaderData._colourShaderFragSource == "material" &&
                              _baseShaderData._colourShaderFragVariant.empty() &&
                              getTexture( TextureSlot::HEIGHTMAP ) != INVALID_HANDLE<Texture>;
        }
        const bool lateRelief = _reliefEligible && ( !hasTransparency() || isAlphaTested() ) &&
                                _context != nullptr && _context->context().config().rendering.parallax.quality != 0u;
        if ( _lateRelief != lateRelief )
        {
            _lateRelief = lateRelief;
            properties()._needsNewShader = true;
        }
        if ( shadersOutdated() )
        {
            recomputeShaders();
            properties()._needsNewShader = false;
            ret |= to_base( MaterialUpdateResult::NEW_SHADER );
        }

        if ( ret != to_base(MaterialUpdateResult::OK) )
        {
            _coverageRevision.fetch_add(1u, std::memory_order_relaxed);
        }
        return ret;
    }

    void Material::clearRenderStates()
    {
        _coverageRevision.fetch_add(1u, std::memory_order_relaxed);
        for ( U8 s = 0u; s < to_U8( RenderStage::COUNT ); ++s )
        {
            auto& perPassStates = _defaultRenderStates[s];
            for ( U8 p = 0u; p < to_U8( RenderPassType::COUNT ); ++p )
            {
                perPassStates[p].fill({{}, false});
            }
        }
    }

    void Material::updateCullState()
    {
        for ( U8 s = 0u; s < to_U8( RenderStage::COUNT ); ++s )
        {
            auto& perPassStates = _defaultRenderStates[s];
            for ( U8 p = 0u; p < to_U8( RenderPassType::COUNT ); ++p )
            {
                for ( auto& state : perPassStates[p] )
                {
                    if ( state._isSet )
                    {
                        state._block._cullMode = ( properties().doubleSided() ? CullMode::NONE : CullMode::BACK );
                    }
                }
            }
        }
    }

    void Material::setPipelineLayout( const PrimitiveTopology topology, const AttributeMap& shaderAttributes )
    {
        if ( topology != _topology )
        {
            _topology = topology;
            properties()._needsNewShader = true;
        }

        const size_t newHash = GetHash( shaderAttributes );
        if ( _shaderAttributesHash == 0u || _shaderAttributesHash != newHash )
        {
            _shaderAttributes = shaderAttributes;
            _shaderAttributesHash = newHash;
            properties()._needsNewShader = true;
            properties()._transparencyUpdated = true;
        }
    }

    bool Material::setSampler( const TextureSlot textureUsageSlot, const SamplerDescriptor sampler )
    {
        LockGuard<SharedMutex> lock( _textureLock );
        auto& current = _textures[to_U32( textureUsageSlot )]._sampler;
        if ( current != sampler )
        {
            invalidateDescriptorSets();
            current = sampler;
        }

        return true;
    }

    bool Material::setTextureLocked( const TextureSlot textureUsageSlot, const ResourceDescriptor<Texture>& texture, const SamplerDescriptor sampler, const TextureOperation op, const bool useInGeometryPasses )
    {
        const Handle<Texture> handle = CreateResource( texture );
        return handle != INVALID_HANDLE<Texture> && setTextureLocked( textureUsageSlot, handle, sampler, op, useInGeometryPasses );
    }

    bool Material::setTextureLocked( const TextureSlot textureUsageSlot, const Handle<Texture> texture, const SamplerDescriptor sampler, const TextureOperation op, const bool useInGeometryPasses )
    {
        const U32 slot = to_U32( textureUsageSlot );

        TextureInfo& texInfo = _textures[slot];

        const bool hasTexture = texture != INVALID_HANDLE<Texture>;
        // A failed synchronous load can retire the handle before CreateResource returns.
        const Texture* resource = Get( texture );
        if ( hasTexture && resource == nullptr )
        {
            return false;
        }

        if ( texInfo._ptr == texture &&
             texInfo._sampler == sampler &&
             texInfo._operation == ( hasTexture ? op : TextureOperation::NONE ) &&
             texInfo._useInGeometryPasses == ( hasTexture && useInGeometryPasses ) )
        {
            if ( hasTexture )
            {
                // The caller handed over an extra reference to the texture we already hold
                Handle<Texture> duplicateRef = texture;
                DestroyResource( duplicateRef );
            }
            return true;
        }

        invalidateDescriptorSets();

        texInfo._sampler = sampler;

        setTextureOperationLocked( textureUsageSlot, hasTexture ? op : TextureOperation::NONE );

        if ( texInfo._ptr != texture )
        {
            ++texInfo._revision;
            texInfo._label = nullptr; // It described the texture this replaces
        }
        DestroyResource( texInfo._ptr );
        texInfo._srgb = hasTexture && resource->descriptor()._packing == GFXImagePacking::NORMALIZED_SRGB;
        texInfo._useInGeometryPasses = hasTexture && useInGeometryPasses;
        texInfo._ptr = texture;
        _extensionsDirty.store( true, std::memory_order_release );
        if ( textureUsageSlot == TextureSlot::UNIT0 )
        {
            _albedoSortKey.store( hasTexture ? resource->getGUID() : I64_LOWEST, std::memory_order_relaxed );
        }

        if ( textureUsageSlot == TextureSlot::METALNESS ||
             textureUsageSlot == TextureSlot::ROUGHNESS )
        {
            const Handle<Texture> metalness = _textures[to_base( TextureSlot::METALNESS )]._ptr;
            const Handle<Texture> roughness = _textures[to_base( TextureSlot::ROUGHNESS )]._ptr;
            properties()._usePackedOMR = Properties::UsesPackedMetallicRoughness(
                metalness != INVALID_HANDLE<Texture> ? Get( metalness )->numChannels() : U8_ZERO,
                roughness != INVALID_HANDLE<Texture> );
        }

        if ( textureUsageSlot == TextureSlot::UNIT0 ||
             textureUsageSlot == TextureSlot::OPACITY )
        {
            const TranslucencySource previousSource = properties().translucencySource();
            updateTransparency();
            properties()._transparencyUpdated |= previousSource != properties().translucencySource();
        }

        properties()._needsNewShader = true;

        return true;
    }

    bool Material::setTexture( const TextureSlot textureUsageSlot,
                               const ResourceDescriptor<Texture>& texture,
                               const SamplerDescriptor sampler,
                               const TextureOperation op,
                               bool useInGeometryPasses)
    {
        LockGuard<SharedMutex> w_lock( _textureLock );
        if ( !setTextureLocked( textureUsageSlot, texture, sampler, op, useInGeometryPasses ) )
        {
            return false;
        }

        _textures[to_base( textureUsageSlot )]._setByContent = true;
        return true;
    }

    bool Material::setTexture( const TextureSlot textureUsageSlot,
                               const Handle<Texture> texture,
                               const SamplerDescriptor sampler,
                               const TextureOperation op,
                               const bool useInGeometryPasses )
    {
        LockGuard<SharedMutex> w_lock( _textureLock );
        if ( !setTextureLocked( textureUsageSlot, texture, sampler, op, useInGeometryPasses ) )
        {
            return false;
        }

        _textures[to_base( textureUsageSlot )]._setByContent = texture != INVALID_HANDLE<Texture>;
        return true;
    }

    bool Material::overrideTexture( const TextureSlot textureUsageSlot,
                                    const Handle<Texture> texture,
                                    const SamplerDescriptor sampler,
                                    const TextureOperation op,
                                    const bool useInGeometryPasses )
    {
        LockGuard<SharedMutex> w_lock( _textureLock );
        return setTextureLocked( textureUsageSlot, texture, sampler, op, useInGeometryPasses );
    }

    void Material::setTextureOperation( const TextureSlot textureUsageSlot, const TextureOperation op )
    {
        LockGuard<SharedMutex> lock( _textureLock );
        setTextureOperationLocked( textureUsageSlot, op );
    }

    void Material::setTextureOperationLocked( const TextureSlot textureUsageSlot, const TextureOperation op )
    {
        TextureOperation& crtOp = _textures[to_base( textureUsageSlot )]._operation;

        if ( crtOp != op )
        {
            invalidateDescriptorSets();
            crtOp = op;
            properties()._needsNewShader = true;
            if ( textureUsageSlot == TextureSlot::UNIT0 || textureUsageSlot == TextureSlot::OPACITY )
            {
                properties()._transparencyUpdated = true;
            }
        }
    }

    void Material::setTextureLabel( const TextureSlot textureUsageSlot, const char* label )
    {
        LockGuard<SharedMutex> lock( _textureLock );
        _textures[to_base( textureUsageSlot )]._label = label;
    }

    void Material::setTextureUVMapping( const TextureSlot textureUsageSlot, const U8 uvSet, const UVTransform& transform )
    {
        LockGuard<SharedMutex> lock( _textureLock );
        setTextureUVMappingLocked( textureUsageSlot, uvSet, transform );
    }

    void Material::setTextureUVMappingLocked( const TextureSlot textureUsageSlot, const U8 uvSet, const UVTransform& transform )
    {
        TextureInfo& texInfo = _textures[to_base( textureUsageSlot )];
        const U8 clampedSet = uvSet < MAX_UV_SETS ? uvSet : 0u;
        if ( texInfo._uvSet == clampedSet && texInfo._uvTransform == transform )
        {
            return;
        }

        const bool usedTransforms = usesTextureTransforms();
        const bool usedSecondSet = usesSecondUVSet();

        texInfo._uvSet = clampedSet;
        texInfo._uvTransform = transform;
        _extensionsDirty.store( true, std::memory_order_release );
        // Static alpha-tested shadows key on coverage revision; a transform change can leave shader flags unchanged
        _coverageRevision.fetch_add( 1u, std::memory_order_relaxed );

        if ( usedTransforms != usesTextureTransforms() || usedSecondSet != usesSecondUVSet() )
        {
            properties()._needsNewShader = true;
        }
    }

    void Material::captureImportedUVMappings()
    {
        LockGuard<SharedMutex> lock( _textureLock );
        for ( TextureInfo& texInfo : _textures )
        {
            texInfo._importedUvSet = texInfo._uvSet;
            texInfo._importedUvTransform = texInfo._uvTransform;
        }
    }

    bool Material::isSurfaceHeight( const TextureSlot textureUsageSlot ) const noexcept
    {
        const BumpMethod bump = properties().bumpMethod();
        return textureUsageSlot == TextureSlot::HEIGHTMAP && ( bump == BumpMethod::PARALLAX || bump == BumpMethod::PARALLAX_OCCLUSION );
    }

    TextureDescriptor Material::textureDescriptor( const TextureSlot textureUsageSlot, const bool srgb ) const
    {
        if ( isSurfaceHeight( textureUsageSlot ) )
        {
            return SurfaceHeightDescriptor();
        }

        const bool alphaIsOpacity = textureUsageSlot == TextureSlot::UNIT0 ||
                                    textureUsageSlot == TextureSlot::UNIT1 ||
                                    textureUsageSlot == TextureSlot::OPACITY;
        TextureDescriptor descriptor{};
        descriptor._texType = TextureType::TEXTURE_2D_ARRAY;
        descriptor._packing = srgb ? GFXImagePacking::NORMALIZED_SRGB : GFXImagePacking::NORMALIZED;
        descriptor._textureOptions._isNormalMap = textureUsageSlot == TextureSlot::NORMALMAP;
        descriptor._textureOptions._alphaChannelTransparency = alphaIsOpacity;
        descriptor._textureOptions._alphaCutoff = alphaIsOpacity ? properties().alphaCutoff() : Config::ALPHA_DISCARD_THRESHOLD;
        return descriptor;
    }

    bool Material::usesTextureTransforms() const noexcept
    {
        return std::ranges::any_of( _textures, []( const TextureInfo& texInfo ) noexcept
        {
            return texInfo._ptr != INVALID_HANDLE<Texture> && !texInfo._uvTransform.isIdentity();
        } );
    }

    bool Material::usesSecondUVSet() const noexcept
    {
        return std::ranges::any_of( _textures, []( const TextureInfo& texInfo ) noexcept
        {
            return texInfo._ptr != INVALID_HANDLE<Texture> && texInfo._uvSet == 1u;
        } );
    }

    void Material::updateExtensionBlock()
    {
        std::array<UVTransform, to_base( TextureSlot::COUNT )> transforms{};
        std::array<bool, to_base( TextureSlot::COUNT )> hasTexture{};
        {
            SharedLock<SharedMutex> r_lock( _textureLock );
            for ( size_t i = 0u; i < _textures.size(); ++i )
            {
                transforms[i] = _textures[i]._uvTransform;
                hasTexture[i] = _textures[i]._ptr != INVALID_HANDLE<Texture>;
            }
        }

        vector<float4> block;
        MaterialExtensions::BuildBlock( transforms, hasTexture, properties().dielectricSpecular(), properties().transmission(), block );

        const U32 newOffset = block.empty() ? 0u : s_extensionPool.acquire( block );
        s_extensionPool.release( _extensionOffset.exchange( newOffset, std::memory_order_acq_rel ) );
    }

    void Material::reportShaderFailure( ShaderProgramInfo& info, const RenderStagePass stagePass, const ResourceState state )
    {
        info._shaderKeyCache = I64_LOWEST;
        info._readyNotificationPending.store( false, std::memory_order_relaxed );
        info._shaderCompStage.store( ShaderBuildStage::FAILED, std::memory_order_release );
        Console::errorfn( LOCALE_STR( "MATERIAL_SHADER_LOAD_FAILED" ),
                          resourceName().c_str(),
                          TypeUtil::RenderStageToString( stagePass._stage ),
                          TypeUtil::RenderPassTypeToString( stagePass._passType ),
                          to_U32( to_base( stagePass._variant ) ),
                          to_U32( to_base( state ) ),
                          to_U32( info._shaderRef ) );
    }

    void Material::setShaderProgramInternal( const RenderStagePass stagePass, const bool debugProgram )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Streaming );

        ShaderProgramInfo& info = debugProgram ? debugShaderInfo( stagePass ) : shaderInfo( stagePass );
        ShaderComputeQueue& shaderQueue = _context->shaderComputeQueue();
        if ( info._shaderQueued.load( std::memory_order_acquire ) )
        {
            shaderQueue.cancel( info );
        }

        ShaderProgram* previous = nullptr;
        if ( info._shaderRef != INVALID_HANDLE<ShaderProgram> )
        {
            const ResourceSnapshot snapshot = ResourceCache::Inspect( info._shaderRef );
            const ShaderResourceStatus status = ClassifyShaderResource( snapshot._state );
            if ( status == ShaderResourceStatus::PENDING )
            {
                return;
            }
            if ( status == ShaderResourceStatus::FAILED )
            {
                reportShaderFailure( info, stagePass, snapshot._state );
                return;
            }
            previous = Get( info._shaderRef );
            if ( previous == nullptr )
            {
                reportShaderFailure( info, stagePass, ResourceState::RES_UNKNOWN );
                return;
            }
        }

        ShaderProgramDescriptor shaderDescriptor = _computeShaderCBK( this, stagePass );
        computeAndAppendShaderDefines( shaderDescriptor, stagePass );
        if ( debugProgram )
        {
            const MaterialDebugFlag view = _debugViews[to_base( stagePass._passType )][to_base( stagePass._variant )].load();
            shaderDescriptor._name.append( "_Debug_" ).append( TypeUtil::MaterialDebugFlagToString( view ) );
            shaderDescriptor._globalDefines.emplace_back( Util::StringFormat( "MATERIAL_DEBUG_VIEWS {}", to_base( view ) ), true );
            shaderDescriptor._linksBeforeUse = true;
        }
        info._fallbackTextureSlots.store( FallbackTextureSlots( shaderDescriptor ), std::memory_order_relaxed );

        if ( previous != nullptr )
        {
            if ( previous->descriptor() != shaderDescriptor )
            {
                Console::printfn( LOCALE_STR( "REPLACE_SHADER" ),
                                  previous->resourceName().c_str(),
                                  shaderDescriptor._name.c_str(),
                                  TypeUtil::RenderStageToString( stagePass._stage ),
                                  TypeUtil::RenderPassTypeToString( stagePass._passType ),
                                  to_base(stagePass._variant) );
            }
            else
            {
                info._shaderCompStage.store( ShaderBuildStage::COMPUTED, std::memory_order_release );
                return;
            }
        }

        ShaderComputeQueue::ShaderQueueElement shaderElement{ &info, shaderDescriptor };
        if ( updatePriorirty() == UpdatePriority::High )
        {
            shaderQueue.process( shaderElement );
            info._shaderCompStage.store( ShaderBuildStage::COMPUTED, std::memory_order_release );
        }
        else
        {
            if ( updatePriorirty() == UpdatePriority::Medium )
            {
                shaderQueue.addToQueueFront( shaderElement );
            }
            else
            {
                shaderQueue.addToQueueBack( shaderElement );
            }
            info._shaderCompStage.store( ShaderBuildStage::QUEUED, std::memory_order_release );
        }
    }

    void Material::recomputeShaders()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Streaming );

        _shaderEpoch = s_shaderEpoch.load( std::memory_order_relaxed );

        {
            LockGuard<SharedMutex> lock( _textureLock );
            invalidateDescriptorSets();
        }

        {
            LockGuard<Mutex> lock( _shaderBuildLock );
            _inactiveDebugViews.clear();
            for ( auto& stage : _shaderInfo )
            {
                for ( auto& pass : stage )
                {
                    for ( ShaderProgramInfo& shaderInfo : pass )
                    {
                        if ( shaderInfo._shaderCompStage.load( std::memory_order_acquire ) == ShaderBuildStage::COUNT )
                        {
                            continue;
                        }

                        shaderInfo._readyNotificationPending.store( false, std::memory_order_relaxed );
                        shaderInfo._shaderCompStage.store( ShaderBuildStage::REQUESTED, std::memory_order_release );
                    }
                }
            }
            for ( auto& pass : _debugShaderInfo )
            {
                for ( ShaderProgramInfo& debugInfo : pass )
                {
                    if ( debugInfo._shaderCompStage.load( std::memory_order_acquire ) != ShaderBuildStage::COUNT )
                    {
                        // The cache already released a program that failed to load: drop the handle so the retry builds a new one
                        if ( ClassifyShaderResource( ResourceCache::Inspect( debugInfo._shaderRef )._state ) == ShaderResourceStatus::FAILED )
                        {
                            debugInfo._shaderRef = INVALID_HANDLE<ShaderProgram>;
                        }
                        debugInfo._readyNotificationPending.store( false, std::memory_order_relaxed );
                        debugInfo._shaderCompStage.store( ShaderBuildStage::REQUESTED, std::memory_order_release );
                    }
                }
            }
        }

        _recomputeShadersCBK();
    }

    Handle<ShaderProgram> Material::computeAndGetProgramHandle( const RenderStagePass renderStagePass )
    {
        bool justFinishedLoading = false;
        if ( prepareShader( renderStagePass, justFinishedLoading, false ) )
        {
            return getProgramHandle( renderStagePass );
        }

        return INVALID_HANDLE<ShaderProgram>;
    }

    Handle<ShaderProgram> Material::drawProgramHandle( const RenderStagePass renderStagePass ) const noexcept
    {
        const auto readyHandle = []( const ShaderProgramInfo& info ) noexcept
        {
            return info._shaderCompStage.load( std::memory_order_acquire ) == ShaderBuildStage::READY ? info._shaderRef : INVALID_HANDLE<ShaderProgram>;
        };

        if ( usesDebugProgram( renderStagePass ) &&
             _debugViews[to_base( renderStagePass._passType )][to_base( renderStagePass._variant )].load() == shaderDebugView() )
        {
            // Until its debug program is ready, the pass keeps drawing with the main one
            const Handle<ShaderProgram> debugHandle = readyHandle( debugShaderInfo( renderStagePass ) );
            if ( debugHandle != INVALID_HANDLE<ShaderProgram> )
            {
                return debugHandle;
            }
        }

        return readyHandle( shaderInfo( renderStagePass ) );
    }

    Handle<ShaderProgram> Material::getProgramHandle( const RenderStagePass renderStagePass ) const
    {
        const Handle<ShaderProgram> handle = drawProgramHandle( renderStagePass );
        if ( handle != INVALID_HANDLE<ShaderProgram> )
        {
            return handle;
        }

        Console::errorfn( LOCALE_STR( "MATERIAL_SHADER_NOT_READY" ),
                          resourceName().c_str(),
                          TypeUtil::RenderStageToString( renderStagePass._stage ),
                          TypeUtil::RenderPassTypeToString( renderStagePass._passType ),
                          to_U32( to_base( renderStagePass._variant ) ) );
        return INVALID_HANDLE<ShaderProgram>;
    }

    bool Material::canDraw( const RenderStagePass renderStagePass, bool& shaderJustFinishedLoading )
    {
        shaderJustFinishedLoading = false;
        // Frames can outnumber simulation ticks, so a global rebuild may still be waiting for this material's update
        if ( shadersOutdated() || !prepareShader( renderStagePass, shaderJustFinishedLoading, true ) )
        {
            // The debug program is requested only after the main one is ready, so a required view waits on both
            if ( requiredViewPending( renderStagePass ) )
            {
                s_debugViewObserver( DebugViewStatus::PENDING );
            }
            return false;
        }

        if ( usesDebugProgram( renderStagePass ) )
        {
            bool debugJustFinishedLoading = false;
            const bool debugReady = prepareDebugShader( renderStagePass, debugJustFinishedLoading );
            shaderJustFinishedLoading = shaderJustFinishedLoading || debugJustFinishedLoading;
            if ( debugReady || s_debugViewObserver == nullptr )
            {
                return true;
            }
            if ( debugShaderInfo( renderStagePass )._shaderCompStage.load( std::memory_order_acquire ) == ShaderBuildStage::FAILED )
            {
                s_debugViewObserver( DebugViewStatus::FAILED );
                return true;
            }
            s_debugViewObserver( DebugViewStatus::PENDING );
            return false;
        }

        return true;
    }

    bool Material::requiredViewPending( const RenderStagePass renderStagePass ) const
    {
        // A failed main program never draws, so it cannot hold the capture back
        return s_debugViewObserver != nullptr &&
               usesDebugProgram( renderStagePass ) &&
               shaderInfo( renderStagePass )._shaderCompStage.load( std::memory_order_acquire ) != ShaderBuildStage::FAILED &&
               shaderPending( renderStagePass );
    }

    bool Material::prepareDebugShader( const RenderStagePass renderStagePass, bool& shaderJustFinishedLoading )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        ShaderProgramInfo&      info      = debugShaderInfo( renderStagePass );
        auto&                   selected  = _debugViews[to_base( renderStagePass._passType )][to_base( renderStagePass._variant )];
        const MaterialDebugFlag view      = shaderDebugView();
        const ShaderBuildStage  stage     = info._shaderCompStage.load( std::memory_order_acquire );
        const bool              isCurrent = selected.load() == view;
        if ( isCurrent && stage == ShaderBuildStage::FAILED )
        {
            return false;
        }
        if ( !isCurrent || stage != ShaderBuildStage::READY )
        {
            LockGuard<Mutex> lock( _shaderBuildLock );
            if ( selected.load() != view )
            {
                if ( info._shaderQueued.load() )
                {
                    _context->shaderComputeQueue().cancel( info );
                }
                if ( info._shaderCompStage.load() == ShaderBuildStage::READY )
                {
                    _inactiveDebugViews.push_back( CachedDebugView{ &info, selected.load(), MOV( info ) } );
                }
                else if ( info._shaderRef != INVALID_HANDLE<ShaderProgram> )
                {
                    const auto status = ClassifyShaderResource( ResourceCache::Inspect( info._shaderRef )._state );
                    if ( status == ShaderResourceStatus::PENDING )
                    {
                        return false;
                    }
                    if ( status == ShaderResourceStatus::FAILED )
                    {
                        info._shaderRef = INVALID_HANDLE<ShaderProgram>;
                    }
                }
                info = {};
                selected.store( view );
                const auto matchesView = [&info, view]( const CachedDebugView& entry )
                {
                    return entry._slot == &info && entry._view == view;
                };
                const auto cached = eastl::find_if( _inactiveDebugViews.begin(),
                                                    _inactiveDebugViews.end(),
                                                    matchesView );
                if ( cached != _inactiveDebugViews.end() )
                {
                    cached->_program._shaderCompStage.store( ShaderBuildStage::COMPUTED ); // It may have been hot-reloaded
                    info = MOV( cached->_program );
                    _inactiveDebugViews.erase( cached );
                    return false;
                }
            }
            if ( !advanceShaderBuildLocked( info, renderStagePass, true ) )
            {
                return false;
            }
        }

        shaderJustFinishedLoading = info.takeReadyNotification();
        return true;
    }

    bool Material::prepareShader( const RenderStagePass renderStagePass,
                                  bool& shaderJustFinishedLoading,
                                  const bool consumeNotification )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        shaderJustFinishedLoading = false;
        ShaderProgramInfo& info = shaderInfo( renderStagePass );

        const ShaderBuildStage stage = info._shaderCompStage.load( std::memory_order_acquire );
        if ( stage == ShaderBuildStage::FAILED )
        {
            return false;
        }

        if ( stage != ShaderBuildStage::READY )
        {
            LockGuard<Mutex> lock( _shaderBuildLock );
            if ( !advanceShaderBuildLocked( info, renderStagePass, false ) )
            {
                return false;
            }
        }

        if ( consumeNotification )
        {
            shaderJustFinishedLoading = info.takeReadyNotification();
        }
        return true;
    }

    bool Material::advanceShaderBuildLocked( ShaderProgramInfo& info, const RenderStagePass renderStagePass, const bool debugProgram )
    {
        const auto stage = [&info]() noexcept { return info._shaderCompStage.load( std::memory_order_acquire ); };

        if ( stage() == ShaderBuildStage::FAILED )
        {
            return false;
        }

        if ( stage() == ShaderBuildStage::REQUESTED )
        {
            setShaderProgramInternal( renderStagePass, debugProgram );
        }

        // A replacement may retain its previous shader until the queue processes it.
        if ( stage() == ShaderBuildStage::QUEUED )
        {
            if ( info._shaderQueued.load( std::memory_order_acquire ) )
            {
                return false;
            }

            if ( info._shaderRef == INVALID_HANDLE<ShaderProgram> )
            {
                reportShaderFailure( info, renderStagePass, ResourceState::RES_UNKNOWN );
                return false;
            }
            info._shaderCompStage.store( ShaderBuildStage::COMPUTED, std::memory_order_release );
        }

        if ( stage() == ShaderBuildStage::COMPUTED )
        {
            const ResourceSnapshot snapshot = ResourceCache::Inspect( info._shaderRef );
            if ( debugProgram && snapshot._state == ResourceState::RES_LOADED )
            {
                ShaderProgram* const program = Get( info._shaderRef );
                const ShaderResult   result  = program != nullptr ? program->requestPrelink( info._shaderRef )
                                                                  : ShaderResult::Failed;
                if ( result == ShaderResult::PENDING )
                {
                    return false;
                }
                if ( result == ShaderResult::Failed )
                {
                    reportShaderFailure( info, renderStagePass, snapshot._state );
                    return false;
                }
            }
            if ( info.updateReadiness( snapshot._state, snapshot._guid ) == ShaderResourceStatus::FAILED )
            {
                reportShaderFailure( info, renderStagePass, snapshot._state );
            }
        }

        if ( stage() != ShaderBuildStage::READY )
        {
            if ( stage() == ShaderBuildStage::COUNT )
            {
                info._shaderCompStage.store( ShaderBuildStage::REQUESTED, std::memory_order_release );
            }
            return false;
        }

        return true;
    }

    bool Material::shadersOutdated() const noexcept
    {
        return properties().needsNewShader() || _shaderEpoch != s_shaderEpoch.load( std::memory_order_relaxed );
    }

    bool Material::shaderPending( const RenderStagePass renderStagePass ) const
    {
        const auto pending = []( const ShaderProgramInfo& info ) noexcept
        {
            const ShaderBuildStage stage = info._shaderCompStage.load( std::memory_order_acquire );
            return stage != ShaderBuildStage::READY && stage != ShaderBuildStage::FAILED;
        };
        return shadersOutdated() ||
               pending( shaderInfo( renderStagePass ) ) ||
               ( s_debugViewObserver != nullptr && usesDebugProgram( renderStagePass ) &&
                 pending( debugShaderInfo( renderStagePass ) ) );
    }

    bool Material::shaderRequested( const RenderStagePass renderStagePass ) const
    {
        return shaderInfo( renderStagePass )._shaderCompStage.load( std::memory_order_acquire ) != ShaderBuildStage::COUNT;
    }

    bool Material::updatePending() const noexcept
    {
        return properties()._transparencyUpdated ||
               properties()._cullUpdated ||
               properties()._extensionsUpdated ||
               _extensionsDirty.load( std::memory_order_acquire ) ||
               _renderStatesUpdated ||
               shadersOutdated();
    }

    void Material::addShaderDefineInternal(const ShaderType type, const string& define, const bool addPrefix)
    {
        ModuleDefines& defines = _extraShaderDefines[to_base(type)];

        for (const ModuleDefine& it : defines)
        {
            if (it._addPrefix == addPrefix && it._define == define)
            {
                return;
            }
        }

        defines.emplace_back(define, addPrefix);
    }

    void Material::addShaderDefine(const ShaderType type, const string& define, const bool addPrefix)
    {
        if (type != ShaderType::COUNT)
        {
            addShaderDefineInternal(type, define, addPrefix);
        }
        else
        {
            addShaderDefine(define, addPrefix);
        }
    }

    bool Material::setShaderDefine(const ShaderType type, const string& define, const bool enabled, const bool addPrefix)
    {
        const U8 first = type == ShaderType::COUNT ? 0u : to_base(type);
        const U8 last = type == ShaderType::COUNT ? to_base(ShaderType::COUNT) : to_U8(first + 1u);

        bool changed = false;
        for (U8 i = first; i < last; ++i)
        {
            ModuleDefines& defines = _extraShaderDefines[i];
            const auto it = eastl::find_if(defines.begin(), defines.end(), [&define, addPrefix](const ModuleDefine& entry) noexcept
            {
                return entry._addPrefix == addPrefix && entry._define == define;
            });

            const bool present = it != defines.end();
            if (present == enabled)
            {
                continue;
            }

            if (enabled)
            {
                defines.emplace_back(define, addPrefix);
            }
            else
            {
                defines.erase(it);
            }
            changed = true;
        }

        if (changed)
        {
            properties()._needsNewShader = true;
        }

        return changed;
    }

    void Material::computeAndAppendShaderDefines( ShaderProgramDescriptor& shaderDescriptor, const RenderStagePass renderStagePass ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Streaming );

        const bool isDepthPass = IsDepthPass( renderStagePass );
        const bool isPrePass = renderStagePass._passType == RenderPassType::PRE_PASS;
        const bool isShadowPass = renderStagePass._stage == RenderStage::SHADOW;
        const bool isWorldAOPass = ShadowMap::IsWorldAOPass( renderStagePass );
        const Configuration& config = _context->context().config();

        DIVIDE_ASSERT( properties().shadingMode() != ShadingMode::COUNT, "Material computeShader error: Invalid shading mode specified!" );
        std::array<ModuleDefines, to_base( ShaderType::COUNT )> moduleDefines = {};

        if ( isShadowPass )
        {
            shaderDescriptor._globalDefines.emplace_back( "SHADOW_PASS", true );
            shaderDescriptor._globalDefines.emplace_back( "SKIP_REFLECT_REFRACT", true );

            if ( isWorldAOPass || to_base( renderStagePass._variant) == to_base( ShadowType::CSM ) )
            {
                shaderDescriptor._globalDefines.emplace_back( "ORTHO_PROJECTION", true );
                if ( isWorldAOPass )
                {
                    shaderDescriptor._globalDefines.emplace_back( "WORLD_AO_PASS", true );
                }
            }
        }
        else if ( isDepthPass )
        {
            shaderDescriptor._globalDefines.emplace_back( "PRE_PASS", true );
            shaderDescriptor._globalDefines.emplace_back( "SKIP_REFLECT_REFRACT", true );
        }
        if ( renderStagePass._stage == RenderStage::REFLECTION && to_base( renderStagePass._variant ) != to_base( ReflectorType::CUBE ) )
        {
            shaderDescriptor._globalDefines.emplace_back( "REFLECTION_PASS", true );
        }
        if ( renderStagePass._stage == RenderStage::DISPLAY )
        {
            shaderDescriptor._globalDefines.emplace_back( "MAIN_DISPLAY_PASS", true );
            // PostFX::persistFilterState and the editor's parallax menu recompute the shaders when these change
            if ( !PostFX::ReadsSceneNormals( config ) )
            {
                shaderDescriptor._globalDefines.emplace_back( "SCENE_NORMALS_FORWARD_ONLY", true );
            }
            if ( config.rendering.parallax.quality == 0u )
            {
                shaderDescriptor._globalDefines.emplace_back( "PARALLAX_OFF", true );
            }
            if ( config.rendering.MSAASamples > 0u )
            {
                shaderDescriptor._globalDefines.emplace_back( "SCENE_NORMALS_MSAA", true );
            }
            if ( !properties().isStatic() )
            {
                shaderDescriptor._globalDefines.emplace_back( "HAS_VELOCITY", true );
            }
        }
        for ( const char* define : FeaturesForStage( renderStagePass._stage )._materialDefines )
        {
            shaderDescriptor._globalDefines.emplace_back( define,
                                                          true );
        }
        if ( renderStagePass._passType == RenderPassType::OIT_PASS )
        {
            moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "OIT_PASS", true );
        }
        else if ( renderStagePass._passType == RenderPassType::TRANSPARENCY_PASS )
        {
            moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "TRANSPARENCY_PASS", true );
        }
        const bool isBlendedPass = renderStagePass._passType == RenderPassType::OIT_PASS ||
                                   renderStagePass._passType == RenderPassType::TRANSPARENCY_PASS;
        // Only the blended colour passes see the background a transmissive material lets through
        if ( properties().transmission() > 0.f && isBlendedPass )
        {
            moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "USE_TRANSMISSION", true );
        }
        switch ( properties().shadingMode() )
        {
            case ShadingMode::FLAT:        shaderDescriptor._globalDefines.emplace_back( "SHADING_MODE_FLAT", true );        break;
            case ShadingMode::TOON:        shaderDescriptor._globalDefines.emplace_back( "SHADING_MODE_TOON", true );        break;
            case ShadingMode::PBR_MR:      shaderDescriptor._globalDefines.emplace_back( "SHADING_MODE_PBR_MR", true );      break;
            case ShadingMode::PBR_SG:      shaderDescriptor._globalDefines.emplace_back( "SHADING_MODE_PBR_SG", true );      break;
            default:                       DIVIDE_UNEXPECTED_CALL();
        }

        const bool reliefPass = writesReliefDepth( renderStagePass._stage ) &&
                                renderStagePass._passType == RenderPassType::MAIN_PASS;
        if ( properties().specularAntiAliasing() && ComputesRoughness( renderStagePass, isAlphaTested() || reliefPass ) )
        {
            moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "USE_SPECULAR_AA", true );
        }

        switch (properties().reflectorType())
        {
            default:
            case ReflectorType::COUNT  : break;
            case ReflectorType::PLANAR :
            {
                shaderDescriptor._globalDefines.emplace_back("USE_PLANAR_REFLECTOR", true);
                // Only the main view reads the reflection (ApplyPlanarReflection)
                if ( properties().roughReflections() && renderStagePass._stage == RenderStage::DISPLAY )
                {
                    moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "USE_ROUGH_PLANAR_REFLECTION", true );
                }
            } break;
            case ReflectorType::CUBE   : shaderDescriptor._globalDefines.emplace_back("USE_CUBE_REFLECTOR", true); break;
        }

        switch (properties().refractorType())
        {
            default:
            case RefractorType::COUNT  : break;
            case RefractorType::PLANAR : shaderDescriptor._globalDefines.emplace_back("USE_PLANAR_REFRACTOR", true); break;
            case RefractorType::CUBE   : shaderDescriptor._globalDefines.emplace_back("USE_CUBE_REFRACTOR", true); break;
        }

        switch ( _topology )
        {
            case PrimitiveTopology::POINTS:                   shaderDescriptor._globalDefines.emplace_back( "GEOMETRY_POINTS", true );    break;
            case PrimitiveTopology::LINES:                                                                                                break;
            case PrimitiveTopology::LINE_STRIP:                                                                                           break;
            case PrimitiveTopology::LINES_ADJACENCY:                                                                                     break;
            case PrimitiveTopology::LINE_STRIP_ADJACENCY:     shaderDescriptor._globalDefines.emplace_back( "GEOMETRY_LINES", true );     break;
            case PrimitiveTopology::TRIANGLES:                                                                                            break;
            case PrimitiveTopology::TRIANGLE_STRIP:                                                                                       break;
            case PrimitiveTopology::TRIANGLE_FAN:                                                                                         break;
            case PrimitiveTopology::TRIANGLES_ADJACENCY:                                                                                  break;
            case PrimitiveTopology::TRIANGLE_STRIP_ADJACENCY: shaderDescriptor._globalDefines.emplace_back( "GEOMETRY_TRIANGLES", true ); break;
            case PrimitiveTopology::PATCH:                    shaderDescriptor._globalDefines.emplace_back( "GEOMETRY_PATCH", true );     break;
            case PrimitiveTopology::MESHLET:                  shaderDescriptor._globalDefines.emplace_back( "GEOMETRY_MESHLET", true );   break;
            default: DIVIDE_UNEXPECTED_CALL();
        }

        for ( U8 i = 0u; i < to_U8( AttribLocation::COUNT ); ++i )
        {
            const AttributeDescriptor& descriptor = _shaderAttributes._attributes[i];
            if ( descriptor._dataType != GFXDataFormat::COUNT )
            {
                shaderDescriptor._globalDefines.emplace_back( Util::StringFormat( "HAS_{}_ATTRIBUTE", Names::attribLocation[i] ).c_str(), true );
            }
        }
        if ( properties().multipliesByVertexColour() &&
             _shaderAttributes._attributes[to_base( AttribLocation::COLOR )]._dataType != GFXDataFormat::COUNT )
        {
            shaderDescriptor._globalDefines.emplace_back( "USE_VERTEX_COLOUR", true );
        }
        {
            SharedLock<SharedMutex> r_lock( _textureLock );
            if ( usesTextureTransforms() )
            {
                shaderDescriptor._globalDefines.emplace_back( "USE_TEXTURE_TRANSFORM", true );
            }
            if ( !properties().dielectricSpecular().isDefault() )
            {
                shaderDescriptor._globalDefines.emplace_back( "USE_DIELECTRIC_SPECULAR", true );
            }
            // A set the mesh lacks is sampled from the first one: the define stays off and the shader ignores the set mask
            if ( usesSecondUVSet() &&
                 _shaderAttributes._attributes[to_base( AttribLocation::TEXCOORD1 )]._dataType != GFXDataFormat::COUNT )
            {
                shaderDescriptor._globalDefines.emplace_back( "USE_SECOND_UV", true );
            }
        }

        if ( hasTransparency() )
        {
            moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "HAS_TRANSPARENCY", true );
            if ( !properties().overrides().transparencyEnabled() )
            {
                moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "OPAQUE_ALPHA", true );
            }

            const bool alphaTestedDepthPass = hasAlphaTestedDepthPass( renderStagePass._stage );
            if ( isAlphaTested() && !isDepthPass && renderStagePass._passType == RenderPassType::MAIN_PASS )
            {
                // The alpha-tested colour pass applies its own cutoff, unless its depth pass already cut the geometry out.
                moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "ALPHA_TEST_PASS", true );
                if ( alphaTestedDepthPass )
                {
                    moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "ALPHA_TEST_DEPTH_READY", true );
                }
            }
            else if ( isPrePass && alphaTestedDepthPass )
            {
                // Depth only: the pre-pass normals and velocity describe opaque surfaces
                moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "ALPHA_TEST_DEPTH_PASS", true );
            }
            else if ( ( properties().overrides().useAlphaDiscard() || isAlphaTested() ) && !isBlendedPass )
            {
                moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "USE_ALPHA_DISCARD", true );
            }

            if ( usesAlphaToCoverage( renderStagePass ) )
            {
                moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "ALPHA_TO_COVERAGE", true );
            }
        }

        if ( !config.rendering.shadowMapping.enabled )
        {
            moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "DISABLE_SHADOW_MAPPING", true );
        }
        else
        {
            if ( !config.rendering.shadowMapping.csm.enabled )
            {
                moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "DISABLE_SHADOW_MAPPING_CSM", true );
            }
            if ( !config.rendering.shadowMapping.spot.enabled )
            {
                moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "DISABLE_SHADOW_MAPPING_SPOT", true );
            }
            else if ( config.rendering.shadowMapping.spot.enableBlurring )
            {
                moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "PREFILTERED_SPOT_SHADOWS", true );
            }
            if ( !config.rendering.shadowMapping.point.enabled )
            {
                moduleDefines[to_base( ShaderType::FRAGMENT )].emplace_back( "DISABLE_SHADOW_MAPPING_POINT", true );
            }
        }

        shaderDescriptor._globalDefines.emplace_back( properties().isStatic() ? "NODE_STATIC" : "NODE_DYNAMIC", true );

        if ( properties().isInstanced() )
        {
            shaderDescriptor._globalDefines.emplace_back( "OVERRIDE_DATA_IDX", true );
        }

        if (properties().skinningMode() != SkinningMode::COUNT)
        {
            moduleDefines[to_base(ShaderType::VERTEX)].emplace_back("USE_GPU_SKINNING", true);
        }

        switch ( properties().skinningMode() )
        {
            case SkinningMode::MATRIX:     moduleDefines[to_base( ShaderType::VERTEX )].emplace_back( "USE_MATRIX_SKINNING", true ); break;
            case SkinningMode::DUAL_QUAT:  moduleDefines[to_base( ShaderType::VERTEX )].emplace_back( "USE_DUAL_QUAT_SKINNING", true ); break;

            default:
            case SkinningMode::COUNT: break;
        }
        if ( !properties().texturesInFragmentStageOnly() )
        {
            shaderDescriptor._globalDefines.emplace_back( "NEED_TEXTURE_DATA_ALL_STAGES", true );
        }

        for ( ShaderModuleDescriptor& module : shaderDescriptor._modules )
        {
            module._defines.insert( eastl::end( module._defines ), eastl::begin( moduleDefines[to_base( module._moduleType )] ), eastl::end( moduleDefines[to_base( module._moduleType )] ) );
            module._defines.insert( eastl::end( module._defines ), eastl::begin( _extraShaderDefines[to_base( module._moduleType )] ), eastl::end( _extraShaderDefines[to_base( module._moduleType )] ) );
            module._defines.emplace_back( "DEFINE_PLACEHOLDER", false );
        }

        // SharesNormalMapSlot must see caller-added module defines, which are merged above.
        // Display pre-pass caches normal maps in a GBuffer, so it's the only exception.
        // Without a normal map, a program that shares the slot reads no bump method and keeps the geometric normal.
        if ( ( !isDepthPass || renderStagePass._stage == RenderStage::DISPLAY ) &&
             ( ( properties().texturesInFragmentStageOnly() && SharesNormalMapSlot( shaderDescriptor ) ) ||
               ( _textures[to_base( TextureSlot::NORMALMAP )]._ptr != INVALID_HANDLE<Texture> &&
                 properties().bumpMethod() != BumpMethod::NONE ) ) )
        {
            shaderDescriptor._globalDefines.emplace_back( "COMPUTE_TBN", true );
        }

        if ( renderStagePass._stage == RenderStage::DISPLAY &&
             properties().bumpMethod() == BumpMethod::PARALLAX_OCCLUSION &&
             _textures[to_base( TextureSlot::HEIGHTMAP )]._ptr != INVALID_HANDLE<Texture> &&
             UsesStandardMaterialStages( shaderDescriptor ) )
        {
            shaderDescriptor._globalDefines.emplace_back( "MESH_POM", true );
            // A cutout's pre-pass still marches, because its coverage must match the colour pass at the shifted UV
            const bool discards = hasTransparency() && ( isAlphaTested() || properties().overrides().useAlphaDiscard() );
            if ( ShadesReliefForward( config ) && !discards )
            {
                shaderDescriptor._globalDefines.emplace_back( "RELIEF_FORWARD_ONLY", true );
                if ( properties().specularAntiAliasing() && !ComputesRoughness( renderStagePass, reliefPass ) )
                {
                    // The colour pass now owns the roughness that the pre-pass would have filtered
                    shaderDescriptor._globalDefines.emplace_back( "USE_SPECULAR_AA", true );
                }
            }
            if ( reliefPass )
            {
                if ( !isAlphaTested() )
                {
                    shaderDescriptor._globalDefines.emplace_back( "ALPHA_TEST_PASS", true );
                }
                if ( properties().parallaxDepthOffset() )
                {
                    shaderDescriptor._globalDefines.emplace_back( "POM_DEPTH_OFFSET", true );
                }
                if ( properties().parallaxClipUV() )
                {
                    shaderDescriptor._globalDefines.emplace_back( "POM_CLIP_UV", true );
                }
                if ( properties().parallaxCurvature() )
                {
                    shaderDescriptor._globalDefines.emplace_back( "POM_CURVATURE", true );
                }
            }
            if ( !isPrePass && properties().parallaxSelfShadow() )
            {
                shaderDescriptor._globalDefines.emplace_back( "SURFACE_RELIEF_SHADOW", true );
            }
        }
        appendTextureShaderDefines( shaderDescriptor, isPrePass, isShadowPass );
    }

    bool Material::UsesStandardMaterialStages( const ShaderProgramDescriptor& shaderDescriptor ) noexcept
    {
        if ( shaderDescriptor._modules.size() != 2u )
        {
            return false;
        }

        const ShaderModuleDescriptor* vertex = nullptr;
        const ShaderModuleDescriptor* fragment = nullptr;
        for ( const ShaderModuleDescriptor& module : shaderDescriptor._modules )
        {
            if ( module._moduleType == ShaderType::VERTEX )
            {
                vertex = &module;
            }
            else if ( module._moduleType == ShaderType::FRAGMENT )
            {
                fragment = &module;
            }
        }
        if ( vertex == nullptr || fragment == nullptr )
        {
            return false;
        }

        const bool standardVertex = vertex->_sourceFile == "baseVertexShaders.glsl" ||
                                    HasDefine( vertex->_defines, "SHARE_NORMAL_MAP_SLOT" );
        const bool standardColour = fragment->_sourceFile == "material.glsl" && fragment->_variant.empty();
        const bool standardDepth  = fragment->_sourceFile == "depthPass.glsl" &&
                                   ( fragment->_variant == "PrePass" ||
                                     fragment->_variant == "Shadow" ||
                                     fragment->_variant == "Shadow.VSM" );
        return standardVertex && ( standardColour || standardDepth );
    }

    bool Material::HasCommonMaterialInputs( const ShaderProgramDescriptor& shaderDescriptor ) noexcept
    {
        return UsesStandardMaterialStages( shaderDescriptor ) &&
               !HasShaderDefine( shaderDescriptor, "NEED_TEXTURE_DATA_ALL_STAGES" ) &&
               !HasRawShaderText( shaderDescriptor ) &&
               HasDefine( shaderDescriptor._globalDefines, "USE_UNIT0_TEXTURE" ) &&
               HasDefine( shaderDescriptor._globalDefines, "USE_OPACITY_TEXTURE" );
    }

    bool Material::SharesNormalMapSlot( const ShaderProgramDescriptor& shaderDescriptor ) noexcept
    {
        const bool sharedVertex = std::ranges::any_of(
            shaderDescriptor._modules,
            []( const ShaderModuleDescriptor& module )
            {
                return module._moduleType == ShaderType::VERTEX &&
                       HasDefine( module._defines, "SHARE_NORMAL_MAP_SLOT" );
            } );
        // Only where a fallback can be bound: a depth-only program declares no textures at all
        return sharedVertex &&
               ( shaderDescriptor._modules.size() == 1u || UsesStandardMaterialStages( shaderDescriptor ) ) &&
               !HasShaderDefine( shaderDescriptor, "NEED_TEXTURE_DATA_ALL_STAGES" ) &&
               !HasRawShaderText( shaderDescriptor );
    }

    U16 Material::FallbackTextureSlots( const ShaderProgramDescriptor& shaderDescriptor ) noexcept
    {
        if ( !HasCommonMaterialInputs( shaderDescriptor ) )
        {
            return 0u;
        }

        U16 slots = to_U16( ( 1u << to_base( TextureSlot::UNIT0 ) ) | ( 1u << to_base( TextureSlot::OPACITY ) ) );
        if ( SharesNormalMapSlot( shaderDescriptor ) &&
             HasDefine( shaderDescriptor._globalDefines, g_textureUseDefines[to_base( TextureSlot::NORMALMAP )] ) )
        {
            slots |= to_U16( 1u << to_base( TextureSlot::NORMALMAP ) );
        }
        return slots;
    }

    void Material::appendTextureShaderDefines( ShaderProgramDescriptor& shaderDescriptor, const bool isPrePass, const bool isShadowPass ) const
    {
        const bool commonInputs    = properties().texturesInFragmentStageOnly() &&
                                     UsesStandardMaterialStages( shaderDescriptor ) &&
                                     !HasShaderDefine( shaderDescriptor, "NEED_TEXTURE_DATA_ALL_STAGES" ) &&
                                     !HasRawShaderText( shaderDescriptor );
        const bool sharedNormalMap = !isShadowPass && properties().texturesInFragmentStageOnly() &&
                                     SharesNormalMapSlot( shaderDescriptor );
        for ( U8 i = 0u; i < to_U8( TextureSlot::COUNT ); ++i )
        {
            const TextureSlot slot = static_cast<TextureSlot>(i);
            if ( ( commonInputs && ( slot == TextureSlot::UNIT0 || slot == TextureSlot::OPACITY ) ) ||
                 ( sharedNormalMap && slot == TextureSlot::NORMALMAP ) ||
                 usesTextureInShader( slot, isPrePass, isShadowPass ) )
            {
                shaderDescriptor._globalDefines.emplace_back( g_textureUseDefines[i], true );
            }
        }
    }

    bool Material::usesTextureInShader( const TextureSlot slot, const bool isPrePass, const bool isShadowPass ) const noexcept
    {
        if ( _textures[to_base( slot )]._ptr == INVALID_HANDLE<Texture> )
        {
            return false;
        }

        if ( !isPrePass && !isShadowPass )
        {
            return true;
        }

        bool add = _textures[to_base( slot )]._useInGeometryPasses;
        if ( !add )
        {
            if ( hasTransparency() )
            {
                if ( slot == TextureSlot::UNIT0 )
                {
                    add = properties().translucencySource() == TranslucencySource::ALBEDO_TEX;
                }
                else if ( slot == TextureSlot::OPACITY )
                {
                    add = properties().translucencySource() == TranslucencySource::OPACITY_MAP_A ||
                          properties().translucencySource() == TranslucencySource::OPACITY_MAP_R;
                }
            }

            if ( isPrePass )
            {
                // Some best-fit heuristics that will surely break at one point
                switch ( slot )
                {
                    case TextureSlot::NORMALMAP:
                    case TextureSlot::HEIGHTMAP:
                    {
                        add = true;
                    } break;
                    case TextureSlot::SPECULAR:
                    {
                        // Specular-glossiness roughness comes from the glossiness in the specular texture's alpha channel
                        add = properties().shadingMode() == ShadingMode::PBR_SG;
                    } break;
                    case TextureSlot::METALNESS:
                    {
                        add = properties().usePackedOMR();
                    } break;
                    case TextureSlot::ROUGHNESS:
                    {
                        add = !properties().usePackedOMR();
                    } break;
                    default: break;
                };
            }
        }

        return add;
    }

    bool Material::unload()
    {
        ShaderComputeQueue& shaderQueue = _context->shaderComputeQueue();
        for ( auto& stage : _shaderInfo )
        {
            for ( auto& pass : stage )
            {
                for ( ShaderProgramInfo& info : pass )
                {
                    if ( info._shaderQueued.load( std::memory_order_acquire ) )
                    {
                        shaderQueue.cancel( info );
                    }
                }
            }
        }
        for ( auto& pass : _debugShaderInfo )
        {
            for ( ShaderProgramInfo& info : pass )
            {
                if ( info._shaderQueued.load( std::memory_order_acquire ) )
                {
                    shaderQueue.cancel( info );
                }
            }
        }
        shaderQueue.waitForPendingLoads();
        _inactiveDebugViews.clear();

        {
            LockGuard<SharedMutex> lock( _textureLock );
            invalidateDescriptorSets();
        }
        for ( TextureInfo& tex : _textures )
        {
            DestroyResource(tex._ptr);
        }
        _albedoSortKey.store( I64_LOWEST, std::memory_order_relaxed );
        s_extensionPool.release( _extensionOffset.exchange( 0u, std::memory_order_acq_rel ) );

        for ( U8 s = 0u; s < to_U8( RenderStage::COUNT ); ++s )
        {
            auto& passMapShaders = _shaderInfo[s];
            for ( U8 p = 0u; p < to_U8( RenderPassType::COUNT ); ++p )
            {
                auto& shaders = passMapShaders[p];
                for ( ShaderProgramInfo& info : shaders )
                {
                    info = {};
                }
            }
        }
        for ( auto& pass : _debugShaderInfo )
        {
            for ( ShaderProgramInfo& info : pass )
            {
                info = {};
            }
        }

        if ( _baseMaterial != INVALID_HANDLE<Material> )
        {
            Material* baseMat = Get(_baseMaterial);
            DIVIDE_ASSERT(baseMat != nullptr);
            if ( baseMat != nullptr )
            {
                LockGuard<SharedMutex> w_lock( baseMat->_instanceLock );
                erase_if( baseMat->_instances,
                          [guid = getGUID()]( Handle<Material> instance ) noexcept
                          {
                              if ( instance == INVALID_HANDLE<Material> )
                              {
                                  return true;
                              }

                              Material* mat = Get(instance);
                              return mat == nullptr || mat->getGUID() == guid;
                          } );
            }
        }

        LockGuard<SharedMutex> r_lock( _instanceLock );
        erase_if(_instances,
                 [](Handle<Material> instance) noexcept
                 {
                    return instance == INVALID_HANDLE<Material>;
                 });

        for ( Handle<Material> instance : _instances )
        {
            Material* mat = Get(instance);
            if ( mat != nullptr )
            {
                mat->_baseMaterial = INVALID_HANDLE<Material>;
            }
        }

        return true;
    }

    U32 Material::editedRenderStateFields( const RenderStagePass& renderStagePass ) const noexcept
    {
        U32 ret = 0u;
        for ( const RenderStateEdit& edit : _renderStateEdits )
        {
            if ( edit._stagePass._stage == renderStagePass._stage &&
                 edit._stagePass._passType == renderStagePass._passType &&
                 edit._stagePass._variant == renderStagePass._variant )
            {
                ret |= edit._fields;
            }
        }
        return ret;
    }

    void Material::applyRenderStateEdits( const RenderStagePass& renderStagePass, RenderStateBlock& blockInOut ) const noexcept
    {
        for ( const RenderStateEdit& edit : _renderStateEdits )
        {
            if ( edit._stagePass._stage == renderStagePass._stage &&
                 edit._stagePass._passType == renderStagePass._passType &&
                 edit._stagePass._variant == renderStagePass._variant )
            {
                CopyFields( edit._block, edit._fields, blockInOut );
            }
        }
    }

    void Material::restoreRenderStateField( const RenderStagePass& renderStagePass, const RenderStateBlock& source, const U32 field, const bool setByHand )
    {
        const RenderStagePass stagePass{ ._stage = renderStagePass._stage, ._passType = renderStagePass._passType, ._variant = renderStagePass._variant };
        auto edit = std::find_if( begin( _renderStateEdits ), end( _renderStateEdits ), [&stagePass]( const RenderStateEdit& candidate ) noexcept
        {
            return candidate._stagePass == stagePass;
        } );
        if ( edit == end( _renderStateEdits ) )
        {
            edit = _renderStateEdits.insert( edit, RenderStateEdit{ ._stagePass = stagePass } );
        }
        CopyFields( source, field, edit->_block );
        edit->_fields = setByHand ? edit->_fields | field : edit->_fields & ~field;
        if ( edit->_fields == 0u )
        {
            _renderStateEdits.erase( edit );
        }

        _defaultRenderStates[to_base( stagePass._stage )][to_base( stagePass._passType )][to_base( stagePass._variant )] = {};
        _coverageRevision.fetch_add( 1u, std::memory_order_relaxed );
        _renderStatesUpdated = true;
    }

    void Material::setRenderStateBlock( const RenderStateBlock& renderStateBlock, const RenderStage stage, const RenderPassType pass, const RenderStagePass::VariantType variant )
    {
        _coverageRevision.fetch_add(1u, std::memory_order_relaxed);
        _renderStatesUpdated = true;
        for ( U8 s = 0u; s < to_U8( RenderStage::COUNT ); ++s )
        {
            for ( U8 p = 0u; p < to_U8( RenderPassType::COUNT ); ++p )
            {
                const RenderStage crtStage = static_cast<RenderStage>(s);
                const RenderPassType crtPass = static_cast<RenderPassType>(p);
                if ( (stage != RenderStage::COUNT && stage != crtStage) || (pass != RenderPassType::COUNT && pass != crtPass) )
                {
                    continue;
                }
                for ( U8 v = 0u; v < to_U8( RenderStagePass::VariantType::COUNT ); ++v )
                {
                    const RenderStagePass::VariantType crtVariant = static_cast<RenderStagePass::VariantType>(v);
                    if ( variant != RenderStagePass::VariantType::COUNT && variant != crtVariant )
                    {
                        continue;
                    }

                    const RenderStagePass stagePass{ ._stage = crtStage, ._passType = crtPass, ._variant = crtVariant };
                    const U32 changed = ChangedFields( renderStateBlock, getOrCreateRenderStateBlock( stagePass ) );
                    U32 fields        = changed & ChangedFields( renderStateBlock, computeRenderState( stagePass ) );
                    RenderStateBlock editedBlock = renderStateBlock;
                    erase_if( _renderStateEdits, [stagePass, changed, &fields, &editedBlock]( const RenderStateEdit& edit ) noexcept
                    {
                        const bool samePass = edit._stagePass == stagePass;
                        // An earlier edit stays even while the computed state happens to have the same value
                        const U32 keptFields = samePass ? edit._fields & ~changed : 0u;
                        CopyFields( edit._block, keptFields, editedBlock );
                        fields |= keptFields;
                        return samePass;
                    } );
                    if ( fields != 0u )
                    {
                        _renderStateEdits.push_back( { editedBlock, fields, stagePass } );
                    }
                    _defaultRenderStates[s][p][v] = { renderStateBlock, true };
                }
            }
        }
    }

    TranslucencySource Material::SelectTranslucencySource( const TransparencyInputs& inputs ) noexcept
    {
        TranslucencySource source = TranslucencySource::COUNT;
        if ( inputs._enabled )
        {
            const bool useAlbedo = inputs._hasAlbedo && inputs._albedoOperation != TextureOperation::NONE;
            // Without an explicit cutout, near-opaque base colours stay opaque
            const F32 baseAlphaThreshold = inputs._explicitCutout ? 1.f : 0.95f;
            if ( inputs._baseAlpha < baseAlphaThreshold && ( !useAlbedo || inputs._albedoOperation != TextureOperation::REPLACE ) )
            {
                source = TranslucencySource::ALBEDO_COLOUR;
            }
            // The shader multiplies vertex alpha into every source, so an opaque texture leaves it to the colour path
            if ( inputs._vertexAlpha )
            {
                source = TranslucencySource::ALBEDO_COLOUR;
            }
            if ( useAlbedo && inputs._albedoHasTransparency && ( !inputs._ignoreAlbedoAlpha || inputs._albedoAlphaIsOpacity ) )
            {
                source = TranslucencySource::ALBEDO_TEX;
            }
            if ( inputs._hasOpacity && inputs._opacityOperation != TextureOperation::NONE )
            {
                source = inputs._opacityUsesAlpha ? TranslucencySource::OPACITY_MAP_A : TranslucencySource::OPACITY_MAP_R;
            }
        }
        // Transmission blends even with transparency off: the shader lowers coverage by the transmission, and an opaque
        // material keeps ignoring its own alpha (OPAQUE_ALPHA)
        if ( source == TranslucencySource::COUNT && inputs._hasTransmission )
        {
            source = TranslucencySource::ALBEDO_COLOUR;
        }
        return source;
    }

    bool Material::AlphaTestedFromContent( const TranslucencySource source, const TransparencyInputs& inputs ) noexcept
    {
        switch ( source )
        {
            case TranslucencySource::ALBEDO_TEX:    return !inputs._albedoHasTranslucency;
            case TranslucencySource::OPACITY_MAP_A: return !inputs._opacityHasTranslucency;
            default: break;
        }
        return false;
    }

    void Material::updateTransparency()
    {
        const TranslucencySource oldSource = properties()._translucencySource;
        const TextureInfo& albedo = _textures[to_base( TextureSlot::UNIT0 )];
        const TextureInfo& opacity = _textures[to_base( TextureSlot::OPACITY )];
        const bool hasAlbedo = albedo._ptr != INVALID_HANDLE<Texture>;
        const bool hasOpacity = opacity._ptr != INVALID_HANDLE<Texture>;

        TransparencyInputs inputs{};
        inputs._baseAlpha = properties().baseColour().a;
        inputs._albedoOperation = albedo._operation;
        inputs._opacityOperation = opacity._operation;
        inputs._enabled = properties().overrides().transparencyEnabled();
        inputs._ignoreAlbedoAlpha = properties().overrides().ignoreTexDiffuseAlpha();
        inputs._albedoAlphaIsOpacity = properties().albedoAlphaIsOpacity();
        inputs._hasAlbedo = hasAlbedo;
        inputs._albedoHasTransparency = hasAlbedo && Get( albedo._ptr )->hasTransparency();
        inputs._albedoHasTranslucency = hasAlbedo && Get( albedo._ptr )->hasTranslucency();
        inputs._hasOpacity = hasOpacity;
        inputs._opacityUsesAlpha = hasOpacity &&
                                   NumChannels( Get( opacity._ptr )->descriptor()._baseFormat ) == 4u &&
                                   Get( opacity._ptr )->hasTransparency();
        inputs._opacityHasTranslucency = hasOpacity && Get( opacity._ptr )->hasTranslucency();
        // Content-driven materials keep ignoring vertex alpha: their model states no alpha mode to honour
        inputs._vertexAlpha = properties().multipliesByVertexColour() &&
                              !properties().overrides().alphaModeFromContent() &&
                              _shaderAttributes._attributes[to_base( AttribLocation::COLOR )]._dataType != GFXDataFormat::COUNT;
        inputs._explicitCutout = properties().overrides().alphaTested() && !properties().overrides().alphaModeFromContent();
        // A cutout cannot show what is behind it, so transmission alone does not make it transparent
        inputs._hasTransmission = properties().transmission() > 0.f && !properties().overrides().alphaTested();

        properties()._translucencySource = SelectTranslucencySource( inputs );
        properties()._needsNewShader |= oldSource != properties().translucencySource();

        if ( properties().overrides().alphaModeFromContent() )
        {
            properties().contentAlphaTested( AlphaTestedFromContent( properties().translucencySource(), inputs ) );
        }
    }

    void Material::invalidateDescriptorSets() noexcept
    {
        _coverageRevision.fetch_add(1u, std::memory_order_relaxed);
        for ( auto& passBindings : _resourceBindings )
        {
            for ( auto& fallbackBindings : passBindings )
            {
                for ( CachedResourceBindings& cached : fallbackBindings )
                {
                    cached._currentRecord.store( nullptr, std::memory_order_relaxed );
                    cached._bindings.reset();
                }
            }
        }
        _descriptorSetMainPass._bindingCount = 0u;
        _descriptorSetSecondaryPass._bindingCount = 0u;
        _descriptorSetPrePass._bindingCount = 0u;
        _descriptorSetShadow._bindingCount = 0u;
    }

    bool Material::writesReliefDepth( const RenderStage stage ) const noexcept
    {
        return stage == RenderStage::DISPLAY && _lateRelief;
    }

    RenderStateBlock Material::computeRenderState( const RenderStagePass renderStagePass )
    {
        RenderStateBlock ret{};
        ret._cullMode = properties().doubleSided() ? CullMode::NONE : CullMode::BACK;
        ret._colourWrite.b[0] = ret._colourWrite.b[1] = ret._colourWrite.b[2] = ret._colourWrite.b[3] = true;

        if ( IsDepthPass( renderStagePass ) ) // DEPTH, Z-PREPASS, SHADOW
        {
            ret._zFunc = ComparisonFunction::LEQUAL;
            ret._depthWriteEnabled = true;

            if ( IsShadowPass( renderStagePass ) ) //SHADOW
            {
                ret._colourWrite.b[2] = ret._colourWrite.b[3] = false;
            }
            else if ( IsZPrePass( renderStagePass ) ) //Z-PRE_PASS
            {
                NOP();
            }
            else //DEPTH
            {
                ret._colourWrite.b[0] = ret._colourWrite.b[1] = ret._colourWrite.b[2] = ret._colourWrite.b[3] = false;
            }
        }
        else if( renderStagePass._passType == RenderPassType::MAIN_PASS )
        {
            if ( isAlphaTested() )
            {
                // Alpha-tested geometry skips the depth pre-pass. It writes its own depth, here or in its depth pass.
                // Like blended transparency, it is drawn without back-face culling.
                const bool depthReady = HasAlphaTestedDepthPass( renderStagePass._stage );
                ret._zFunc = depthReady ? ComparisonFunction::EQUAL : ComparisonFunction::LEQUAL;
                ret._depthWriteEnabled = !depthReady;
                ret._cullMode = CullMode::NONE;
            }
            else
            {
                ret._zFunc = ComparisonFunction::EQUAL;
                ret._depthWriteEnabled = false;
            }
        }
        else //OIT/TRANSPARENT
        {
            DIVIDE_ASSERT( renderStagePass._passType == RenderPassType::OIT_PASS ||
                           renderStagePass._passType == RenderPassType::TRANSPARENCY_PASS );
            ret._zFunc = ComparisonFunction::LEQUAL;
            ret._depthWriteEnabled = false;
            ret._cullMode = CullMode::NONE;
        }
        if ( _computeRenderStateCBK )
        {
            _computeRenderStateCBK( this, renderStagePass, ret );
        }
        return ret;
    }

    const RenderStateBlock& Material::getOrCreateRenderStateBlock( const RenderStagePass renderStagePass )
    {
        auto&[ret, isSet] = _defaultRenderStates[to_base( renderStagePass._stage )][to_base( renderStagePass._passType )][to_base( renderStagePass._variant )];
        // If we haven't defined a state for this variant, use the default one
        if ( !isSet )
        {
            ret = computeRenderState( renderStagePass );
            applyRenderStateEdits( renderStagePass, ret );
            isSet = true;
        }

        if ( HasAlphaTestedDepthPass( renderStagePass._stage ) && isAlphaTested() )
        {
            matchAlphaTestedDepthPass( renderStagePass, ret );
        }

        return ret;
    }

    RenderStateBlock Material::pipelineRenderState( const RenderStagePass renderStagePass )
    {
        // Never expose the temporary depth override to material editing or serialisation.
        RenderStateBlock state = getOrCreateRenderStateBlock( renderStagePass );
        if ( writesReliefDepth( renderStagePass._stage ) && renderStagePass._passType == RenderPassType::MAIN_PASS )
        {
            state._zFunc             = ComparisonFunction::LEQUAL;
            state._depthWriteEnabled = true;
        }
        return state;
    }

    void Material::matchAlphaTestedDepthPass( const RenderStagePass renderStagePass, RenderStateBlock& blockInOut )
    {
        RenderStateBlock matched = blockInOut;
        if ( renderStagePass._passType == RenderPassType::MAIN_PASS )
        {
            matched._zFunc = ComparisonFunction::EQUAL;
            matched._depthTestEnabled = true;
            matched._depthWriteEnabled = false;
        }
        else if ( renderStagePass._passType == RenderPassType::PRE_PASS )
        {
            RenderStagePass colourPass = renderStagePass;
            colourPass._passType = RenderPassType::MAIN_PASS;

            matched = getOrCreateRenderStateBlock( colourPass );
            matched._zFunc = ComparisonFunction::LEQUAL;
            matched._depthWriteEnabled = true;
            matched._stencilWriteMask = 0u; // Only the colour pass may change what its stencil test reads
        }

        if ( blockInOut != matched )
        {
            blockInOut = matched;
        }
    }

    bool Material::usesAlphaToCoverage( const RenderStagePass renderStagePass ) const noexcept
    {
        return isAlphaTested() && AlphaToCoverageTarget( renderStagePass, hasAlphaTestedDepthPass( renderStagePass._stage ), _context->context().config() );
    }

    bool Material::ComputesRoughness( const RenderStagePass renderStagePass, const bool alphaTested ) noexcept
    {
        if ( IsDepthPass( renderStagePass ) )
        {
            return IsZPrePass( renderStagePass );
        }

        // Alpha-tested geometry writes no normals or roughness before its colour pass, so that pass has none to read.
        const bool readsGBuffer = renderStagePass._stage == RenderStage::DISPLAY &&
                                  renderStagePass._passType == RenderPassType::MAIN_PASS &&
                                  !alphaTested;
        return !readsGBuffer;
    }

    bool Material::AlphaToCoverageTarget( const RenderStagePass renderStagePass, const bool depthFirst, const Configuration& config ) noexcept
    {
        if ( IsShadowPass( renderStagePass ) )
        {
            // The world AO depth maps are single-sampled, whatever the cascades use.
            if ( ShadowMap::IsWorldAOPass( renderStagePass ) )
            {
                return false;
            }
            if ( to_base( renderStagePass._variant ) == to_base( ShadowType::CSM ) )
            {
                return config.rendering.shadowMapping.csm.MSAASamples > 0u;
            }
            if ( to_base( renderStagePass._variant ) == to_base( ShadowType::SINGLE ) )
            {
                return config.rendering.shadowMapping.spot.MSAASamples > 0u;
            }
            return false;
        }

        // The display stage is the only colour stage that renders into a multisampled target.
        // Whichever pass writes the depth picks the samples.
        return renderStagePass._stage == RenderStage::DISPLAY &&
               renderStagePass._passType == ( depthFirst ? RenderPassType::PRE_PASS : RenderPassType::MAIN_PASS ) &&
               config.rendering.MSAASamples > 0u;
    }

    void Material::getSortKeys( const RenderStagePass renderStagePass, I64& shaderKey, I64& textureKey, bool& transparencyFlag ) const
    {
        shaderKey        = shaderInfo( renderStagePass )._shaderKeyCache;
        textureKey       = _albedoSortKey.load( std::memory_order_relaxed );
        transparencyFlag = hasTransparency();
    }

    FColour4 Material::getBaseColour( bool& hasTextureOverride, Handle<Texture>& textureOut ) const noexcept
    {
        textureOut = INVALID_HANDLE<Texture>;
        hasTextureOverride = _textures[to_base( TextureSlot::UNIT0 )]._ptr != INVALID_HANDLE<Texture>;
        if ( hasTextureOverride )
        {
            textureOut = _textures[to_base( TextureSlot::UNIT0 )]._ptr;
        }

        return properties().baseColour();
    }

    FColour3 Material::getEmissive( bool& hasTextureOverride, Handle<Texture>& textureOut ) const noexcept
    {
        textureOut = INVALID_HANDLE<Texture>;
        hasTextureOverride = _textures[to_base( TextureSlot::EMISSIVE )]._ptr != INVALID_HANDLE<Texture>;
        if ( hasTextureOverride )
        {
            textureOut = _textures[to_base( TextureSlot::EMISSIVE )]._ptr;
        }

        return properties().emissive();
    }

    FColour3 Material::getAmbient( bool& hasTextureOverride, Handle<Texture>& textureOut ) const noexcept
    {
        textureOut = INVALID_HANDLE<Texture>;
        hasTextureOverride = false;

        return properties().ambient();
    }

    FColour3 Material::getSpecular( bool& hasTextureOverride, Handle<Texture>& textureOut ) const noexcept
    {
        textureOut = INVALID_HANDLE<Texture>;
        hasTextureOverride = _textures[to_base( TextureSlot::SPECULAR )]._ptr != INVALID_HANDLE<Texture>;
        if ( hasTextureOverride )
        {
            textureOut = _textures[to_base( TextureSlot::SPECULAR )]._ptr;
        }
        return properties().specular();
    }

    F32 Material::getMetallic( bool& hasTextureOverride, Handle<Texture>& textureOut ) const noexcept
    {
        textureOut = INVALID_HANDLE<Texture>;
        hasTextureOverride = _textures[to_base( TextureSlot::METALNESS )]._ptr != INVALID_HANDLE<Texture>;
        if ( hasTextureOverride )
        {
            textureOut = _textures[to_base( TextureSlot::METALNESS )]._ptr;
        }
        return properties().metallic();
    }

    F32 Material::getRoughness( bool& hasTextureOverride, Handle<Texture>& textureOut ) const noexcept
    {
        textureOut = INVALID_HANDLE<Texture>;
        hasTextureOverride = _textures[to_base( TextureSlot::ROUGHNESS )]._ptr != INVALID_HANDLE<Texture>;
        if ( hasTextureOverride )
        {
            textureOut = _textures[to_base( TextureSlot::ROUGHNESS )]._ptr;
        }
        return properties().roughness();
    }

    F32 Material::getOcclusion( bool& hasTextureOverride, Handle<Texture>& textureOut ) const noexcept
    {
        textureOut = INVALID_HANDLE<Texture>;
        hasTextureOverride = _textures[to_base( TextureSlot::OCCLUSION )]._ptr != INVALID_HANDLE<Texture>;
        if ( hasTextureOverride )
        {
            textureOut = _textures[to_base( TextureSlot::OCCLUSION )]._ptr;
        }
        return properties().occlusion();
    }

    bool Material::textureReplacesFactor( const TextureSlot slot ) const noexcept
    {
        const TextureInfo& info = _textures[to_base( slot )];
        if ( info._ptr == INVALID_HANDLE<Texture> || info._operation == TextureOperation::NONE )
        {
            return false;
        }

        switch ( slot )
        {
            // getTextureOMR: a separate texture overwrites the factor, a packed one scales it
            case TextureSlot::METALNESS:
            case TextureSlot::ROUGHNESS: return !properties().usePackedOMR();
            case TextureSlot::OCCLUSION: return true;
            // getSpecular applies the texture operation to the factor
            case TextureSlot::SPECULAR: return info._operation == TextureOperation::REPLACE;
            // Emissive multiplies its texture, and base colour alpha can still drive translucency under REPLACE
            default: break;
        }

        return false;
    }

    void Material::getData( const U32 bestProbeID, NodeMaterialData& dataOut )
    {
        const FColour3& specColour = properties().specular();

        const bool useOpacityAlphaChannel = properties().translucencySource() == TranslucencySource::OPACITY_MAP_A;
        const bool useAlbedoTexAlphachannel = properties().translucencySource() == TranslucencySource::ALBEDO_TEX;

        //ToDo: Maybe store all of these material properties in an internal, cached, NodeMaterialData structure? -Ionut
        dataOut._albedo.set( properties().baseColour() );
        dataOut._colourData.set( properties().ambient(), 0.f );
        dataOut._emissiveAndParallax.set( properties().emissive(), properties().parallaxFactor() );
        dataOut._data.x = Util::PACK_UNORM4x8( CLAMPED_01( properties().occlusion() ),
                                               CLAMPED_01( properties().metallic() ),
                                               CLAMPED_01( properties().roughness() ),
                                               (properties().doubleSided() ? 1.f : 0.f) );
        dataOut._data.y = Util::PACK_UNORM4x8( CLAMPED_01( specColour.r ),
                                               CLAMPED_01( specColour.g ),
                                               CLAMPED_01( specColour.b ),
                                               properties().usePackedOMR() ? 1.f : 0.f );
        // A program that shares the normal map slot skips bump mapping when the material has no normal map
        const BumpMethod bumpMethod = _textures[to_base( TextureSlot::NORMALMAP )]._ptr != INVALID_HANDLE<Texture>
                                        ? properties().bumpMethod()
                                        : BumpMethod::NONE;
        dataOut._data.z = Util::PACK_UNORM4x8( to_U8( bumpMethod ),
                                               to_U8( properties().shadingMode() ),
                                               0u,
                                               0u );
        dataOut._data.w = bestProbeID;
        dataOut._factors.set( properties().normalScale(), properties().occlusionStrength(), properties().alphaCutoff(),
                              std::bit_cast<F32>( _extensionOffset.load( std::memory_order_acquire ) ) );

        const TextureInfo& albedoTexture = _textures[to_base( TextureSlot::UNIT0 )];
        const TextureInfo& opacityTexture = _textures[to_base( TextureSlot::OPACITY )];
        const TextureOperation albedoOperation = albedoTexture._ptr != INVALID_HANDLE<Texture> ? albedoTexture._operation : TextureOperation::NONE;
        const TextureOperation opacityOperation = opacityTexture._ptr != INVALID_HANDLE<Texture> ? opacityTexture._operation : TextureOperation::NONE;

        dataOut._textureOperations.x = Util::PACK_UNORM4x8( to_U8( albedoOperation ),
                                                            to_U8( _textures[to_base( TextureSlot::UNIT1 )]._operation ),
                                                            to_U8( _textures[to_base( TextureSlot::SPECULAR )]._operation ),
                                                            to_U8( _textures[to_base( TextureSlot::EMISSIVE )]._operation ) );
        dataOut._textureOperations.y = Util::PACK_UNORM4x8( to_U8( _textures[to_base( TextureSlot::OCCLUSION )]._operation ),
                                                            to_U8( _textures[to_base( TextureSlot::METALNESS )]._operation ),
                                                            to_U8( _textures[to_base( TextureSlot::ROUGHNESS )]._operation ),
                                                            to_U8( opacityOperation ) );
        dataOut._textureOperations.z = Util::PACK_UNORM4x8( useAlbedoTexAlphachannel ? 1.f : 0.f,
                                                            useOpacityAlphaChannel ? 1.f : 0.f,
                                                            properties().specGloss().x,
                                                            properties().specGloss().y );
        // Byte 0: receives shadows, byte 1: decal layer mask (both unpacked as UNORM), bits 16+: one UV set bit per texture slot
        U32 uvSetMask = 0u;
        for ( size_t i = 0u; i < _textures.size(); ++i )
        {
            uvSetMask |= (_textures[i]._uvSet == 1u ? 1u : 0u) << i;
        }
        dataOut._textureOperations.w = Util::PACK_UNORM4x8( properties().receivesShadows() ? 1.f : 0.f,
                                                            to_F32( properties().decalLayerMask() ) / 255.f,
                                                            0.f,
                                                            0.f ) | (uvSetMask << 16u);
    }

    void Material::AddMissingCommonMaterialBindings( DescriptorSet& descriptorInOut,
                                                     const U16 fallbackSlots,
                                                     const ImageView& fallback,
                                                     const SamplerDescriptor sampler )
    {
        for ( U8 slot = 0u; slot < to_U8( TextureSlot::COUNT ); ++slot )
        {
            if ( ( fallbackSlots & ( 1u << slot ) ) != 0u && !HasBinding( descriptorInOut, slot ) )
            {
                DescriptorSetBinding& binding = AddBinding( descriptorInOut,
                                                            ToPerDrawSlot( slot ),
                                                            ShaderStageVisibility::FRAGMENT );
                Set( binding._data, fallback, sampler );
            }
        }
    }

    bool Material::getDescriptorSet( const RenderStagePass& renderStagePass,
                                     const ShaderProgramDescriptor& shaderDescriptor,
                                     DescriptorSet& descriptorOut )
    {
        const U16 fallbackSlots = FallbackTextureSlots( shaderDescriptor );
        LockGuard<SharedMutex> lock( _textureLock );
        return getDescriptorSetLocked( renderStagePass, fallbackSlots, descriptorOut );
    }

    bool Material::refreshResourceBindings( const RenderStagePass& renderStagePass,
                                            const ShaderProgramDescriptor& shaderDescriptor,
                                            ResourceBindingHandle& bindingsInOut )
    {
        // A ready stage caches the mask from its compiled descriptor.
        const ShaderProgramInfo& info = shaderInfo( renderStagePass );

        const U16 fallbackSlots = info._shaderCompStage.load( std::memory_order_acquire ) == ShaderBuildStage::READY
                                    ? info._fallbackTextureSlots.load( std::memory_order_relaxed )
                                    : FallbackTextureSlots( shaderDescriptor );

        const bool hasNormalFallback = ( fallbackSlots & ( 1u << to_base( TextureSlot::NORMALMAP ) ) ) != 0u;

        const size_t fallbackIndex   = hasNormalFallback ? 2u : static_cast<size_t>( fallbackSlots != 0u );
        const size_t passIndex       = renderStagePass._stage == RenderStage::SHADOW ? 0u
                                     : renderStagePass._passType == RenderPassType::PRE_PASS ? 1u
                                     : renderStagePass._stage == RenderStage::DISPLAY ? 2u : 3u;
        const size_t visibilityIndex = properties().texturesInFragmentStageOnly() ? 0u : 1u;

        CachedResourceBindings& cachedBindings = _resourceBindings[passIndex][fallbackIndex][visibilityIndex];
        // The package's own reference keeps its record alive, so the same address always means the same bindings
        if ( bindingsInOut != nullptr &&
             bindingsInOut.get() == cachedBindings._currentRecord.load( std::memory_order_relaxed ) ) [[likely]]
        {
            return true;
        }

        ResourceBindingHandle released;
        ResourceBindingHandle& cached = cachedBindings._bindings;
        {
            SharedLock<SharedMutex> lock( _textureLock );
            if ( cached != nullptr )
            {
                if ( bindingsInOut != cached )
                {
                    released      = MOV( bindingsInOut );
                    bindingsInOut = cached;
                }
                return true;
            }
        }
        LockGuard<SharedMutex> lock( _textureLock );
        if ( cached == nullptr )
        {
            DescriptorSet bindings{};
            if ( !getDescriptorSetLocked( renderStagePass, fallbackSlots, bindings ) )
            {
                released = MOV( bindingsInOut );
                return false;
            }
            fixed_vector<Handle<Texture>, MAX_BINDINGS_PER_DESCRIPTOR_SET> textures;
            const auto usesTexture = [&bindings]( const Handle<Texture> texture )
            {
                return texture != INVALID_HANDLE<Texture> &&
                       std::ranges::any_of( std::span{ bindings._bindings.data(), bindings._bindingCount },
                                            [texture]( const DescriptorSetBinding& binding )
                       {
                           return binding._data._sampledImage._image._srcTexture == Get( texture );
                       } );
            };
            for ( const TextureInfo& texture : _textures )
            {
                if ( usesTexture( texture._ptr ) )
                {
                    textures.push_back( texture._ptr );
                }
            }
            if ( fallbackSlots != 0u && usesTexture( Texture::DefaultTexture2DArray() ) )
            {
                textures.push_back( Texture::DefaultTexture2DArray() );
            }
            cached = CreateResourceBindings( bindings, { textures.data(), textures.size() } );
            cachedBindings._currentRecord.store( cached.get(), std::memory_order_relaxed );
        }
        if ( bindingsInOut != cached )
        {
            released      = MOV( bindingsInOut );
            bindingsInOut = cached;
        }
        return cached != nullptr;
    }

    bool Material::getDescriptorSetLocked( const RenderStagePass& renderStagePass,
                                           const U16 fallbackSlots,
                                           DescriptorSet& descriptorOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        const ShaderStageVisibility texVisibility = properties().texturesInFragmentStageOnly() ? ShaderStageVisibility::FRAGMENT : ShaderStageVisibility::ALL_DRAW;
        const bool isPrePass = renderStagePass._passType == RenderPassType::PRE_PASS;
        const bool isShadowPass = renderStagePass._stage == RenderStage::SHADOW;
        auto& descriptor = isShadowPass
                                ? _descriptorSetShadow
                                : isPrePass
                                      ? _descriptorSetPrePass
                                      : renderStagePass._stage == RenderStage::DISPLAY
                                                                ? _descriptorSetMainPass
                                                                : _descriptorSetSecondaryPass;

        descriptorOut._bindingCount = 0u;
        if ( descriptor._bindingCount == 0u )
        {
            for ( U8 i = 0u; i < to_U8( TextureSlot::COUNT ); ++i )
            {
                if ( usesTextureInShader( static_cast<TextureSlot>(i), isPrePass, isShadowPass ) )
                {
                    DescriptorSetBinding& binding = AddBinding( descriptor, ToPerDrawSlot( i ), texVisibility );
                    Set( binding._data, _textures[i]._ptr, _textures[i]._sampler );
                }
            }
        }
        descriptorOut = descriptor;

        for ( U8 i = 0u; i < descriptorOut._bindingCount; ++i )
        {
            descriptorOut._bindings[i]._shaderStageVisibility = to_U16( texVisibility );
        }

        bool missingSlot = false;
        for ( U8 slot = 0u; slot < to_U8( TextureSlot::COUNT ); ++slot )
        {
            if ( ( fallbackSlots & ( 1u << slot ) ) != 0u && !HasBinding( descriptorOut, slot ) )
            {
                missingSlot = true;
                break;
            }
        }
        if ( missingSlot )
        {
            const Texture* fallback = Get( Texture::DefaultTexture2DArray() );
            if ( fallback == nullptr )
            {
                Console::errorfn( LOCALE_STR( "MATERIAL_DEFAULT_TEXTURE_MISSING" ), resourceName().c_str() );
                return false;
            }
            AddMissingCommonMaterialBindings( descriptorOut,
                                              fallbackSlots,
                                              fallback->getView(),
                                              Texture::DefaultSampler() );
        }
        return true;
    }

    void Material::rebuild()
    {
        recomputeShaders();

        // Alternatively we could just copy the maps directly
        for ( U8 s = 0u; s < to_U8( RenderStage::COUNT ); ++s )
        {
            for ( U8 p = 0u; p < to_U8( RenderPassType::COUNT ); ++p )
            {
                auto& shaders = _shaderInfo[s][p];
                for ( const ShaderProgramInfo& info : shaders )
                {
                    if ( ResourceCache::Inspect( info._shaderRef )._state == ResourceState::RES_LOADED )
                    {
                        Get(info._shaderRef)->recompile();
                    }
                }
            }
        }
        for ( const auto& pass : _debugShaderInfo )
        {
            for ( const ShaderProgramInfo& info : pass )
            {
                if ( ResourceCache::Inspect( info._shaderRef )._state == ResourceState::RES_LOADED )
                {
                    Get(info._shaderRef)->recompile();
                }
            }
        }
    }

    void Material::saveToXML( const XML::Node& node ) const
    {
        node.ensureChild( "version" ).setValue( g_materialXMLVersion );

        properties().saveToXML( node );
        saveRenderStatesToXML( node );
        saveTextureDataToXML( node );
        if ( unique() )
        {
            node.ensureChild( "unique" ).setValue( true );
        }
    }

    bool Material::acceptsXML( const XML::Node& node ) const
    {
        if ( ignoreXMLData() )
        {
            return false;
        }

        const size_t detectedVersion = node.child( "version" ).value<size_t>( 0u );
        if ( detectedVersion != g_materialXMLVersion )
        {
            Console::printfn( LOCALE_STR( "MATERIAL_WRONG_VERSION" ), assetName(), detectedVersion, g_materialXMLVersion );
            return false;
        }
        return true;
    }

    void Material::restoreFromXML( const XML::Node& node )
    {
        if ( !acceptsXML( node ) )
        {
            return;
        }

        loadXMLData( node );
        // Saving omits an inherited mask, so its absence means the mask follows the skinning mode again
        if ( !node.child( "decalLayerMask" ) )
        {
            properties().inheritDecalLayerMask();
        }

        for ( U8 i = 0u; i < to_U8( TextureSlot::COUNT ); ++i )
        {
            const TextureSlot slot = static_cast<TextureSlot>( i );
            const bool isChosen = getTexture( slot ) != INVALID_HANDLE<Texture> && !getTextureInfo( slot )._setByContent;
            if ( isChosen && !node.child( "texture" ).child( TypeUtil::TextureSlotToString( slot ) ) )
            {
                setTexture( slot, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE );
            }
        }
    }

    void Material::loadFromXML( const XML::Node& node )
    {
        if ( acceptsXML( node ) )
        {
            loadXMLData( node );
        }
    }

    void Material::loadXMLData( const XML::Node& node )
    {

        properties().loadFromXML( node );
        loadRenderStatesFromXML( node );
        loadTextureDataFromXML( node );
        unique( node.child( "unique" ).value<bool>( false ) );
    }

    void Material::saveRenderStatesToXML( const XML::Node& node ) const
    {
        for ( const RenderStateEdit& edit : _renderStateEdits )
        {
            const XML::Node editNode = node.ensureChild( "RenderStateEdits" ).appendChild( "Edit" );
            editNode.setAttribute( "stage",   TypeUtil::RenderStageToString( edit._stagePass._stage ) );
            editNode.setAttribute( "pass",    TypeUtil::RenderPassTypeToString( edit._stagePass._passType ) );
            editNode.setAttribute( "variant", to_U8( edit._stagePass._variant ) );
            SaveToXML( edit._block, editNode, edit._fields );
        }
    }

    void Material::loadRenderStatesFromXML( const XML::Node& node )
    {
        _renderStateEdits.clear();
        // Older files hold every state the material had computed instead, under "RenderStates". Those are not edits.
        for ( const XML::Node editNode : node.child( "RenderStateEdits" ).children( "Edit" ) )
        {
            const U8 variant = editNode.attribute<U8>( "variant", to_U8( RenderStagePass::VariantType::COUNT ) );

            RenderStateEdit edit{};
            edit._stagePass._stage    = TypeUtil::StringToRenderStage( string{ editNode.attribute( "stage" ).value_or( "" ) }.c_str() );
            edit._stagePass._passType = TypeUtil::StringToRenderPassType( string{ editNode.attribute( "pass" ).value_or( "" ) }.c_str() );
            edit._stagePass._variant  = static_cast<RenderStagePass::VariantType>( variant );
            edit._fields              = LoadFromXML( editNode, edit._block );
            if ( edit._stagePass._stage != RenderStage::COUNT &&
                 edit._stagePass._passType != RenderPassType::COUNT &&
                 variant < to_U8( RenderStagePass::VariantType::COUNT ) &&
                 edit._fields != 0u )
            {
                _renderStateEdits.push_back( edit );
            }
        }
        clearRenderStates();
        _renderStatesUpdated = true;
    }

    void Material::saveTextureDataToXML( const XML::Node& node ) const
    {
        hashMap<size_t, U32> previousHashValues;

        U32 samplerCount = 0u;
        for ( U8 i = 0u; i < to_U8( TextureSlot::COUNT ); ++i )
        {
            const TextureSlot usage = static_cast<TextureSlot>(i);

            Handle<Texture> tex = getTexture( usage );
            if ( tex == INVALID_HANDLE<Texture> && _textures[i]._setByContent )
            {
                node.ensureChild( "texture" ).ensureChild( TypeUtil::TextureSlotToString( usage ) ).ensureChild( "emptied" ).setValue( true );
            }
            else if ( tex != INVALID_HANDLE<Texture> )
            {
                const Texture* texture = Get(tex);


                const XML::Node textureNode = node.ensureChild( "texture" ).ensureChild( TypeUtil::TextureSlotToString( usage ) );

                textureNode.ensureChild("name").setText(texture->assetName().c_str());
                textureNode.ensureChild("path").setText(texture->assetLocation().fileSystemPath().generic_string()); // Scenes may be opened on another platform
                textureNode.ensureChild("usage").setText(TypeUtil::TextureOperationToString( _textures[to_base( usage )]._operation ));
                textureNode.ensureChild("srgb").setValue(_textures[to_base( usage )]._srgb);

                const SamplerDescriptor sampler = _textures[to_base( usage )]._sampler;
                const size_t samplerHash = GetHash(sampler);

                if ( previousHashValues.find( samplerHash ) == std::cend( previousHashValues ) )
                {
                    samplerCount++;
                    const XML::Node samplerNode = node.ensureChild( "SamplerDescriptors" ).appendChild( "Sampler" );
                    samplerNode.setAttribute( "index", samplerCount );
                    XMLParser::saveToXML( sampler, samplerNode );
                    previousHashValues[samplerHash] = samplerCount;
                }
                textureNode.ensureChild("Sampler").ensureChild("id").setValue(previousHashValues[samplerHash]);
                textureNode.ensureChild("UseForGeometry").setValue(_textures[to_base( usage )]._useInGeometryPasses);

                const TextureInfo& texInfo = _textures[to_base( usage )];
                // Absent values inherit the imported mapping on load. Write defaults when they override that baseline.
                if ( texInfo._uvSet != texInfo._importedUvSet )
                {
                    textureNode.ensureChild( "uvSet" ).setValue( texInfo._uvSet );
                }
                if ( !(texInfo._uvTransform == texInfo._importedUvTransform) )
                {
                    const XML::Node transformNode = textureNode.ensureChild( "uvTransform" );
                    const XML::Node offsetNode = transformNode.ensureChild( "offset" );
                    offsetNode.setAttribute( "u", texInfo._uvTransform._offset.x );
                    offsetNode.setAttribute( "v", texInfo._uvTransform._offset.y );
                    const XML::Node scaleNode = transformNode.ensureChild( "scale" );
                    scaleNode.setAttribute( "u", texInfo._uvTransform._scale.x );
                    scaleNode.setAttribute( "v", texInfo._uvTransform._scale.y );
                    transformNode.ensureChild( "rotationDegrees" ).setValue( RotationDegrees( texInfo._uvTransform ) );
                    transformNode.ensureChild( "space" ).setText( texInfo._uvTransform._space == UVTransformSpace::AssimpBake
                                                                      ? "assimpBake"
                                                                      : "gltf" );
                }
            }
        }
    }

    void Material::loadTextureDataFromXML( const XML::Node& node )
    {
        hashMap<U32, SamplerDescriptor> previousSamplers;
        bool invalidateDescriptors = false;
        // Properties::loadFromXML folded a legacy specular map into roughness
        const bool legacyBlinnPhong = node.child( "shadingMode" ).text() == LegacyMaterial::BLINN_PHONG_NAME;

        for ( U8 i = 0u; i < to_U8( TextureSlot::COUNT ); ++i )
        {
            const TextureSlot usage = static_cast<TextureSlot>(i);
            if ( legacyBlinnPhong && usage == TextureSlot::SPECULAR )
            {
                continue;
            }

            if ( const XML::Node textureNode = node.child( "texture" ).child( TypeUtil::TextureSlotToString( usage ) ); textureNode.child( "emptied" ).value<bool>( false ) )
            {
                setTexture( usage, INVALID_HANDLE<Texture>, {}, TextureOperation::NONE );
                _textures[i]._setByContent = true;
            }
            else if ( textureNode.child( "name" ).valid() )
            {

                const std::string texName{ textureNode.child("name").text() };
                const ResourcePath texPath{ textureNode.child("path").text() };
                // May be a procedural texture
                if ( texPath.empty() )
                {
                    continue;
                }

                if ( !texName.empty() )
                {
                    LockGuard<SharedMutex> w_lock( _textureLock );

                    const bool useInGeometryPasses = textureNode.child("UseForGeometry").value<bool>(_textures[to_base( usage )]._useInGeometryPasses);

                    // Absent values keep what the material has, so an imported transform is not rounded through degrees
                    UVTransform uvTransform = _textures[to_base( usage )]._uvTransform;
                    const XML::Node transformNode = textureNode.child( "uvTransform" );
                    const XML::Node offsetNode = transformNode.child( "offset" );
                    const XML::Node scaleNode = transformNode.child( "scale" );
                    uvTransform._offset.x = offsetNode.attribute<F32>( "u", uvTransform._offset.x );
                    uvTransform._offset.y = offsetNode.attribute<F32>( "v", uvTransform._offset.y );
                    uvTransform._scale.x = scaleNode.attribute<F32>( "u", uvTransform._scale.x );
                    uvTransform._scale.y = scaleNode.attribute<F32>( "v", uvTransform._scale.y );
                    // Degrees do not round-trip every radian value: keep the current rotation when the file holds its own degrees
                    if ( const std::optional<F32> rotationDegrees = transformNode.child( "rotationDegrees" ).tryValue<F32>();
                         rotationDegrees && *rotationDegrees != RotationDegrees( uvTransform ) )
                    {
                        uvTransform._rotation = RotationFromDegrees( *rotationDegrees );
                    }
                    // Absent space keeps the current space so AssimpBake imports stay AssimpBake when only numbers change
                    if ( const std::string_view space = transformNode.child( "space" ).textOr( {} ); !space.empty() )
                    {
                        uvTransform._space = Util::CompareIgnoreCase( space, "assimpBake" ) ? UVTransformSpace::AssimpBake
                                                                                             : UVTransformSpace::GLTF;
                    }
                    setTextureUVMappingLocked( usage, textureNode.child( "uvSet" ).value<U8>( _textures[to_base( usage )]._uvSet ), uvTransform );
                    const U32 index = textureNode.child("Sampler").child("id").value<U32>(0);
                    const auto& it = previousSamplers.find( index );

                    SamplerDescriptor sampler;
                    if ( it != cend( previousSamplers ) )
                    {
                        sampler = it->second;
                    }
                    else
                    {
                        sampler = XMLParser::loadFromXML( FindIndexed( node.child( "SamplerDescriptors" ), "Sampler", index ) );
                        previousSamplers[index] = sampler;
                    }

                    _textures[to_base( usage )]._sampler = sampler;
                    invalidateDescriptors = true;

                    TextureOperation& op = _textures[to_base( usage )]._operation;
                    bool& srgb = _textures[to_base(usage)]._srgb;
                    const bool wasSRGB = srgb;

                    op = TypeUtil::StringToTextureOperation( textureNode.child( "usage" ).textOr( TypeUtil::TextureOperationToString( op ) ) );
                    srgb = !isSurfaceHeight( usage ) && textureNode.child( "srgb" ).value<bool>( srgb );

                    const Handle<Texture> crtTex = _textures[to_base( usage )]._ptr;
                    const TextureDescriptor wanted = textureDescriptor( usage, srgb );
                    // The mips of a texture with transparency are built for one cutoff
                    const auto fitsCutoff = [&wantedOptions = wanted._textureOptions]( const auto& options )
                    {
                        return !options._alphaChannelTransparency || !wantedOptions._alphaChannelTransparency || options._alphaCutoff == wantedOptions._alphaCutoff;
                    };
                    const auto fitsFormat = [&wantedOptions = wanted._textureOptions, usage]( const auto& options )
                    {
                        return usage != TextureSlot::HEIGHTMAP || options._outputFormat == wantedOptions._outputFormat;
                    };
                    // Saved entries load as 2D arrays, so they cannot replace a cube or volume that code has set
                    if ( crtTex != INVALID_HANDLE<Texture> &&
                         ( Get(crtTex)->descriptor()._texType != TextureType::TEXTURE_2D_ARRAY ||
                           ( srgb == wasSRGB &&
                             (Get(crtTex)->assetLocation() / Get(crtTex)->assetName()) == (texPath / texName) &&
                             fitsCutoff( Get(crtTex)->descriptor()._textureOptions ) &&
                             fitsFormat( Get(crtTex)->descriptor()._textureOptions ) ) ) )
                    {
                        if ( useInGeometryPasses != _textures[to_base( usage )]._useInGeometryPasses )
                        {
                            const bool reused = setTextureLocked( usage, GetResourceRef( crtTex ), sampler, op, useInGeometryPasses );
                            DIVIDE_ASSERT( reused );
                        }
                        continue;
                    }

                    ResourceDescriptor<Texture> texture( texName, wanted );
                    texture.assetName( texName.c_str() );
                    texture.assetLocation( texPath );
                    texture.waitForReady( true );

                    if ( !setTextureLocked( usage, texture, sampler, op, useInGeometryPasses ) && crtTex == INVALID_HANDLE<Texture> )
                    {
                        op = TextureOperation::NONE;
                    }
                }
            }
        }

        if ( invalidateDescriptors )
        {
            LockGuard<SharedMutex> w_lock( _textureLock );
            invalidateDescriptorSets();
        }
    }

} //namespace Divide
