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
#ifndef DVD_CORE_CONFIGURATION_H_
#define DVD_CORE_CONFIGURATION_H_

#include "Utility/Headers/XMLParser.h"

namespace Divide
{

struct EngineCommandLineFlags;

struct Configuration final : XML::IXMLSerializable {
    struct Debug
    {
        /// Mid-frame allocation tracking and its logs. Off unless enabled here or by a smoke run that requests it. Ignored in Release.
        bool enableAllocationTracking = false;
        struct Renderer
        {
            bool enableRenderAPIDebugging = false;
            bool enableRenderAPIBestPractices = false;
            bool enableRenderAPISyncValidation = false;
            bool enableSynchronousRenderAPIDebugging = false;
            bool enableRenderAPIDebugGrouping = false;
            bool enableVMADebugLogging = false;
            bool assertOnRenderAPIError = false;
            bool useSPIRVForOpenGL = true;
        } renderer = {};
        struct Cache
        {
            bool enabled = true;
            bool geometry = true;
            bool vegetation = true;
            bool shaders = true;
            bool textureDDS = true;
        } cache = {};
        struct RenderFilter
        {
            bool primitives = true;
            bool meshes = true;
            bool terrain = true;
            bool vegetation = true;
            bool water = true;
            bool sky = true;
            bool particles = true;
            bool decals = true;
            bool treeInstances = true;
            bool grassInstances = true;
        } renderFilter = {};
    } debug = {};
    
    string language = "enGB";
    string serverAddress = "127.0.0.1";
    /// Let other machines join the server this one hosts, on every network interface. Off, only programs on this machine can connect
    bool allowRemoteConnections = false;
    string startupProject = "Default";
    struct Runtime
    {
        string title = "DIVIDE Framework";
        /// Device UUID of the GPU to render on; empty = automatic.
        string preferredGPU;
        /// Name of that GPU, used when the UUID no longer matches (e.g. after moving the card to another slot)
        string preferredGPUName;
        bool enableEditor = true;
        U8 targetDisplay = 0;
        U8 targetRenderingAPI = 0;
        I16 maxWorkerThreads = -1;
        I16 assetLoaderThreads = 0;
        U8   windowedMode = 0;
        bool windowResizable = false;
        bool maximizeOnStart = true;
        bool windowTitleBar = false;
        bool enableVSync = true;
        bool adaptiveSync = false;
        bool usePipelineCache = true;
        bool useOpenGLProgramBinaries = false;
        I16  frameRateLimit = -1;
        vec2<U16> splashScreenSize = { 400, 300 };
        vec2<U16> windowSize = { 1280, 720 };
        vec2<U16> resolution = { 1024, 768 };
        F32 simSpeed = 1.f;
        F32 cameraViewDistance = 1000.0f;
        U8  horizontalFOV = 90u;
        /// How two local players share the screen: 0 = top and bottom, 1 = side by side (SplitScreenLayout)
        U8  splitScreenLayout = 0u;
    } runtime = {};

    /// Backend-global physics capacities: one shared world serves every scene, so these are never scene settings
    struct Physics
    {
        U32 maxBodies = Config::Physics::DEFAULT_CAPACITY;
        U32 maxBodyPairs = Config::Physics::DEFAULT_CAPACITY;
        U32 maxContactConstraints = Config::Physics::DEFAULT_CAPACITY;
    } physics = {};

    struct Audio
    {
        bool enableMusic = true;
    } audio = {};

    struct GUI
    {
        struct CEGUI
        {
            bool enabled = true;
        } cegui = {};
        string consoleLayoutFile = "console.layout";
    } gui;

    struct ShadowSettings
    {
        U32 shadowMapResolution = 512u;
        U8 MSAASamples = 0u;
        U8 maxAnisotropicFilteringLevel = 0u;
        bool enableBlurring = false;
        bool enabled = true;
    };

    struct Terrain
    {
        U8 detailLevel = 0;
        U8 textureQuality = 0;
        bool heightBlend = true;
        bool wireframe = false;
        bool showNormals = false;
        bool showLoDs = false;
        bool showTessLevels = false;
        bool showBlendMap = false;
    } terrain;

    struct SSAOSettings
    {
        F32  Radius = 0.5f;
        F32  Bias = 0.05f;
        F32  Power = 2.0f;
        U8   KernelSampleCount = 0u;
        bool Blur = true;
        F32  BlurThreshold = 0.05f;
        F32  BlurSharpness = 40.0f;
        I32  BlurKernelSize = 3;
        F32  MaxRange = 1.f;
        F32  FadeDistance = 0.99f;
    };

    struct Rendering
    {
        U8 MSAASamples = 0u;
        U8 maxAnisotropicFilteringLevel = 16;
        U16 reflectionProbeResolution = 256; ///< Face size of probe and cube reflector captures, rounded up to a power of two
        U16 reflectionPlaneResolution = 1024; ///< Short side of planar targets. See GFXDevice::PlanarTargetResolution
        /// The most video memory that vertices skinned ahead of the draws may use. Zero skins everything in the vertex shader.
        U16 maxSkinnedVertexPoolMB = 128u;
        struct Reflection
        {
            // Viewer-relative distance caps (world units) for vegetation in planar reflection/refraction passes. 0 = use scene distance.
            F32 treeVisibilityDistance = 90.f;
            F32 grassVisibilityDistance = 30.f;
            bool includeGrass = true;
            bool includeTrees = true;
            bool includeDynamicObjects = false;
        } reflection = {};
        I32 numLightsPerCluster = -1;
        struct Decals
        {
            U16 visibleCap = 1024u;
            U8 decalsPerCluster = 32u;
            bool enabled = true;
        } decals = {};
        struct Parallax
        {
            U8   quality    = 0u; // Off, Low, High
            bool selfShadow = false;
        } parallax = {};
        bool enableFog = true;
        F32 fogDensity = 0.008f;
        F32 fogScatter = 0.06f;
        FColour3 fogColour = { 0.2f, 0.27f, 0.35f };
        vec4<U16> lodThresholds = { 25u, 45u, 85u, 165u };
        struct PostFX
        {
            struct PostAA
            {
                string type = "FXAA";
                U8 qualityLevel = 2;
            } postAA;
            struct ToneMap
            {
                bool adaptive = true;
                F32 manualExposureFactor = 1.f;
                /// The light meter's range, in log2 luminance. The minimum also limits how far adaptive exposure can brighten a dark scene.
                F32 minLogLuminance = -5.f;
                F32 maxLogLuminance = 3.f;
                F32 tau = 1.1f;
                string mappingFunction = "ACES_PER_CHANNEL";
                struct Grading
                {
                    FColour3 lift = { 0.f, 0.f, 0.f };
                    FColour3 gamma = { 1.3f, 1.3f, 1.3f };
                    FColour3 gain = { 1.f, 1.f, 1.f };
                    F32 temperature = 0.f;
                    F32 tint = 0.f;
                    F32 exposureOffset = 0.3f;
                    F32 contrast = 0.92f;
                    F32 saturation = 1.1f;
                    F32 vibrance = 0.f;
                } grading;
            } toneMap;
            struct DOF
            {
                bool enabled = false;
                float2 focalPoint = { 0.5f };
                F32 focalDepth = 10.0f;
                F32 focalLength = 12.0f;
                string fStop = "f/1.4";
                string blurType = "STANDARD";
                F32 ndofstart = 1.0f;
                F32 ndofdist = 2.0f;
                F32 fdofstart = 1.0f;
                F32 fdofdist = 3.0f;
                F32 vignout = 1.3f;
                F32 vignin = 0.0f;
                F32 highlights = 0.5f;
                F32 discRim = 0.f;
                F32 catEye = 0.f;
                U8 blades = 0u;
                bool autoFocus = true;
                bool vignetting = false;
                bool debugFocus = false;
                bool manualdof = false;
            } dof;
            struct SSR
            {
                bool enabled = true;
                F32 maxDistance = 200.f;
                F32 jitterAmount = 1.f;
                F32 stride = 8.f; ///< Extra pixels per step at the camera, none at strideZCutoff
                F32 zThickness = 1.5f; ///< Half of it must cover a grazing floor's depth step per texel
                F32 strideZCutoff = 100.f;
                F32 screenEdgeFadeStart = 0.75f;
                F32 eyeFadeStart = 0.5f;
                F32 eyeFadeEnd = 1.f;
                U16 maxSteps = 256u;
                U8 binarySearchIterations = 4u; ///< Enough halvings to narrow 1 + stride pixels below one
            } ssr;
            struct MotionBlur
            {
                bool enablePerObject = true;
                F32 velocityScale = 1.f;
            } motionBlur;
            struct Bloom
            {
                bool enabled = true;
                F32 filterRadius = 0.005f;
                F32 strength = 0.04f;
                bool useThreshold = true;
                F32 threshold = 1.1f;
                F32 knee = 0.1f;
            } bloom;
            struct GodRays
            {
                bool enabled = true;
                F32 density = 0.84f;
                F32 decay = 0.95f;
                F32 weight = 0.4f;
                F32 exposure = 0.2f;
                U8 sampleCount = 64u;
            } godRays;
            struct HeatHaze
            {
                bool enabled = true;
            } heatHaze;
            struct VolumetricScattering
            {
                // Long enough for scene depth, short enough that distant lit haze does not wash out nearby shafts.
                F32 maxDistance = 60.f;
                // Henyey-Greenstein g: 0 = isotropic, towards 1 = strong forward scattering (shafts brightest towards the light).
                F32 anisotropy = 0.6f;
                F32 intensity = 1.f;
                // 2 = half resolution, 4 = quarter resolution.
                U8 resolutionScale = 2u;
                U8 sampleCount = 16u;
                bool enabled = true;
                bool temporal = true;
            } volumetricScattering;
            struct SSAO
            {
                bool enable = false;
                bool UseHalfResolution = true;
                SSAOSettings FullRes;
                SSAOSettings HalfRes;
            } ssao;
            /// Contact shadows from the sun, traced through the depth buffer. Scenes can override strength and reach.
            struct ScreenSpaceShadows
            {
                F32 strength = 0.6f; ///< Share of the sun's light a full shadow removes. Below 1, as leaves let light through
                F32 reach = 0.5f; ///< Longest shadow ray, in metres
                F32 thickness = 0.1f; ///< Assumed depth of an occluder, in metres. Thicker adds halos behind thin geometry
                F32 fadeDistance = 40.f; ///< View distance at which the effect has faded out, in metres
                U8 sampleCount = 8u; ///< Most depth samples per ray. More rays need fewer samples each
                U8 rayCount = 4u; ///< Rays per pixel. The main quality and cost control
                bool enabled = true;
            } screenSpaceShadows;
        } postFX = {};
        struct ShadowMapping
        {
            bool enabled = true;
            bool localSoftShadows = true;
            bool lowQualityLocalShadows = false;
            struct CSMSettings : public ShadowSettings
            {
                F32 splitLambda = 0.97f;
                // Viewer-relative distance cap (world units) for vegetation trees casting CSM shadows. 0 = use scene tree visibility.
                F32 treeShadowDistance = 140.f;
                U8  splitCount = 4u;
                // 0-based highest CSM cascade index that renders vegetation trees (e.g. 1 = cascades 0 and 1; skips far cascades).
                U8  treeShadowMaxCascade = 2u;
                // 0-based highest CSM cascade index where tree shadows sway in the wind. Those cascades re-render every frame
                // while the wind blows; farther ones keep the rest pose and stay cached.
                U8  treeWindMaxCascade = 1u;
                bool staticCaching = true;
                /// Variance soft shadows: penumbrae widen with distance from the caster. Off uses one hard filtered sample.
                bool softShadows = true;
            } csm;
            struct SpotSettings : public ShadowSettings
            {
                bool staticCaching = true;
            } spot;
            ShadowSettings point = {};
        } shadowMapping = {};
    } rendering = {};
    struct DefaultAssetLocation
    {
        string textures = "Textures/";
        string shaders = "Shaders/";
    } defaultAssetLocation;

    PROPERTY_RW(bool, changed, false);

    // An empty user directory selects read-only, shared settings.
    [[nodiscard]] bool loadSettings( const ResourcePath& sharedDirectory, const ResourcePath& userDirectory, const char* fileName );
    void applyRendererOverrides( const EngineCommandLineFlags& flags );
    void save();

protected:
    bool fromXML(const ResourcePath& xmlFilePath, const char* fileName) override;
    bool toXML(const ResourcePath& xmlFilePath, const char* fileName) const override;

private:
    void readValues();
    void writeValues() const;

    XML::Document _sharedValues{ XML::KeyCase::INSENSITIVE };
    std::optional<Debug::Renderer> _rendererBeforeLaunch;
    bool _readOnly{ false };
};
}; //namespace Divide

#endif//DVD_CORE_CONFIGURATION_H_
