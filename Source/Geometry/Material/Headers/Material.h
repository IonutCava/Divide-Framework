/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_MATERIAL_H_
#define DVD_MATERIAL_H_

#include "MaterialEnums.h"

#include "Utility/Headers/XMLParser.h"
#include "Utility/Headers/Colours.h"

#include "Core/Resources/Headers/Resource.h"

#include "Platform/Video/Headers/RenderStagePass.h"
#include "Platform/Video/Headers/RenderStateBlock.h"
#include "Platform/Video/Headers/AttributeDescriptor.h"
#include "Platform/Video/Headers/DescriptorSetsFwd.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Platform/Video/Shaders/Headers/ShaderProgramFwd.h"
#include "Platform/Video/Textures/Headers/SamplerDescriptor.h"

#include "Geometry/Material/Headers/ShaderProgramInfo.h"
#include "Geometry/Material/Headers/MaterialExtensions.h"
#include "Rendering/RenderPass/Headers/NodeBufferedData.h"

namespace Divide {

namespace Attorney {
    class MaterialRenderBin;
    class MaterialTestAccess;
}

class RenderBin;
class RenderingComponent;

struct Configuration;
struct NodeMaterialData;
struct RenderStateBlock;

enum class BlendProperty : U8;
enum class ReflectorType : U8;
enum class RefractorType : U8;

constexpr F32 Specular_Glass = 0.5f;
constexpr F32 Specular_Plastic = 0.5f;
constexpr F32 Specular_Quarts = 0.57f;
constexpr F32 Specular_Ice = 0.224f;
constexpr F32 Specular_Water = 0.255f;
constexpr F32 Specular_Milk = 0.277f;
constexpr F32 Specular_Skin = 0.35f;

enum class TextureSlot : U8 {
    UNIT0 = 0,
    OPACITY,
    NORMALMAP,
    HEIGHTMAP,
    SPECULAR,
    METALNESS,
    ROUGHNESS,
    OCCLUSION,
    EMISSIVE,
    UNIT1,
    COUNT
};
// Material textures bind to the PER_DRAW slot with the same index.
static_assert( to_base( TextureSlot::UNIT0 ) == to_base( PerDrawSlot::TEX_0 ) &&
               to_base( TextureSlot::UNIT1 ) == to_base( PerDrawSlot::TEX_9 ) );
namespace Names {
    static constexpr const char* textureSlot[] = {
        "UNIT0",
        "OPACITY",
        "NORMALMAP",
        "HEIGHTMAP",
        "SPECULAR",
        "METALNESS",
        "ROUGHNESS",
        "OCCLUSION",
        "EMISSIVE",
        "UNIT1",
        "NONE"
    };
};

static_assert(std::size(Names::textureSlot) == to_base(TextureSlot::COUNT) + 1);


namespace TypeUtil {
    [[nodiscard]] const char* MaterialDebugFlagToString(const MaterialDebugFlag unitType) noexcept;
    [[nodiscard]] MaterialDebugFlag StringToMaterialDebugFlag(std::string_view name);

    [[nodiscard]] const char* ShadingModeToString(ShadingMode shadingMode) noexcept;
    [[nodiscard]] ShadingMode StringToShadingMode(std::string_view name);

    [[nodiscard]] const char* SkinningModeToString(SkinningMode skinningMode) noexcept;
    [[nodiscard]] SkinningMode StringToSkinningMode(std::string_view name);

    [[nodiscard]] const char* TextureSlotToString(TextureSlot texUsage) noexcept;
    [[nodiscard]] TextureSlot StringToTextureSlot(std::string_view name);

    [[nodiscard]] const char* TextureOperationToString(TextureOperation textureOp) noexcept;
    [[nodiscard]] TextureOperation StringToTextureOperation(std::string_view operation);

    [[nodiscard]] const char* BumpMethodToString(BumpMethod bumpMethod) noexcept;
    [[nodiscard]] BumpMethod StringToBumpMethod(std::string_view name);

    [[nodiscard]] const char* ReflectorTypeToString(ReflectorType reflectorType) noexcept;
    [[nodiscard]] ReflectorType StringToReflectorType(std::string_view name);

    [[nodiscard]] const char* RefractorTypeToString(RefractorType refractorType) noexcept;
    [[nodiscard]] RefractorType StringToRefractorType(std::string_view name);
};

class Material final : public CachedResource {
    friend class Attorney::MaterialRenderBin;
    friend class Attorney::MaterialTestAccess;

  public:
    using SpecularGlossiness = float2;
    using ComputeShaderCBK = DELEGATE_STD<ShaderProgramDescriptor, Material*, RenderStagePass>;
    using ComputeRenderStateCBK = DELEGATE_STD<void, Material*, RenderStagePass, RenderStateBlock&>;
    using RecomputeShadersCBK = DELEGATE_STD<void>;

    template<typename T> using StatesPerVariant = eastl::array<T, to_base(RenderStagePass::VariantType::COUNT)>;
    template<typename T> using StateVariantsPerPass = eastl::array<StatesPerVariant<T>, to_base(RenderPassType::COUNT)>;
    template<typename T> using StatePassesPerStage = eastl::array<StateVariantsPerPass<T>, to_base(RenderStage::COUNT)>;

    enum class UpdatePriority : U8 {
        Default,
        Medium,
        High,
        COUNT
    };

    struct ShaderData {
        Str<64> _depthShaderVertSource = "baseVertexShaders";
        Str<32> _depthShaderVertVariant = "BasicLightData";
        Str<32> _shadowShaderVertVariant = "BasicData";

        Str<64> _colourShaderVertSource = "baseVertexShaders";
        Str<32> _colourShaderVertVariant = "BasicLightData";

        Str<64> _depthShaderFragSource = "depthPass";
        Str<32> _depthShaderFragVariant = "";

        Str<64> _colourShaderFragSource = "material";
        Str<32> _colourShaderFragVariant = "";

        [[nodiscard]] bool operator==( const ShaderData& ) const = default;
    };

    struct Properties
    {
        friend class Material;
        PROPERTY_R(FColour4, baseColour, DefaultColours::WHITE);

        PROPERTY_RW(FColour3, specular, DefaultColours::BLACK); 
        PROPERTY_RW(FColour3, emissive, DefaultColours::BLACK);
        PROPERTY_RW(FColour3, ambient, DefaultColours::BLACK);
        PROPERTY_RW(SpecularGlossiness, specGloss);
        PROPERTY_RW(F32, metallic, 0.f);
        PROPERTY_RW(F32, roughness, 0.5f);
        PROPERTY_RW(F32, occlusion, 1.0f);
        PROPERTY_RW(F32, parallaxFactor, 0.05f);
        PROPERTY_R( bool, parallaxSelfShadow, false );
        PROPERTY_R( bool, parallaxDepthOffset, false );
        PROPERTY_R( bool, parallaxClipUV, false );
        PROPERTY_R( bool, parallaxCurvature, false );
        /// glTF normalTexture.scale: multiplies the X and Y of the sampled tangent-space normal
        PROPERTY_RW(F32, normalScale, 1.0f);
        /// glTF occlusionTexture.strength: occlusion = 1 + strength * (texture - 1)
        PROPERTY_RW(F32, occlusionStrength, 1.0f);
        /// Alpha below this is cut away by an alpha-tested material (glTF alphaCutoff)
        PROPERTY_R(F32, alphaCutoff, Config::ALPHA_DISCARD_THRESHOLD);
        /// glTF KHR_materials_transmission factor. Above 0 the material blends: the background shows through, tinted by
        /// the base colour, and the diffuse term fades. There is no refraction (Docs/Decisions/0011-gltf-asset-conventions.md)
        PROPERTY_R(F32, transmission, 0.f);

        PROPERTY_R(BumpMethod, bumpMethod, BumpMethod::NONE);

        PROPERTY_R(bool, receivesShadows, true);
        /// Decal layers this material accepts; a decal applies when its definition shares a bit. Skinned materials default to none
        /// because world-space projections slide on animated meshes; an explicit mask overrides that.
        PROPERTY_R(U8, decalLayerMask, Config::Decals::DEFAULT_LAYER_MASK);
        PROPERTY_R(bool, isStatic, false);
        PROPERTY_R(bool, isInstanced, false);
        PROPERTY_R(bool, texturesInFragmentStageOnly, true);
        PROPERTY_R(ReflectorType, reflectorType, ReflectorType::COUNT);
        PROPERTY_R(RefractorType, refractorType, RefractorType::COUNT);
        PROPERTY_R(bool, doubleSided, false);
        PROPERTY_R(SkinningMode, skinningMode, SkinningMode::COUNT);
        PROPERTY_R(ShadingMode, shadingMode, ShadingMode::COUNT);
        PROPERTY_R(TranslucencySource, translucencySource, TranslucencySource::COUNT);
        /// The metalness texture is read as a glTF metallic-roughness map: G = roughness, B = metallic.
        PROPERTY_R(bool, usePackedOMR, false);
        /// Widens roughness where the vertex normal turns quickly across a pixel, so small or distant highlights do not flicker.
        /// Opt-in: it also softens a surface that is meant to be a mirror.
        PROPERTY_R(bool, specularAntiAliasing, false);
        PROPERTY_R(bool, roughReflections, false); ///< PLANAR reflectors only: roughness blurs the image (PlanarReflectionFilter) and normal maps distort it
        /// The vertex colour attribute multiplies the base colour (glTF COLOR_0). Off for geometry whose colour attribute holds other data
        PROPERTY_R(bool, multipliesByVertexColour, false);
        /// glTF KHR_materials_specular and KHR_materials_ior factors, as authored. Stored in the material's extension block
        PROPERTY_R(MaterialExtensions::DielectricSpecular, dielectricSpecular);
        /// The asset names the albedo image as its opacity map too, so the importer reads opacity from the albedo alpha
        /// instead of loading the image twice. Ignoring the diffuse alpha must then keep that opacity.
        PROPERTY_R(bool, albedoAlphaIsOpacity, false);

        /// A colour metalness texture without a separate roughness texture is a packed metallic-roughness map.
        /// The channel count alone cannot tell: the DDS cache stores a single-channel map in a colour block format.
        [[nodiscard]] static constexpr bool UsesPackedMetallicRoughness( const U8 metalnessChannels, const bool hasRoughnessTexture ) noexcept
        {
            return metalnessChannels > 2u && !hasRoughnessTexture;
        }

        struct Overrides {
            friend class Divide::Material;

            PROPERTY_R_IW(bool, ignoreTexDiffuseAlpha, false);
            PROPERTY_R_IW(bool, transparencyEnabled, true);
            PROPERTY_R_IW(bool, useAlphaDiscard, true);
            /// Render transparency as a depth-writing cutout instead of blending it (e.g. foliage)
            PROPERTY_R_IW(bool, alphaTested, false);
            /// The model did not state an alpha mode: alphaTested follows the alpha the textures hold
            PROPERTY_R_IW(bool, alphaModeFromContent, false);
        };

        PROPERTY_RW(Overrides, overrides);

        PROPERTY_R_IW(bool, cullUpdated, false);
        PROPERTY_R_IW(bool, transparencyUpdated, false);
        PROPERTY_R_IW(bool, needsNewShader, true);
        PROPERTY_R_IW(bool, extensionsUpdated, false);

    public:
        void texturesInFragmentStageOnly(bool state) noexcept;
        void shadingMode(ShadingMode mode) noexcept;
        void skinningMode(SkinningMode mode) noexcept;
        void doubleSided(bool state) noexcept;
        void receivesShadows(bool state) noexcept;
        void decalLayerMask(U8 mask) noexcept;
        /// Drop an authored decal mask so the mask follows the skinning mode again
        void inheritDecalLayerMask() noexcept;
        [[nodiscard]] bool decalLayerMaskAuthored() const noexcept { return _decalLayerMaskSet; }
        void reflectorType(ReflectorType state) noexcept;
        void refractorType(RefractorType state) noexcept;
        void isStatic(bool state) noexcept;
        void isInstanced(bool state) noexcept;
        void ignoreTexDiffuseAlpha(bool state) noexcept;
        void bumpMethod(BumpMethod newBumpMethod) noexcept;
        void toggleTransparency(bool state) noexcept;
        void useAlphaDiscard(bool state) noexcept;
        void alphaTested(bool state) noexcept;
        void alphaModeFromContent(bool state) noexcept;
        void parallaxSelfShadow( bool state ) noexcept;
        void parallaxDepthOffset( bool state ) noexcept;
        void parallaxClipUV( bool state ) noexcept;
        void parallaxCurvature( bool state ) noexcept;
        void specularAntiAliasing(bool state) noexcept;
        void roughReflections(bool state) noexcept;
        void multipliesByVertexColour(bool state) noexcept;
        void dielectricSpecular(const MaterialExtensions::DielectricSpecular& value) noexcept;
        void albedoAlphaIsOpacity(bool state) noexcept;
        void baseColour(const FColour4& colour) noexcept;
        void alphaCutoff( F32 cutoff ) noexcept;
        void transmission(F32 factor) noexcept;

    protected:
        void saveToXML( const XML::Node& node ) const;
        void loadFromXML( const XML::Node& node );

    private:
        /// The alpha mode derived from texture content; unlike alphaTested() it keeps alphaModeFromContent on
        void contentAlphaTested(bool state) noexcept;

        /// Once set explicitly, the decal mask no longer follows the skinning mode
        bool _decalLayerMaskSet{ false };
    };

    struct TextureInfo 
    {
        Handle<Texture> _ptr{ INVALID_HANDLE<Texture> };
        SamplerDescriptor _sampler{};
        UVTransform _uvTransform{};
        /// Mapping the material held after import; scene XML writes defaults only when they override this
        UVTransform _importedUvTransform{};
        const char* _label{ nullptr }; ///< What the texture holds when it is not the slot's usual map
        U32 _revision{ 0u }; ///< Goes up with every new texture, and when it is removed
        TextureOperation _operation{ TextureOperation::NONE };
        U8 _uvSet{0u}; ///< The UV set the texture samples: 0 or 1
        U8 _importedUvSet{0u};
        bool _srgb{false};
        bool _useInGeometryPasses{false}; ///< Setting this to false will fallback to auto-usage selection (e.g. opacity tex will be used for alpha testing in shadow passes)
        bool _setByContent{false}; ///< The model or the scene's code sets a texture on every load, so an empty slot is saved as emptied
    };

    /// UV sets a texture can sample (TEXCOORD and TEXCOORD1)
    static constexpr U8 MAX_UV_SETS = 2u;

   public:
    explicit Material( const ResourceDescriptor<Material>& descriptor );

    enum class DebugViewStatus : U8
    {
        PENDING,
        FAILED
    };
    using DebugViewObserver = void (*)( DebugViewStatus ) noexcept;
    static void OnStartup( MaterialDebugFlag flag, DebugViewObserver observer ) noexcept; ///< Draws wait for the view if there is an observer
    static void OnShutdown();
    static void RecomputeShaders();
    /// True when only the display colour pass marches relief, because no screen-space pass reads the pre-pass normals.
    /// A new reader of those normals must be added to PostFX::ReadsSceneNormals.
    [[nodiscard]] static bool ShadesReliefForward( const Configuration& config ) noexcept;
    /// Display colour passes draw with the dedicated debug programs while a view that the material shaders draw is selected
    static void SelectDebugView(MaterialDebugFlag flag) noexcept;
    /// True for the views that the material shaders draw. The others are drawn by post-processing.
    [[nodiscard]] static bool DrawnByMaterialShaders(MaterialDebugFlag flag) noexcept;
    /// False for the views that need the whole picture
    [[nodiscard]] static bool ShownOnOneMaterial(MaterialDebugFlag flag) noexcept;
    static void ClearDebugViews() noexcept;
    /// True if a material got a view of its own since the last ClearDebugViews()
    [[nodiscard]] static bool HasDebugViews() noexcept;
    /// Shows a view on this material alone, COUNT for none. A scene-wide view wins. Neither saved nor cloned.
    void debugView(MaterialDebugFlag flag) noexcept;
    [[nodiscard]] MaterialDebugFlag debugView() const noexcept;
    [[nodiscard]] U64 coverageRevision() const noexcept { return _coverageRevision.load(std::memory_order_relaxed); }
    static bool Clone(Handle<Material> src, Handle<Material>& dst, std::string_view nameSuffix, bool allowXMLOverrides = false);

    [[nodiscard]] bool load(PlatformContext& context) override;
    [[nodiscard]] bool unload() override;
    /// Returns a bit mask composed of UpdateResult flags
    [[nodiscard]] U32 update(U64 deltaTimeUS);

    void rebuild();
    /// Drop the computed states so that they follow the material's current properties. Fields set by hand stay.
    void clearRenderStates();
    void updateCullState();

    void setPipelineLayout(PrimitiveTopology topology, const AttributeMap& shaderAttributes);

    bool setSampler(TextureSlot textureUsageSlot,
                    SamplerDescriptor sampler);

    /// For models and code, which do the same on every load. A valid handle transfers one resource reference to the material.
    bool setTexture(TextureSlot textureUsageSlot,
                    Handle<Texture> texture,
                    SamplerDescriptor sampler,
                    TextureOperation op,
                    bool useInGeometryPasses = false);

    bool setTexture( TextureSlot textureUsageSlot,
                     const ResourceDescriptor<Texture>& texture,
                     SamplerDescriptor sampler,
                     TextureOperation op,
                     bool useInGeometryPasses = false );
    /// For edits, which the scene file has to keep. A valid handle transfers one resource reference to the material.
    bool overrideTexture( TextureSlot textureUsageSlot,
                          Handle<Texture> texture,
                          SamplerDescriptor sampler,
                          TextureOperation op,
                          bool useInGeometryPasses = false );
    void setTextureOperation(TextureSlot textureUsageSlot, TextureOperation op);
    /// Names what the bound texture holds when its owner puts something other than the slot's usual map there, such
    /// as a mask in a slot its shaders never read. The editor shows it in place of the slot's name. label must come from
    /// the language file or have static storage duration. Binding another texture to the slot clears it.
    void setTextureLabel(TextureSlot textureUsageSlot, const char* label);
    /// The UV set a texture samples and its UV transform. A set the mesh lacks falls back to the first one in the shader.
    void setTextureUVMapping(TextureSlot textureUsageSlot, U8 uvSet, const UVTransform& transform);
    /// Records the current UV mappings as the import baseline used when deciding which defaults to write to XML
    void captureImportedUVMappings();

    [[nodiscard]] bool isSurfaceHeight( TextureSlot textureUsageSlot ) const noexcept;
    [[nodiscard]] TextureDescriptor textureDescriptor( TextureSlot textureUsageSlot, bool srgb ) const;

    /// Shared by every material: the renderer uploads it once per frame (RenderPassExecutor)
    [[nodiscard]] static MaterialExtensionPool& ExtensionPool() noexcept;

    void lockInstancesForRead() const noexcept;
    void unlockInstancesForRead() const noexcept;
    void lockInstancesForWrite() const noexcept;
    void unlockInstancesForWrite() const noexcept;

    [[nodiscard]] const vector<Handle<Material>>& getInstancesLocked() const noexcept;
    [[nodiscard]] const vector<Handle<Material>>& getInstances() const;

    /// Add the specified renderStateBlock to specific RenderStagePass parameters. Use "COUNT" and/or "g_AllVariantsID" for global options
    /// e.g. a RenderPassType::COUNT will use the block in the specified stage+variant combo but for all of the passes
    /// Only the fields that differ from the computed state are kept and saved. The material goes on computing the others.
    void setRenderStateBlock(const RenderStateBlock& renderStateBlock, RenderStage stage, RenderPassType pass, RenderStagePass::VariantType variant = RenderStagePass::VariantType::COUNT);
    /// For undo and redo: a field that does not count as set by hand gets its computed value instead of the one in source
    void restoreRenderStateField( const RenderStagePass& renderStagePass, const RenderStateBlock& source, U32 field, bool setByHand );
    /// Mask of the fields that were set by hand, see ChangedFields
    [[nodiscard]] U32 editedRenderStateFields( const RenderStagePass& renderStagePass ) const noexcept;
    void applyRenderStateEdits( const RenderStagePass& renderStagePass, RenderStateBlock& blockInOut ) const noexcept;

    void getData(U32 bestProbeID, NodeMaterialData& dataOut);

    [[nodiscard]] FColour4 getBaseColour(bool& hasTextureOverride, Handle<Texture>& textureOut) const noexcept;
    [[nodiscard]] FColour3 getEmissive(bool& hasTextureOverride, Handle<Texture>& textureOut) const noexcept;
    [[nodiscard]] FColour3 getAmbient(bool& hasTextureOverride, Handle<Texture>& textureOut) const noexcept;
    [[nodiscard]] FColour3 getSpecular(bool& hasTextureOverride, Handle<Texture>& textureOut) const noexcept;
    [[nodiscard]] F32 getMetallic(bool& hasTextureOverride, Handle<Texture>& textureOut) const noexcept;
    [[nodiscard]] F32 getRoughness(bool& hasTextureOverride, Handle<Texture>& textureOut) const noexcept;
    [[nodiscard]] F32 getOcclusion(bool& hasTextureOverride, Handle<Texture>& textureOut) const noexcept;
    /// True when the shaders ignore the material factor for this slot because its bound texture replaces it.
    /// A factor the shaders combine with the texture (or use as a fallback) stays live and editable.
    [[nodiscard]] bool textureReplacesFactor(TextureSlot slot) const noexcept;
    [[nodiscard]] const TextureInfo& getTextureInfo(TextureSlot usage) const;
    [[nodiscard]] const RenderStateBlock& getOrCreateRenderStateBlock(RenderStagePass renderStagePass);
    [[nodiscard]] RenderStateBlock pipelineRenderState( RenderStagePass renderStagePass );
    [[nodiscard]] Handle<Texture> getTexture(TextureSlot textureUsage) const;
    [[nodiscard]] bool getDescriptorSet(const RenderStagePass& renderStagePass,
                                        const ShaderProgramDescriptor& shaderDescriptor,
                                        DescriptorSet& descriptorOut);
    [[nodiscard]] bool refreshResourceBindings( const RenderStagePass& renderStagePass,
                                                const ShaderProgramDescriptor& shaderDescriptor,
                                                ResourceBindingHandle& bindingsInOut );
    [[nodiscard]] Handle<ShaderProgram> getProgramHandle(RenderStagePass renderStagePass) const;
    /// The program a draw in this pass should bind, or an invalid handle while none is ready. Never logs.
    [[nodiscard]] Handle<ShaderProgram> drawProgramHandle(RenderStagePass renderStagePass) const noexcept;
    [[nodiscard]] Handle<ShaderProgram> computeAndGetProgramHandle(RenderStagePass renderStagePass);
    [[nodiscard]] bool hasTransparency() const noexcept;
    /// Transparent and flagged as alpha tested: drawn as a cutout outside the opaque pre-pass
    [[nodiscard]] bool isAlphaTested() const noexcept;
    /// Alpha tested and drawn depth first in this stage, so its colour pass neither cuts out nor writes depth
    [[nodiscard]] bool hasAlphaTestedDepthPass(RenderStage stage) const noexcept;
    /// Alpha-tested materials use alpha-to-coverage when the stage pass renders into a multisampled target
    [[nodiscard]] bool usesAlphaToCoverage(RenderStagePass renderStagePass) const noexcept;
    [[nodiscard]] bool isReflective() const noexcept;
    [[nodiscard]] bool isRefractive() const noexcept;
    [[nodiscard]] bool canDraw(RenderStagePass renderStagePass, bool& shaderJustFinishedLoading);
    [[nodiscard]] bool shaderPending(RenderStagePass renderStagePass) const;
    /// False until the pass first tries to draw the material
    [[nodiscard]] bool shaderRequested( RenderStagePass renderStagePass ) const;
    /// True until update() has dealt with the latest change
    [[nodiscard]] bool updatePending() const noexcept;
    [[nodiscard]] const ModuleDefines& shaderDefines(ShaderType type) const;

    // type == ShaderType::Count = add to all stages
    void addShaderDefine(ShaderType type, const string& define, bool addPrefix = true);
    void addShaderDefine(const string& define, bool addPrefix = true);
    /// Adds or removes an extra define (ShaderType::COUNT = all stages). Requests new shaders only if the set changed.
    bool setShaderDefine(ShaderType type, const string& define, bool enabled, bool addPrefix = true);
    void saveToXML( const XML::Node& node ) const;
    /// Applies the node as a patch: absent elements keep their current values
    void loadFromXML( const XML::Node& node );
    /// Restores a saved state: unlike loadFromXML, it also takes away a decal mask and textures that were only chosen since.
    /// Textures that the model or the scene's code sets stay, because an older file doesn't know them
    void restoreFromXML( const XML::Node& node );
    void computeShaderCBK( ComputeShaderCBK callback );
    /// False with own shaders and with other shader sources, such as those of a terrain's trees
    [[nodiscard]] bool usesStandardShaders() const noexcept;

    PROPERTY_RW(Properties, properties);
    PROPERTY_RW(ShaderData, baseShaderData);
    [[nodiscard]] bool writesReliefDepth( RenderStage stage ) const noexcept;
    PROPERTY_R(ComputeShaderCBK, computeShaderCBK);
    /// Skies, terrains and others choose their shaders themselves, and those may read the images in their own way
    PROPERTY_R(bool, hasOwnShaders, false);
    PROPERTY_RW(ComputeRenderStateCBK, computeRenderStateCBK);
    PROPERTY_RW(RecomputeShadersCBK, recomputeShadersCBK);
    /// False for materials whose shaders do not include the material debug views, so no debug programs are built for them
    PROPERTY_RW(bool, debugViewPrograms, true);
    PROPERTY_R_IW(Handle<Material>, baseMaterial, INVALID_HANDLE<Material>);
    PROPERTY_RW(UpdatePriority, updatePriorirty, UpdatePriority::Default);
    PROPERTY_R_IW(DescriptorSet, descriptorSetSecondaryPass);
    PROPERTY_R_IW(DescriptorSet, descriptorSetMainPass);
    PROPERTY_R_IW(DescriptorSet, descriptorSetPrePass);
    PROPERTY_R_IW(DescriptorSet, descriptorSetShadow);
    PROPERTY_RW(bool, ignoreXMLData, false);
    PROPERTY_RW(bool, unique, false); ///< The editor's "Apply to all" on another material leaves it alone
    PROPERTY_RW(bool, ignoreShaderCache, false); ///< Useful for debugging
    PROPERTY_R_IW(AttributeMap, shaderAttributes);
    PROPERTY_R_IW(PrimitiveTopology, topology, PrimitiveTopology::COUNT);
   private:
    struct TransparencyInputs
    {
        F32 _baseAlpha{ 1.f };
        TextureOperation _albedoOperation{ TextureOperation::NONE };
        TextureOperation _opacityOperation{ TextureOperation::NONE };
        bool _enabled{ true };
        bool _ignoreAlbedoAlpha{ false };
        bool _albedoAlphaIsOpacity{ false };
        bool _hasAlbedo{ false };
        bool _albedoHasTransparency{ false };
        bool _albedoHasTranslucency{ false };
        bool _hasOpacity{ false };
        bool _opacityUsesAlpha{ false };
        bool _opacityHasTranslucency{ false };
        bool _hasTransmission{ false };
        /// An explicit cutout or blend mode fed vertex colours: vertex alpha alone can cut or blend the surface
        bool _vertexAlpha{ false };
        /// An explicit cutout mode: any base alpha below one reaches the alpha test and its cutoff
        bool _explicitCutout{ false };
    };

    void getSortKeys(RenderStagePass renderStagePass, I64& shaderKey, I64& textureKey, bool& transparencyFlag) const;
    void addShaderDefineInternal(ShaderType type, const string& define, bool addPrefix);

    [[nodiscard]] static TranslucencySource SelectTranslucencySource(const TransparencyInputs& inputs) noexcept;
    /// For a material whose model states no alpha mode: a texture alpha that is only opaque, cut away or an antialiased
    /// edge between the two is a cutout. A uniform colour alpha, a partly transparent texture or an opacity map read from
    /// its red channel (which the alpha scan does not see) blends.
    [[nodiscard]] static bool AlphaTestedFromContent(TranslucencySource source, const TransparencyInputs& inputs) noexcept;
    void updateTransparency();
    void invalidateDescriptorSets() noexcept;
    void setTextureOperationLocked( TextureSlot slot, TextureOperation operation );
    void setTextureUVMappingLocked( TextureSlot slot, U8 uvSet, const UVTransform& transform );
    /// Rebuilds the material's extension block after a texture, UV set or transform changed
    void updateExtensionBlock();
    [[nodiscard]] bool usesTextureTransforms() const noexcept;
    [[nodiscard]] bool usesSecondUVSet() const noexcept;
    [[nodiscard]] bool getDescriptorSetLocked( const RenderStagePass& renderStagePass,
                                               U16 fallbackSlots,
                                               DescriptorSet& descriptorOut );

    void recomputeShaders();
    /// True until update() requests shaders for the latest change or global rebuild
    [[nodiscard]] bool shadersOutdated() const noexcept;

    void setShaderProgramInternal(RenderStagePass stagePass, bool debugProgram);
    void reportShaderFailure(ShaderProgramInfo& info, RenderStagePass stagePass, ResourceState state);
    [[nodiscard]] bool prepareShader(RenderStagePass stagePass, bool& shaderJustFinishedLoading, bool consumeNotification);
    [[nodiscard]] bool prepareDebugShader(RenderStagePass stagePass, bool& shaderJustFinishedLoading);
    [[nodiscard]] bool advanceShaderBuildLocked(ShaderProgramInfo& info, RenderStagePass stagePass, bool debugProgram);
    /// True when the pass draws with the debug program while a material debug view is selected
    [[nodiscard]] bool usesDebugProgram(RenderStagePass stagePass) const noexcept;
    [[nodiscard]] MaterialDebugFlag shaderDebugView() const noexcept; ///< The view to draw with a debug program, COUNT for none
    /// True while a smoke run that requires a view must not capture: the pass will draw with a debug program that is not built yet
    [[nodiscard]] bool requiredViewPending(RenderStagePass stagePass) const;

    void computeAndAppendShaderDefines( ShaderProgramDescriptor& shaderDescriptor, RenderStagePass renderStagePass) const;
    void appendTextureShaderDefines(ShaderProgramDescriptor& shaderDescriptor, bool isPrePass, bool isShadowPass) const;
    [[nodiscard]] static bool UsesStandardMaterialStages(const ShaderProgramDescriptor& shaderDescriptor) noexcept;
    [[nodiscard]] static bool HasCommonMaterialInputs(const ShaderProgramDescriptor& shaderDescriptor) noexcept;
    /// A vertex stage can opt into standard material inputs with a shared normal map slot.
    [[nodiscard]] static bool SharesNormalMapSlot( const ShaderProgramDescriptor& shaderDescriptor ) noexcept;
    /// Mask of the texture slots, by TextureSlot bit, that the program declares and the material may leave empty
    [[nodiscard]] static U16 FallbackTextureSlots( const ShaderProgramDescriptor& shaderDescriptor ) noexcept;
    /// True when the stage pass draws alpha-tested geometry into a multisampled target
    [[nodiscard]] static bool AlphaToCoverageTarget(RenderStagePass renderStagePass, bool depthFirst, const Configuration& config) noexcept;
    /// True when the stage pass computes roughness from the material: the display pre-pass fills the G-buffer with it,
    /// and every colour pass shades from it except the opaque display pass, which reads the G-buffer back
    [[nodiscard]] static bool ComputesRoughness(RenderStagePass renderStagePass, bool alphaTested) noexcept;
    static void AddMissingCommonMaterialBindings( DescriptorSet& descriptorInOut,
                                                  U16 fallbackSlots,
                                                  const ImageView& fallback,
                                                  SamplerDescriptor sampler );

    [[nodiscard]] ShaderProgramInfo& shaderInfo(RenderStagePass renderStagePass);

    [[nodiscard]] const ShaderProgramInfo& shaderInfo(RenderStagePass renderStagePass) const;

    [[nodiscard]] ShaderProgramInfo& debugShaderInfo(RenderStagePass renderStagePass);

    [[nodiscard]] const ShaderProgramInfo& debugShaderInfo(RenderStagePass renderStagePass) const;

    [[nodiscard]] RenderStateBlock computeRenderState( RenderStagePass renderStagePass );

    [[nodiscard]] bool acceptsXML( const XML::Node& node ) const;
    void loadXMLData( const XML::Node& node );
    /// The colour pass of a depth-first cutout needs the exact depth of its depth pass, whatever states were saved or edited.
    /// So the depth pass takes its whole state from the colour pass, apart from the depth comparison and the depth and stencil writes.
    void matchAlphaTestedDepthPass( RenderStagePass renderStagePass, RenderStateBlock& blockInOut );
    void saveRenderStatesToXML( const XML::Node& node ) const;
    void loadRenderStatesFromXML( const XML::Node& node );

    void saveTextureDataToXML( const XML::Node& node ) const;
    void loadTextureDataFromXML( const XML::Node& node );

    bool setTextureLocked(TextureSlot textureUsageSlot,
                          Handle<Texture> texture,
                          SamplerDescriptor sampler,
                          TextureOperation op,
                          bool useInGeometryPasses);

    bool setTextureLocked(TextureSlot textureUsageSlot,
                          const ResourceDescriptor<Texture>& texture,
                          SamplerDescriptor sampler,
                          TextureOperation op,
                          bool useInGeometryPasses);

    [[nodiscard]] bool usesTextureInShader(TextureSlot slot, bool isPrePass, bool isShadowPass) const noexcept;

   private:
    GFXDevice* _context        = nullptr;
    bool       _lateRelief     = false;
    bool       _reliefEligible = false;

    struct RenderStateBlockEntry
    {
        RenderStateBlock _block{};
        bool _isSet{false};
    };

    struct RenderStateEdit
    {
        RenderStateBlock _block{};
        U32 _fields{ 0u }; ///< The fields of _block that were set by hand, see ChangedFields
        RenderStagePass _stagePass{};
    };

    struct CachedResourceBindings
    {
        /// Needs the texture lock
        ResourceBindingHandle _bindings{};
        /// The record that _bindings refers to. A package that holds this one is up to date, which it can check without the lock.
        std::atomic<const ResourceBindingSet*> _currentRecord{ nullptr };
    };

    StatePassesPerStage<ShaderProgramInfo> _shaderInfo{};
    /// Display colour programs with the material debug views compiled in, built the first time a view needs them
    StateVariantsPerPass<ShaderProgramInfo> _debugShaderInfo{};
    StateVariantsPerPass<std::atomic<MaterialDebugFlag>> _debugViews{}; ///< The view each _debugShaderInfo slot is built for
    struct CachedDebugView
    {
        const ShaderProgramInfo* _slot    = nullptr;
        MaterialDebugFlag        _view    = MaterialDebugFlag::COUNT;
        ShaderProgramInfo        _program{};
    };
    vector<CachedDebugView> _inactiveDebugViews;
    /// Serialises cold shader-build transitions only; READY/FAILED are read lock-free via ShaderProgramInfo::_shaderCompStage
    Mutex _shaderBuildLock;
    StatePassesPerStage<RenderStateBlockEntry> _defaultRenderStates{};

    std::array<ModuleDefines, to_base(ShaderType::COUNT)> _extraShaderDefines{};
    mutable SharedMutex _textureLock{};

    mutable SharedMutex _instanceLock;
    vector<Handle<Material>> _instances{};
    vector<RenderStateEdit> _renderStateEdits{};

    std::array<TextureInfo, to_base(TextureSlot::COUNT)> _textures;
    /// [pass][fallback slots: none, albedo and opacity, plus normal map][texture visibility]
    std::array<std::array<std::array<CachedResourceBindings, 2u>, 3u>, 4u> _resourceBindings{};

    size_t _shaderAttributesHash{ 0u };
    std::atomic<U64> _coverageRevision{1u};
    /// GUID of the albedo texture, or I64_LOWEST without one. Render bins sort by it and read it without the texture lock.
    std::atomic<I64> _albedoSortKey{ I64_LOWEST };
    /// Offset of the material's block in ExtensionPool(), 0 when it has none
    std::atomic<U32> _extensionOffset{ 0u };
    /// Value of s_shaderEpoch that this material's shaders were requested for
    U32 _shaderEpoch{ s_shaderEpoch.load( std::memory_order_relaxed ) };
    U32 _debugViewEpoch{ 0u }; ///< Value of s_debugViewEpoch when _debugView was set
    MaterialDebugFlag _debugView{ MaterialDebugFlag::COUNT };
    std::atomic_bool _extensionsDirty{ false };
    bool _renderStatesUpdated{ false };

    /// Counts global shader rebuilds. A material that is behind neither draws nor counts as up to date until it recomputes its shaders.
    static std::atomic<U32> s_shaderEpoch;
    static std::atomic<MaterialDebugFlag> s_debugView; ///< The scene-wide view, COUNT for none
    static DebugViewObserver s_debugViewObserver;
    static std::atomic_bool s_hasDebugViews;
    static std::atomic<U32> s_debugViewEpoch; ///< Counts ClearDebugViews() calls
    static MaterialExtensionPool s_extensionPool;
};

TYPEDEF_SMART_POINTERS_FOR_TYPE(Material);

namespace Attorney {
class MaterialRenderBin {
    static void getSortKeys(Material* material, const RenderStagePass renderStagePass, I64& shaderKey, I64& textureKey, bool& hasTransparency) {
        material->getSortKeys(renderStagePass, shaderKey, textureKey, hasTransparency);
    }

    friend class Divide::RenderBin;
};
} //namespace Attorney

};  // namespace Divide

#endif //DVD_MATERIAL_H_

#include "Material.inl"
