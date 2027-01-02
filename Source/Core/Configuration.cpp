// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/Configuration.h"

#include "Headers/EngineCommandLine.h"
#include "Utility/Headers/Localization.h"

namespace Divide {

bool Configuration::fromXML(const ResourcePath& xmlFilePath, const char* fileName )
{
    Console::printfn(LOCALE_STR("XML_LOAD_CONFIG"), (xmlFilePath.string() + fileName).c_str());
    if ( !SerializerContext.read( xmlFilePath, fileName, "config" ) )
    {
        return false;
    }
    readValues();
    return true;
}

bool Configuration::loadSettings( const ResourcePath& sharedDirectory, const ResourcePath& userDirectory, const char* fileName )
{
    _readOnly = true;
    _rendererBeforeLaunch.reset();
    SerializerContext._defaults     = {};
    SerializerContext._rootNodeName = "config";
    SerializerContext._fileName     = fileName;
    SerializerContext._filePath     = userDirectory;
    if ( !SerializerContext._document.load( sharedDirectory / fileName, XML::Whitespace::TRIM ) ||
         !SerializerContext.rootNode() )
    {
        return false;
    }
    readValues();
    if ( userDirectory.empty() )
    {
        return true;
    }

    // Compare canonical values, including omitted defaults, rather than XML spelling or float formatting.
    SerializerContext._document.clear();
    writeValues();
    _sharedValues = MOV( SerializerContext._document );
    SerializerContext._document = XML::Document{ XML::KeyCase::INSENSITIVE };
    SerializerContext._defaults = _sharedValues.root().child( "config" );

    if ( !SerializerContext.readOverrides( userDirectory, fileName ) )
    {
        Console::errorfn( LOCALE_STR( "ERROR_CONFIG_CANNOT_RECOVER_PERSONAL_SETTINGS_USING_SHARED" ) );
        return true;
    }
    if ( SerializerContext.rootNode() )
    {
        readValues();
    }
    _readOnly = false;
    return true;
}

void Configuration::applyRendererOverrides( const EngineCommandLineFlags& flags )
{
    if ( flags._disableRenderAPIDebugging || flags._disableAssertOnRenderAPIError ||
         flags._enableSPIRVForOpenGL || flags._disableSPIRVForOpenGL )
    {
        _rendererBeforeLaunch = debug.renderer;
    }
    if ( flags._disableRenderAPIDebugging )
    {
        debug.renderer.enableRenderAPIDebugging = false;
        debug.renderer.enableRenderAPIBestPractices = false;
        debug.renderer.enableRenderAPISyncValidation = false;
        debug.renderer.enableSynchronousRenderAPIDebugging = false;
    }
    if ( flags._disableAssertOnRenderAPIError )
    {
        debug.renderer.assertOnRenderAPIError = false;
    }
    debug.renderer.useSPIRVForOpenGL = ResolveSPIRVForOpenGL( flags, debug.renderer.useSPIRVForOpenGL );
}

void Configuration::readValues()
{
    GET_PARAM(debug.enableAllocationTracking);
    GET_PARAM(debug.renderer.enableRenderAPIDebugging);
    GET_PARAM(debug.renderer.enableRenderAPIBestPractices);
    GET_PARAM(debug.renderer.enableRenderAPISyncValidation);
    GET_PARAM(debug.renderer.enableSynchronousRenderAPIDebugging);
    GET_PARAM(debug.renderer.enableRenderAPIDebugGrouping);
    GET_PARAM(debug.renderer.enableVMADebugLogging);
    GET_PARAM(debug.renderer.assertOnRenderAPIError);
    GET_PARAM(debug.renderer.useSPIRVForOpenGL);
    GET_PARAM(debug.cache.enabled);
    GET_PARAM(debug.cache.geometry);
    GET_PARAM(debug.cache.vegetation);
    GET_PARAM(debug.cache.shaders);
    GET_PARAM(debug.cache.textureDDS);
    GET_PARAM(debug.renderFilter.primitives);
    GET_PARAM(debug.renderFilter.meshes);
    GET_PARAM(debug.renderFilter.terrain);
    GET_PARAM(debug.renderFilter.vegetation);
    GET_PARAM(debug.renderFilter.water);
    GET_PARAM(debug.renderFilter.sky);
    GET_PARAM(debug.renderFilter.particles);
    GET_PARAM(debug.renderFilter.decals);
    GET_PARAM(debug.renderFilter.treeInstances);
    GET_PARAM(debug.renderFilter.grassInstances);
    GET_PARAM(serverAddress);
    GET_PARAM(language);
    GET_PARAM(allowRemoteConnections);
    GET_PARAM(startupProject);
    GET_PARAM(runtime.title);
    GET_PARAM(runtime.enableEditor);
    GET_PARAM(runtime.targetDisplay);
    GET_PARAM(runtime.targetRenderingAPI);
    GET_PARAM(runtime.preferredGPU);
    GET_PARAM(runtime.preferredGPUName);
    GET_PARAM(runtime.maxWorkerThreads);
    GET_PARAM(runtime.assetLoaderThreads);
    GET_PARAM(runtime.windowedMode);
    GET_PARAM(runtime.windowResizable);
    GET_PARAM(runtime.maximizeOnStart);
    GET_PARAM(runtime.windowTitleBar);
    GET_PARAM(runtime.frameRateLimit);
    GET_PARAM(runtime.enableVSync);
    GET_PARAM(runtime.adaptiveSync);
    GET_PARAM(runtime.usePipelineCache);
    GET_PARAM(runtime.useOpenGLProgramBinaries);
    GET_PARAM_ATTRIB(runtime.splashScreenSize, width);
    GET_PARAM_ATTRIB(runtime.splashScreenSize, height);
    GET_PARAM_ATTRIB(runtime.windowSize, width);
    GET_PARAM_ATTRIB(runtime.windowSize, height);
    GET_PARAM_ATTRIB(runtime.resolution, width);
    GET_PARAM_ATTRIB(runtime.resolution, height);
    GET_PARAM(runtime.simSpeed);
    GET_PARAM(runtime.cameraViewDistance);
    GET_PARAM(runtime.horizontalFOV);
    GET_PARAM(runtime.splitScreenLayout);
    GET_PARAM(physics.maxBodies);
    GET_PARAM(physics.maxBodyPairs);
    GET_PARAM(physics.maxContactConstraints);
    GET_PARAM(audio.enableMusic);
    GET_PARAM(gui.cegui.enabled);
    GET_PARAM(gui.consoleLayoutFile);
    GET_PARAM(terrain.detailLevel);
    GET_PARAM(terrain.textureQuality);
    // Only occlusion mode marched in legacy terrain configurations.
    if ( const XML::Node mode = SerializerContext.rootNode().child( "terrain" ).child( "parallaxMode" ) )
    {
        rendering.parallax.quality = mode.value<U8>( 0u ) >= 2u ? 2u : 0u;
    }
    GET_PARAM(terrain.heightBlend);
    GET_PARAM(terrain.wireframe);
    GET_PARAM(terrain.showNormals);
    GET_PARAM(terrain.showLoDs);
    GET_PARAM(terrain.showTessLevels);
    GET_PARAM(terrain.showBlendMap);
    GET_PARAM(rendering.MSAASamples);
    GET_PARAM(rendering.maxAnisotropicFilteringLevel);
    GET_PARAM(rendering.reflectionProbeResolution);
    GET_PARAM(rendering.reflectionPlaneResolution);
    GET_PARAM(rendering.reflection.includeGrass);
    GET_PARAM(rendering.reflection.includeTrees);
    GET_PARAM(rendering.reflection.includeDynamicObjects);
    GET_PARAM(rendering.reflection.treeVisibilityDistance);
    GET_PARAM(rendering.reflection.grassVisibilityDistance);
    GET_PARAM(rendering.numLightsPerCluster);
    GET_PARAM(rendering.maxSkinnedVertexPoolMB);
    GET_PARAM(rendering.decals.enabled);
    GET_PARAM(rendering.decals.decalsPerCluster);
    GET_PARAM(rendering.decals.visibleCap);
    GET_PARAM(rendering.parallax.quality);
    GET_PARAM( rendering.parallax.selfShadow );
    rendering.parallax.quality = std::min( rendering.parallax.quality, U8{ 2u } );
    GET_PARAM(rendering.enableFog);
    GET_PARAM(rendering.fogDensity);
    GET_PARAM(rendering.fogScatter);
    GET_PARAM_ATTRIB(rendering.fogColour, r);
    GET_PARAM_ATTRIB(rendering.fogColour, g);
    GET_PARAM_ATTRIB(rendering.fogColour, b);
    GET_PARAM_ATTRIB(rendering.lodThresholds, x);
    GET_PARAM_ATTRIB(rendering.lodThresholds, y);
    GET_PARAM_ATTRIB(rendering.lodThresholds, z);
    GET_PARAM_ATTRIB(rendering.lodThresholds, w);
    GET_PARAM(rendering.postFX.postAA.type);
    GET_PARAM(rendering.postFX.postAA.qualityLevel);
    GET_PARAM(rendering.postFX.toneMap.adaptive);
    GET_PARAM(rendering.postFX.toneMap.manualExposureFactor);
    GET_PARAM(rendering.postFX.toneMap.minLogLuminance);
    GET_PARAM(rendering.postFX.toneMap.maxLogLuminance);
    GET_PARAM(rendering.postFX.toneMap.tau);
    GET_PARAM(rendering.postFX.toneMap.mappingFunction);
    GET_PARAM_ATTRIB(rendering.postFX.toneMap.grading.lift, r);
    GET_PARAM_ATTRIB(rendering.postFX.toneMap.grading.lift, g);
    GET_PARAM_ATTRIB(rendering.postFX.toneMap.grading.lift, b);
    GET_PARAM_ATTRIB(rendering.postFX.toneMap.grading.gamma, r);
    GET_PARAM_ATTRIB(rendering.postFX.toneMap.grading.gamma, g);
    GET_PARAM_ATTRIB(rendering.postFX.toneMap.grading.gamma, b);
    GET_PARAM_ATTRIB(rendering.postFX.toneMap.grading.gain, r);
    GET_PARAM_ATTRIB(rendering.postFX.toneMap.grading.gain, g);
    GET_PARAM_ATTRIB(rendering.postFX.toneMap.grading.gain, b);
    GET_PARAM(rendering.postFX.toneMap.grading.temperature);
    GET_PARAM(rendering.postFX.toneMap.grading.tint);
    GET_PARAM(rendering.postFX.toneMap.grading.exposureOffset);
    GET_PARAM(rendering.postFX.toneMap.grading.contrast);
    GET_PARAM(rendering.postFX.toneMap.grading.saturation);
    GET_PARAM(rendering.postFX.toneMap.grading.vibrance);
    GET_PARAM(rendering.postFX.dof.enabled);
    GET_PARAM_ATTRIB(rendering.postFX.dof.focalPoint, x);
    GET_PARAM_ATTRIB(rendering.postFX.dof.focalPoint, y);
    GET_PARAM(rendering.postFX.dof.focalDepth);
    GET_PARAM(rendering.postFX.dof.focalLength);
    GET_PARAM(rendering.postFX.dof.fStop);
    GET_PARAM(rendering.postFX.dof.ndofstart);
    GET_PARAM(rendering.postFX.dof.ndofdist);
    GET_PARAM(rendering.postFX.dof.fdofstart);
    GET_PARAM(rendering.postFX.dof.fdofdist);
    GET_PARAM(rendering.postFX.dof.vignout);
    GET_PARAM(rendering.postFX.dof.vignin);
    GET_PARAM(rendering.postFX.dof.autoFocus);
    GET_PARAM(rendering.postFX.dof.vignetting);
    GET_PARAM(rendering.postFX.dof.debugFocus);
    GET_PARAM(rendering.postFX.dof.manualdof);
    GET_PARAM(rendering.postFX.dof.blurType);
    GET_PARAM(rendering.postFX.dof.highlights);
    GET_PARAM(rendering.postFX.dof.discRim);
    GET_PARAM(rendering.postFX.dof.catEye);
    GET_PARAM(rendering.postFX.dof.blades);
    GET_PARAM(rendering.postFX.ssr.enabled);
    GET_PARAM(rendering.postFX.ssr.maxDistance);
    GET_PARAM(rendering.postFX.ssr.jitterAmount);
    GET_PARAM(rendering.postFX.ssr.stride);
    GET_PARAM(rendering.postFX.ssr.zThickness);
    GET_PARAM(rendering.postFX.ssr.strideZCutoff);
    GET_PARAM(rendering.postFX.ssr.screenEdgeFadeStart);
    GET_PARAM(rendering.postFX.ssr.eyeFadeStart);
    GET_PARAM(rendering.postFX.ssr.eyeFadeEnd);
    GET_PARAM(rendering.postFX.ssr.maxSteps);
    GET_PARAM(rendering.postFX.ssr.binarySearchIterations);
    GET_PARAM(rendering.postFX.motionBlur.enablePerObject);
    GET_PARAM(rendering.postFX.motionBlur.velocityScale);
    GET_PARAM(rendering.postFX.bloom.enabled);
    GET_PARAM(rendering.postFX.bloom.filterRadius);
    GET_PARAM(rendering.postFX.bloom.strength);
    GET_PARAM(rendering.postFX.bloom.useThreshold);
    GET_PARAM(rendering.postFX.bloom.threshold);
    GET_PARAM(rendering.postFX.bloom.knee);
    GET_PARAM(rendering.postFX.godRays.enabled);
    GET_PARAM(rendering.postFX.godRays.density);
    GET_PARAM(rendering.postFX.godRays.decay);
    GET_PARAM(rendering.postFX.godRays.weight);
    GET_PARAM(rendering.postFX.godRays.exposure);
    GET_PARAM(rendering.postFX.godRays.sampleCount);
    GET_PARAM(rendering.postFX.heatHaze.enabled);
    GET_PARAM(rendering.postFX.volumetricScattering.enabled);
    GET_PARAM(rendering.postFX.volumetricScattering.resolutionScale);
    GET_PARAM(rendering.postFX.volumetricScattering.sampleCount);
    GET_PARAM(rendering.postFX.volumetricScattering.maxDistance);
    GET_PARAM(rendering.postFX.volumetricScattering.anisotropy);
    GET_PARAM(rendering.postFX.volumetricScattering.intensity);
    GET_PARAM(rendering.postFX.volumetricScattering.temporal);
    GET_PARAM(rendering.postFX.ssao.enable);
    GET_PARAM(rendering.postFX.ssao.UseHalfResolution);
    GET_PARAM(rendering.postFX.ssao.FullRes.Radius);
    GET_PARAM(rendering.postFX.ssao.FullRes.Bias);
    GET_PARAM(rendering.postFX.ssao.FullRes.Power);
    GET_PARAM(rendering.postFX.ssao.FullRes.KernelSampleCount);
    GET_PARAM(rendering.postFX.ssao.FullRes.Blur);
    GET_PARAM(rendering.postFX.ssao.FullRes.BlurThreshold);
    GET_PARAM(rendering.postFX.ssao.FullRes.BlurSharpness);
    GET_PARAM(rendering.postFX.ssao.FullRes.BlurKernelSize);
    GET_PARAM(rendering.postFX.ssao.FullRes.MaxRange);
    GET_PARAM(rendering.postFX.ssao.FullRes.FadeDistance);
    GET_PARAM(rendering.postFX.ssao.HalfRes.Radius);
    GET_PARAM(rendering.postFX.ssao.HalfRes.Bias);
    GET_PARAM(rendering.postFX.ssao.HalfRes.Power);
    GET_PARAM(rendering.postFX.ssao.HalfRes.KernelSampleCount);
    GET_PARAM(rendering.postFX.ssao.HalfRes.Blur);
    GET_PARAM(rendering.postFX.ssao.HalfRes.BlurThreshold);
    GET_PARAM(rendering.postFX.ssao.HalfRes.BlurSharpness);
    GET_PARAM(rendering.postFX.ssao.HalfRes.BlurKernelSize);
    GET_PARAM(rendering.postFX.ssao.HalfRes.MaxRange);
    GET_PARAM(rendering.postFX.ssao.HalfRes.FadeDistance);
    GET_PARAM(rendering.postFX.screenSpaceShadows.enabled);
    GET_PARAM(rendering.postFX.screenSpaceShadows.sampleCount);
    GET_PARAM(rendering.postFX.screenSpaceShadows.rayCount);
    GET_PARAM(rendering.postFX.screenSpaceShadows.strength);
    GET_PARAM(rendering.postFX.screenSpaceShadows.reach);
    GET_PARAM(rendering.postFX.screenSpaceShadows.thickness);
    GET_PARAM(rendering.postFX.screenSpaceShadows.fadeDistance);
    GET_PARAM(rendering.shadowMapping.enabled);
    GET_PARAM(rendering.shadowMapping.csm.enabled);
    GET_PARAM(rendering.shadowMapping.csm.shadowMapResolution);
    GET_PARAM(rendering.shadowMapping.csm.MSAASamples);
    GET_PARAM(rendering.shadowMapping.csm.enableBlurring);
    GET_PARAM(rendering.shadowMapping.csm.staticCaching);
    GET_PARAM(rendering.shadowMapping.csm.softShadows);
    GET_PARAM(rendering.shadowMapping.csm.splitLambda);
    GET_PARAM(rendering.shadowMapping.csm.splitCount);
    GET_PARAM(rendering.shadowMapping.csm.treeShadowDistance);
    GET_PARAM(rendering.shadowMapping.csm.treeShadowMaxCascade);
    GET_PARAM(rendering.shadowMapping.csm.treeWindMaxCascade);
    GET_PARAM(rendering.shadowMapping.csm.maxAnisotropicFilteringLevel);
    GET_PARAM(rendering.shadowMapping.localSoftShadows);
    GET_PARAM(rendering.shadowMapping.lowQualityLocalShadows);
    GET_PARAM(rendering.shadowMapping.spot.enabled);
    GET_PARAM(rendering.shadowMapping.spot.staticCaching);
    GET_PARAM(rendering.shadowMapping.spot.shadowMapResolution);
    GET_PARAM(rendering.shadowMapping.spot.MSAASamples);
    GET_PARAM(rendering.shadowMapping.spot.enableBlurring);
    GET_PARAM(rendering.shadowMapping.spot.maxAnisotropicFilteringLevel);
    GET_PARAM(rendering.shadowMapping.point.enabled);
    GET_PARAM(rendering.shadowMapping.point.shadowMapResolution);
    GET_PARAM(defaultAssetLocation.textures);
    GET_PARAM(defaultAssetLocation.shaders);

    if ( rendering.shadowMapping.enabled &&
        !rendering.shadowMapping.csm.enabled &&
        !rendering.shadowMapping.spot.enabled &&
        !rendering.shadowMapping.point.enabled)
    {
        rendering.shadowMapping.enabled = false;
    }
}

void Configuration::writeValues() const
{
    PUT_PARAM(debug.enableAllocationTracking);
    // Keep launch-only diagnostics out of personal settings when saving another edit.
    const Debug::Renderer& renderer = _rendererBeforeLaunch ? *_rendererBeforeLaunch : debug.renderer;
    SerializerContext.put( "debug.renderer.enableRenderAPIDebugging", renderer.enableRenderAPIDebugging );
    SerializerContext.put( "debug.renderer.enableRenderAPIBestPractices", renderer.enableRenderAPIBestPractices );
    SerializerContext.put( "debug.renderer.enableRenderAPISyncValidation", renderer.enableRenderAPISyncValidation );
    SerializerContext.put( "debug.renderer.enableSynchronousRenderAPIDebugging", renderer.enableSynchronousRenderAPIDebugging );
    PUT_PARAM(debug.renderer.enableRenderAPIDebugGrouping);
    PUT_PARAM(debug.renderer.enableVMADebugLogging);
    SerializerContext.put( "debug.renderer.assertOnRenderAPIError", renderer.assertOnRenderAPIError );
    SerializerContext.put( "debug.renderer.useSPIRVForOpenGL", renderer.useSPIRVForOpenGL );
    PUT_PARAM(debug.cache.enabled);
    PUT_PARAM(debug.cache.geometry);
    PUT_PARAM(debug.cache.vegetation);
    PUT_PARAM(debug.cache.shaders);
    PUT_PARAM(debug.cache.textureDDS);
    PUT_PARAM(debug.renderFilter.primitives);
    PUT_PARAM(debug.renderFilter.meshes);
    PUT_PARAM(debug.renderFilter.terrain);
    PUT_PARAM(debug.renderFilter.vegetation);
    PUT_PARAM(debug.renderFilter.water);
    PUT_PARAM(debug.renderFilter.sky);
    PUT_PARAM(debug.renderFilter.particles);
    PUT_PARAM(debug.renderFilter.decals);
    PUT_PARAM(debug.renderFilter.treeInstances);
    PUT_PARAM(debug.renderFilter.grassInstances);
    PUT_PARAM(serverAddress);
    PUT_PARAM(language);
    PUT_PARAM(allowRemoteConnections);
    PUT_PARAM(startupProject);
    PUT_PARAM(runtime.title);
    PUT_PARAM(runtime.enableEditor);
    PUT_PARAM(runtime.targetDisplay);
    PUT_PARAM(runtime.targetRenderingAPI);
    PUT_PARAM(runtime.preferredGPU);
    PUT_PARAM(runtime.preferredGPUName);
    PUT_PARAM(runtime.maxWorkerThreads);
    PUT_PARAM(runtime.assetLoaderThreads);
    PUT_PARAM(runtime.windowedMode);
    PUT_PARAM(runtime.windowResizable);
    PUT_PARAM(runtime.maximizeOnStart);
    PUT_PARAM(runtime.windowTitleBar);
    PUT_PARAM(runtime.frameRateLimit);
    PUT_PARAM(runtime.enableVSync);
    PUT_PARAM(runtime.adaptiveSync);
    PUT_PARAM(runtime.usePipelineCache);
    PUT_PARAM(runtime.useOpenGLProgramBinaries);
    PUT_PARAM_ATTRIB(runtime.splashScreenSize, width);
    PUT_PARAM_ATTRIB(runtime.splashScreenSize, height);
    PUT_PARAM_ATTRIB(runtime.windowSize, width);
    PUT_PARAM_ATTRIB(runtime.windowSize, height);
    PUT_PARAM_ATTRIB(runtime.resolution, width);
    PUT_PARAM_ATTRIB(runtime.resolution, height);
    PUT_PARAM(runtime.simSpeed);
    PUT_PARAM(runtime.cameraViewDistance);
    PUT_PARAM(runtime.horizontalFOV);
    PUT_PARAM(runtime.splitScreenLayout);
    PUT_PARAM(physics.maxBodies);
    PUT_PARAM(physics.maxBodyPairs);
    PUT_PARAM(physics.maxContactConstraints);
    PUT_PARAM(audio.enableMusic);
    PUT_PARAM(gui.cegui.enabled);
    PUT_PARAM(gui.consoleLayoutFile);
    PUT_PARAM(terrain.detailLevel);
    PUT_PARAM(terrain.textureQuality);
    PUT_PARAM(terrain.heightBlend);
    PUT_PARAM(terrain.wireframe);
    PUT_PARAM(terrain.showNormals);
    PUT_PARAM(terrain.showLoDs);
    PUT_PARAM(terrain.showTessLevels);
    PUT_PARAM(terrain.showBlendMap);
    PUT_PARAM(rendering.MSAASamples);
    PUT_PARAM(rendering.maxAnisotropicFilteringLevel);
    PUT_PARAM(rendering.reflectionPlaneResolution);
    PUT_PARAM(rendering.reflection.includeGrass);
    PUT_PARAM(rendering.reflection.includeTrees);
    PUT_PARAM(rendering.reflection.includeDynamicObjects);
    PUT_PARAM(rendering.reflection.treeVisibilityDistance);
    PUT_PARAM(rendering.reflection.grassVisibilityDistance);
    PUT_PARAM(rendering.numLightsPerCluster);
    PUT_PARAM(rendering.maxSkinnedVertexPoolMB);
    PUT_PARAM(rendering.decals.enabled);
    PUT_PARAM(rendering.decals.decalsPerCluster);
    PUT_PARAM(rendering.decals.visibleCap);
    PUT_PARAM(rendering.parallax.quality);
    PUT_PARAM( rendering.parallax.selfShadow );
    PUT_PARAM(rendering.enableFog);
    PUT_PARAM(rendering.fogDensity);
    PUT_PARAM(rendering.fogScatter);
    PUT_PARAM_ATTRIB(rendering.fogColour, r);
    PUT_PARAM_ATTRIB(rendering.fogColour, g);
    PUT_PARAM_ATTRIB(rendering.fogColour, b);
    PUT_PARAM_ATTRIB(rendering.lodThresholds, x);
    PUT_PARAM_ATTRIB(rendering.lodThresholds, y);
    PUT_PARAM_ATTRIB(rendering.lodThresholds, z);
    PUT_PARAM_ATTRIB(rendering.lodThresholds, w);
    PUT_PARAM(rendering.postFX.postAA.type);
    PUT_PARAM(rendering.postFX.postAA.qualityLevel);
    PUT_PARAM(rendering.postFX.toneMap.adaptive);
    PUT_PARAM(rendering.postFX.toneMap.manualExposureFactor);
    PUT_PARAM(rendering.postFX.toneMap.minLogLuminance);
    PUT_PARAM(rendering.postFX.toneMap.maxLogLuminance);
    PUT_PARAM(rendering.postFX.toneMap.tau);
    PUT_PARAM(rendering.postFX.toneMap.mappingFunction);
    PUT_PARAM_ATTRIB(rendering.postFX.toneMap.grading.lift, r);
    PUT_PARAM_ATTRIB(rendering.postFX.toneMap.grading.lift, g);
    PUT_PARAM_ATTRIB(rendering.postFX.toneMap.grading.lift, b);
    PUT_PARAM_ATTRIB(rendering.postFX.toneMap.grading.gamma, r);
    PUT_PARAM_ATTRIB(rendering.postFX.toneMap.grading.gamma, g);
    PUT_PARAM_ATTRIB(rendering.postFX.toneMap.grading.gamma, b);
    PUT_PARAM_ATTRIB(rendering.postFX.toneMap.grading.gain, r);
    PUT_PARAM_ATTRIB(rendering.postFX.toneMap.grading.gain, g);
    PUT_PARAM_ATTRIB(rendering.postFX.toneMap.grading.gain, b);
    PUT_PARAM(rendering.postFX.toneMap.grading.temperature);
    PUT_PARAM(rendering.postFX.toneMap.grading.tint);
    PUT_PARAM(rendering.postFX.toneMap.grading.exposureOffset);
    PUT_PARAM(rendering.postFX.toneMap.grading.contrast);
    PUT_PARAM(rendering.postFX.toneMap.grading.saturation);
    PUT_PARAM(rendering.postFX.toneMap.grading.vibrance);
    PUT_PARAM(rendering.postFX.dof.enabled);
    PUT_PARAM_ATTRIB(rendering.postFX.dof.focalPoint, x);
    PUT_PARAM_ATTRIB(rendering.postFX.dof.focalPoint, y);
    PUT_PARAM(rendering.postFX.dof.focalDepth);
    PUT_PARAM(rendering.postFX.dof.focalLength);
    PUT_PARAM(rendering.postFX.dof.fStop);
    PUT_PARAM(rendering.postFX.dof.ndofstart);
    PUT_PARAM(rendering.postFX.dof.ndofdist);
    PUT_PARAM(rendering.postFX.dof.fdofstart);
    PUT_PARAM(rendering.postFX.dof.fdofdist);
    PUT_PARAM(rendering.postFX.dof.vignout);
    PUT_PARAM(rendering.postFX.dof.vignin);
    PUT_PARAM(rendering.postFX.dof.autoFocus);
    PUT_PARAM(rendering.postFX.dof.vignetting);
    PUT_PARAM(rendering.postFX.dof.debugFocus);
    PUT_PARAM(rendering.postFX.dof.manualdof);
    PUT_PARAM(rendering.postFX.dof.blurType);
    PUT_PARAM(rendering.postFX.dof.highlights);
    PUT_PARAM(rendering.postFX.dof.discRim);
    PUT_PARAM(rendering.postFX.dof.catEye);
    PUT_PARAM(rendering.postFX.dof.blades);
    PUT_PARAM(rendering.postFX.ssr.enabled);
    PUT_PARAM(rendering.postFX.ssr.maxDistance);
    PUT_PARAM(rendering.postFX.ssr.jitterAmount);
    PUT_PARAM(rendering.postFX.ssr.stride);
    PUT_PARAM(rendering.postFX.ssr.zThickness);
    PUT_PARAM(rendering.postFX.ssr.strideZCutoff);
    PUT_PARAM(rendering.postFX.ssr.screenEdgeFadeStart);
    PUT_PARAM(rendering.postFX.ssr.eyeFadeStart);
    PUT_PARAM(rendering.postFX.ssr.eyeFadeEnd);
    PUT_PARAM(rendering.postFX.ssr.maxSteps);
    PUT_PARAM(rendering.postFX.ssr.binarySearchIterations);
    PUT_PARAM(rendering.postFX.motionBlur.enablePerObject);
    PUT_PARAM(rendering.postFX.motionBlur.velocityScale);
    PUT_PARAM(rendering.postFX.bloom.enabled);
    PUT_PARAM(rendering.postFX.bloom.filterRadius);
    PUT_PARAM(rendering.postFX.bloom.useThreshold);
    PUT_PARAM(rendering.postFX.bloom.strength);
    PUT_PARAM(rendering.postFX.bloom.threshold);
    PUT_PARAM(rendering.postFX.bloom.knee);
    PUT_PARAM(rendering.postFX.godRays.enabled);
    PUT_PARAM(rendering.postFX.godRays.density);
    PUT_PARAM(rendering.postFX.godRays.decay);
    PUT_PARAM(rendering.postFX.godRays.weight);
    PUT_PARAM(rendering.postFX.godRays.exposure);
    PUT_PARAM(rendering.postFX.godRays.sampleCount);
    PUT_PARAM(rendering.postFX.heatHaze.enabled);
    PUT_PARAM(rendering.postFX.volumetricScattering.enabled);
    PUT_PARAM(rendering.postFX.volumetricScattering.resolutionScale);
    PUT_PARAM(rendering.postFX.volumetricScattering.sampleCount);
    PUT_PARAM(rendering.postFX.volumetricScattering.maxDistance);
    PUT_PARAM(rendering.postFX.volumetricScattering.anisotropy);
    PUT_PARAM(rendering.postFX.volumetricScattering.intensity);
    PUT_PARAM(rendering.postFX.volumetricScattering.temporal);
    PUT_PARAM(rendering.postFX.ssao.enable);
    PUT_PARAM(rendering.postFX.ssao.UseHalfResolution);
    PUT_PARAM(rendering.postFX.ssao.FullRes.Radius);
    PUT_PARAM(rendering.postFX.ssao.FullRes.Bias);
    PUT_PARAM(rendering.postFX.ssao.FullRes.Power);
    PUT_PARAM(rendering.postFX.ssao.FullRes.KernelSampleCount);
    PUT_PARAM(rendering.postFX.ssao.FullRes.Blur);
    PUT_PARAM(rendering.postFX.ssao.FullRes.BlurThreshold);
    PUT_PARAM(rendering.postFX.ssao.FullRes.BlurSharpness);
    PUT_PARAM(rendering.postFX.ssao.FullRes.BlurKernelSize);
    PUT_PARAM(rendering.postFX.ssao.FullRes.MaxRange);
    PUT_PARAM(rendering.postFX.ssao.FullRes.FadeDistance);
    PUT_PARAM(rendering.postFX.ssao.HalfRes.Radius);
    PUT_PARAM(rendering.postFX.ssao.HalfRes.Bias);
    PUT_PARAM(rendering.postFX.ssao.HalfRes.Power);
    PUT_PARAM(rendering.postFX.ssao.HalfRes.KernelSampleCount);
    PUT_PARAM(rendering.postFX.ssao.HalfRes.Blur);
    PUT_PARAM(rendering.postFX.ssao.HalfRes.BlurThreshold);
    PUT_PARAM(rendering.postFX.ssao.HalfRes.BlurSharpness);
    PUT_PARAM(rendering.postFX.ssao.HalfRes.BlurKernelSize);
    PUT_PARAM(rendering.postFX.ssao.HalfRes.MaxRange);
    PUT_PARAM(rendering.postFX.ssao.HalfRes.FadeDistance);
    PUT_PARAM(rendering.postFX.screenSpaceShadows.enabled);
    PUT_PARAM(rendering.postFX.screenSpaceShadows.sampleCount);
    PUT_PARAM(rendering.postFX.screenSpaceShadows.rayCount);
    PUT_PARAM(rendering.postFX.screenSpaceShadows.strength);
    PUT_PARAM(rendering.postFX.screenSpaceShadows.reach);
    PUT_PARAM(rendering.postFX.screenSpaceShadows.thickness);
    PUT_PARAM(rendering.postFX.screenSpaceShadows.fadeDistance);
    PUT_PARAM(rendering.reflectionProbeResolution);
    PUT_PARAM(rendering.shadowMapping.enabled);
    PUT_PARAM(rendering.shadowMapping.csm.enabled);
    PUT_PARAM(rendering.shadowMapping.csm.shadowMapResolution);
    PUT_PARAM(rendering.shadowMapping.csm.MSAASamples);
    PUT_PARAM(rendering.shadowMapping.csm.enableBlurring);
    PUT_PARAM(rendering.shadowMapping.csm.staticCaching);
    PUT_PARAM(rendering.shadowMapping.csm.softShadows);
    PUT_PARAM(rendering.shadowMapping.csm.splitLambda);
    PUT_PARAM(rendering.shadowMapping.csm.splitCount);
    PUT_PARAM(rendering.shadowMapping.csm.treeShadowDistance);
    PUT_PARAM(rendering.shadowMapping.csm.treeShadowMaxCascade);
    PUT_PARAM(rendering.shadowMapping.csm.treeWindMaxCascade);
    PUT_PARAM(rendering.shadowMapping.csm.maxAnisotropicFilteringLevel);
    PUT_PARAM(rendering.shadowMapping.localSoftShadows);
    PUT_PARAM(rendering.shadowMapping.lowQualityLocalShadows);
    PUT_PARAM(rendering.shadowMapping.spot.enabled);
    PUT_PARAM(rendering.shadowMapping.spot.staticCaching);
    PUT_PARAM(rendering.shadowMapping.spot.shadowMapResolution);
    PUT_PARAM(rendering.shadowMapping.spot.MSAASamples);
    PUT_PARAM(rendering.shadowMapping.spot.enableBlurring);
    PUT_PARAM(rendering.shadowMapping.spot.maxAnisotropicFilteringLevel);
    PUT_PARAM(rendering.shadowMapping.point.enabled);
    PUT_PARAM(rendering.shadowMapping.point.shadowMapResolution);
    PUT_PARAM(defaultAssetLocation.textures);
    PUT_PARAM(defaultAssetLocation.shaders);
}

bool Configuration::toXML( const ResourcePath& xmlFilePath, const char* fileName ) const
{
    if ( SerializerContext._defaults )
    {
        SerializerContext._document.clear();
        SerializerContext._document.root().ensureChild( "config" );
    }
    writeValues();
    return SerializerContext.write( xmlFilePath, fileName );
}

void Configuration::save()
{
    if ( !_readOnly && changed() && toXML( SerializerContext._filePath, SerializerContext._fileName.c_str() ) )
    {
        changed( false );
    }
}
} //namespace Divide
