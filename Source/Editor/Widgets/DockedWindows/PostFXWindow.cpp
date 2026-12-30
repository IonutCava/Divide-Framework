// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/PostFXWindow.h"


#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Editor/Headers/Editor.h"
#include "Editor/Headers/Utils.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Rendering/Headers/Renderer.h"
#include "Rendering/PostFX/CustomOperators/Headers/BloomPreRenderOperator.h"
#include "Rendering/PostFX/CustomOperators/Headers/DoFPreRenderOperator.h"
#include "Rendering/PostFX/CustomOperators/Headers/GodRaysPreRenderOperator.h"
#include "Rendering/PostFX/CustomOperators/Headers/SSRPreRenderOperator.h"
#include "Rendering/PostFX/CustomOperators/Headers/MotionBlurPreRenderOperator.h"
#include "Rendering/PostFX/CustomOperators/Headers/PostAAPreRenderOperator.h"
#include "Rendering/PostFX/CustomOperators/Headers/SSAOPreRenderOperator.h"
#include "Rendering/PostFX/CustomOperators/Headers/VolumetricScatterPreRenderOperator.h"
#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/PostFX/Headers/ScreenSpaceShadowSettings.h"
#include "Rendering/PostFX/Headers/ToneMapSettings.h"

namespace Divide
{
namespace
{
    bool PreviewTextureButton(I32 &id, const Handle<Texture> tex, const bool readOnly)
    {
        DIVIDE_ASSERT(tex != INVALID_HANDLE<Texture>);

        bool ret = false;
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - 15);
        ImGui::PushID(4321234 + id++);
        if (readOnly)
        {
            ImGui::BeginDisabled();
        }
        if (ImGui::SmallButton("T"))
        {
            ret = true;
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip(Util::StringFormat("Preview texture : {}", Get(tex)->assetName()).c_str());
        }
        if (readOnly)
        {
            ImGui::EndDisabled();
        }
        ImGui::PopID();
        return ret;
    }

    /// Sliders that also clamp typed values, so a control never stores a value outside its limits.
    bool ClampedSlider( const char* label, F32& valueInOut, const F32 min, const F32 max )
    {
        return ImGui::SliderFloat( label,                           //label
                                   &valueInOut,                     //v
                                   min,                             //v_min
                                   max,                             //v_max
                                   "%.3f",                          //format
                                   ImGuiSliderFlags_AlwaysClamp );  //flags
    }

    bool ClampedSlider( const char* label, float3& valueInOut, const F32 min, const F32 max )
    {
        return ImGui::SliderFloat3( label,                           //label
                                    valueInOut._v,                   //v
                                    min,                             //v_min
                                    max,                             //v_max
                                    "%.3f",                          //format
                                    ImGuiSliderFlags_AlwaysClamp );  //flags
    }

    /// Draws the checkbox that turns a scene override on, then disables what follows while it is off. Pair with ImGui::EndDisabled.
    template<typename T>
    void BeginSceneOverride( const char* label, std::optional<T>& field, const T fallback )
    {
        bool enabled = field.has_value();
        if ( ImGui::Checkbox( label, &enabled ) )
        {
            if ( enabled )
            {
                field = fallback;
            }
            else
            {
                field.reset();
            }
        }
        ImGui::SameLine();
        ImGui::BeginDisabled( !enabled );
    }

    bool DrawScreenSpaceShadowOverrides( const Configuration& config, SceneScreenSpaceShadowSettings& settings )
    {
        const SceneScreenSpaceShadowSettings previous = settings;
        const auto& global = config.rendering.postFX.screenSpaceShadows;
        ImGui::TextWrapped( "Unchecked fields inherit global settings. Use Save Scene to keep changes." );

        BeginSceneOverride( "Strength", settings._strength, global.strength );
        F32 strength = settings._strength.value_or( global.strength );
        if ( ImGui::SliderFloat( "##sceneStrength", &strength, 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp ) )
        {
            settings._strength = strength;
        }
        ImGui::EndDisabled();

        BeginSceneOverride( "Reach (m)", settings._reach, global.reach );
        F32 reach = settings._reach.value_or( global.reach );
        if ( ImGui::SliderFloat( "##sceneReach", &reach, 0.01f, 5.f, "%.2f", ImGuiSliderFlags_AlwaysClamp ) )
        {
            settings._reach = reach;
        }
        ImGui::EndDisabled();
        return settings != previous;
    }

    bool DrawToneMapOverrides( const Configuration& config, SceneToneMapSettings& settings )
    {
        const SceneToneMapSettings previous = settings;
        const auto& global = config.rendering.postFX.toneMap;
        const ToneMapParams inherited = ResolveToneMap( config, {} );
        ImGui::TextWrapped( "Unchecked fields inherit global settings. Use Save Scene to keep changes." );

        BeginSceneOverride( "Function", settings._function, inherited._function );
        I32 function = to_I32( settings._function.value_or( inherited._function ) );
        if ( ImGui::Combo( "##sceneFunction", &function, Names::toneMapFunctions, to_I32( ToneMapFunction::COUNT ) ) )
        {
            settings._function = static_cast<ToneMapFunction>( function );
        }
        ImGui::EndDisabled();

        BeginSceneOverride( "Manual factor", settings._manualExposureFactor, global.manualExposureFactor );
        F32 manual = settings._manualExposureFactor.value_or( global.manualExposureFactor );
        if ( ImGui::DragFloat( "##sceneManual", &manual, 0.01f, 0.01f, 100.f, "%.3f", ImGuiSliderFlags_AlwaysClamp ) )
        {
            settings._manualExposureFactor = manual;
        }
        ImGui::EndDisabled();

        BeginSceneOverride( "Adaptive exposure", settings._adaptive, global.adaptive );
        bool adaptive = settings._adaptive.value_or( global.adaptive );
        if ( ImGui::Checkbox( "Enabled##sceneAdaptive", &adaptive ) )
        {
            settings._adaptive = adaptive;
        }
        ImGui::EndDisabled();

        ImGui::SeparatorText( "Colour grading overrides" );
        const auto overrideValue = []( const char* label, std::optional<F32>& field, const F32 fallback, const F32 min, const F32 max )
        {
            ImGui::PushID( label );
            BeginSceneOverride( label, field, fallback );
            F32 value = field.value_or( fallback );
            if ( ClampedSlider( "##value", value, min, max ) )
            {
                field = value;
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        };
        const auto overrideColour = []( const char* label, std::optional<float3>& field, const float3& fallback, const F32 min, const F32 max )
        {
            ImGui::PushID( label );
            BeginSceneOverride( label, field, fallback );
            float3 value = field.value_or( fallback );
            if ( ClampedSlider( "##value", value, min, max ) )
            {
                field = value;
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        };

        using namespace Config::ColourGrading;
        const auto overrideGrading = [&overrideValue, &overrideColour]( const char* id, SceneColourGrading& grading, const ColourGrading& fallback )
        {
            ImGui::PushID( id );
            overrideValue( "Temperature", grading._temperature, fallback._temperature, -MAX_WHITE_BALANCE, MAX_WHITE_BALANCE );
            overrideValue( "Tint", grading._tint, fallback._tint, -MAX_WHITE_BALANCE, MAX_WHITE_BALANCE );
            overrideValue( "Exposure offset", grading._exposureOffset, fallback._exposureOffset, -MAX_EXPOSURE_OFFSET, MAX_EXPOSURE_OFFSET );
            overrideValue( "Contrast", grading._contrast, fallback._contrast, MIN_CONTRAST, MAX_CONTRAST );
            overrideValue( "Saturation", grading._saturation, fallback._saturation, 0.f, MAX_SATURATION );
            overrideValue( "Vibrance", grading._vibrance, fallback._vibrance, -MAX_VIBRANCE, MAX_VIBRANCE );
            overrideColour( "Lift", grading._lift, fallback._lift, MIN_LIFT, MAX_LIFT );
            overrideColour( "Gamma", grading._gamma, fallback._gamma, MIN_GAMMA, MAX_GAMMA );
            overrideColour( "Gain", grading._gain, fallback._gain, MIN_GAIN, MAX_GAIN );
            ImGui::PopID();
        };
        overrideValue( "Min log luminance (day)", settings._minLogLuminance, global.minLogLuminance, LOWEST_MIN_LOG_LUMINANCE, HIGHEST_MIN_LOG_LUMINANCE );
        overrideGrading( "day", settings._grading, inherited._grading );
        if ( ImGui::TreeNode( "Night" ) )
        {
            ImGui::TextWrapped( "Checked fields replace the ones above once the sky is dark." );
            overrideGrading( "night", settings._nightGrading, ResolveToneMap( config, settings )._grading );
            ImGui::TreePop();
        }

        ImGui::BeginDisabled( settings == SceneToneMapSettings{} );
        if ( ImGui::Button( "Clear scene overrides" ) )
        {
            settings = {};
        }
        ImGui::EndDisabled();
        return settings != previous;
    }

    constexpr I32 g_exposureRefreshFrameCount = 3;

}

    PostFXWindow::PostFXWindow(Editor& parent, PlatformContext& context, const Descriptor& descriptor)
        : DockedWindow(parent, descriptor),
          PlatformContextComponent(context),
          _postFX(context.gfx().getRenderer().postFX())
    {
    }

    void PostFXWindow::drawInternal()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        PreRenderBatch& batch = _postFX.getFilterBatch();

        const auto checkBox = [this](const FilterType filter, const char* label = "Enabled", const bool overrideScene = false)
        {
            bool filterEnabled = _postFX.getFilterState(filter);
            ImGui::PushID(to_base(filter));
            if (ImGui::Checkbox(label, &filterEnabled))
            {
                _postFX.setFilterState(filter, filterEnabled, overrideScene);
            }
            ImGui::PopID();
        };

        F32 edgeThreshold = batch.edgeDetectionThreshold();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Edge Threshold: "); ImGui::SameLine();

        ImGui::PushItemWidth(170);
        {
            if (ImGui::SliderFloat("##hidelabel", &edgeThreshold, 0.01f, 1.0f))
            {
                batch.edgeDetectionThreshold(edgeThreshold);
            }
        }
        ImGui::PopItemWidth();

        if (ImGui::CollapsingHeader("Fog Settings"))
        {
            bool sceneChanged = false;
            auto& projectManager = context().kernel().projectManager();
            Scene* activeScene = projectManager->activeProject()->getActiveScene();
            auto& activeSceneState = activeScene->state();
            bool fogEnabled = context().config().rendering.enableFog;
            if (ImGui::Checkbox("Enabled", &fogEnabled))
            {
                context().config().rendering.enableFog = fogEnabled;
                context().config().changed(true);
                sceneChanged = true;
            }
            {
                F32 fogDensity = activeSceneState->renderState().fogDetails()._colourAndDensity.a;
                // Ctrl+click text entry accepts "nan". No clamp: the shader uses any density above epsilon,
                // and AlwaysClamp's 0.0001 minimum would raise a typed 0, which turns height fog off.
                if ( ImGui::SliderFloat( "Fog Density B", &fogDensity, 0.0001f, 0.25f, "%.6f" )
                     && std::isfinite( fogDensity ) )
                {
                    FogDetails details = activeSceneState->renderState().fogDetails();
                    details._colourAndDensity.a = fogDensity;
                    activeSceneState->renderState().fogDetails(details);
                    sceneChanged = true;
                }
            }
            {
                constexpr ImGuiSliderFlags SCATTER_FLAGS = ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp;

                F32 fogScatter = activeSceneState->renderState().fogDetails()._colourSunScatter.a;
                // Ctrl+click text entry accepts "nan", which AlwaysClamp passes through unchanged.
                if ( ImGui::SliderFloat( "Fog Scatter",    //label
                                         &fogScatter,      //v
                                         0.f,              //v_min
                                         1.f,              //v_max
                                         "%.6f",           //format
                                         SCATTER_FLAGS )   //flags
                     && std::isfinite( fogScatter ) )
                {
                    FogDetails details = activeSceneState->renderState().fogDetails();
                    details._colourSunScatter.a = fogScatter;
                    activeSceneState->renderState().fogDetails( details );
                    sceneChanged = true;
                }
            }
            {
                FColour3 fogColour = activeSceneState->renderState().fogDetails()._colourAndDensity.rgb;
                EditorComponentField tempField = {};
                tempField._name = "[Fog Colour]";
                tempField._basicType = PushConstantType::FCOLOUR3;
                tempField._type = EditorComponentFieldType::PUSH_TYPE;
                tempField._readOnly = false;
                tempField._data = &fogColour;
                tempField._format = "%.6f";
                tempField._range = { 0.0f, 1.0f };
                tempField._undoOwnerGUID = activeScene->getGUID();
                // Capture the scene-state pointer by value: undo outlives this stack frame.
                tempField._dataGetter = [sceneState = activeSceneState.get()](void* out, [[maybe_unused]] void* user_data) noexcept
                {
                    *static_cast<FColour3*>(out) = sceneState->renderState().fogDetails()._colourAndDensity.rgb;
                };
                tempField._dataSetter = [sceneState = activeSceneState.get()](const void* colour, [[maybe_unused]] void* user_data) noexcept
                {
                    FogDetails details = sceneState->renderState().fogDetails();
                    details._colourAndDensity.rgb = *static_cast<const FColour3*>(colour);
                    sceneState->renderState().fogDetails(details);
                };
                Util::PushNarrowLabelWidth();
                sceneChanged = Util::colourInput3(_parent, tempField) || sceneChanged;
                Util::PopNarrowLabelWidth();
            }
            {
                F32 sunGlow = activeSceneState->renderState().fogSunGlow();
                // Ctrl+click text entry accepts "nan" here too
                if ( ImGui::SliderFloat( "Sun Glow",                    // label
                                         &sunGlow,                      // v
                                         0.f,                           // v_min
                                         2.f,                           // v_max
                                         "%.2f",                        // format
                                         ImGuiSliderFlags_AlwaysClamp ) // flags
                     && std::isfinite( sunGlow ) )
                {
                    activeSceneState->renderState().fogSunGlow( sunGlow );
                    sceneChanged = true;
                }
            }
            {
                SceneRenderState& renderState = activeSceneState->renderState();
                bool hasNightColour = renderState.nightFogColour().has_value();
                if ( ImGui::Checkbox( "Own colour at night", &hasNightColour ) )
                {
                    const FColour3 dayColour = renderState.fogDetails()._colourAndDensity.rgb;
                    renderState.nightFogColour( hasNightColour ? std::optional<FColour3>{ dayColour } : std::nullopt );
                    sceneChanged = true;
                }
                if ( hasNightColour )
                {
                    FColour3 nightColour = *renderState.nightFogColour();
                    EditorComponentField tempField = {};
                    tempField._name = "[Night Fog Colour]";
                    tempField._basicType = PushConstantType::FCOLOUR3;
                    tempField._type = EditorComponentFieldType::PUSH_TYPE;
                    tempField._readOnly = false;
                    tempField._data = &nightColour;
                    tempField._format = "%.6f";
                    tempField._range = { 0.0f, 1.0f };
                    tempField._undoOwnerGUID = activeScene->getGUID();
                    // Undo outlives this stack frame here too
                    tempField._dataGetter = [sceneState = activeSceneState.get()]( void* out, [[maybe_unused]] void* user_data ) noexcept
                    {
                        const SceneRenderState& state = sceneState->renderState();
                        *static_cast<FColour3*>( out ) = state.nightFogColour().value_or( state.fogDetails()._colourAndDensity.rgb );
                    };
                    tempField._dataSetter = [sceneState = activeSceneState.get()]( const void* colour, [[maybe_unused]] void* user_data ) noexcept
                    {
                        // Undoing an older edit must not bring back a colour that has been turned off since
                        if ( sceneState->renderState().nightFogColour().has_value() )
                        {
                            sceneState->renderState().nightFogColour( *static_cast<const FColour3*>( colour ) );
                        }
                    };
                    Util::PushNarrowLabelWidth();
                    sceneChanged = Util::colourInput3( _parent, tempField ) || sceneChanged;
                    Util::PopNarrowLabelWidth();
                }
            }

            if (sceneChanged)
            {
                Attorney::EditorGeneralWidget::registerUnsavedSceneChanges(_context.editor());
            }
        }

        if (ImGui::CollapsingHeader("SS Antialiasing"))
        {
            PreRenderOperator* op = batch.getOperator(FilterType::FILTER_SS_ANTIALIASING);
            PostAAPreRenderOperator& aaOp = static_cast<PostAAPreRenderOperator&>(*op);
            I32 level = to_I32(aaOp.postAAQualityLevel());

            ImGui::PushItemWidth(175);
            {
                ImGui::AlignTextToFramePadding();
                ImGui::Text("Quality level: "); ImGui::SameLine();
                ImGui::PushID("quality_level_slider");
                if (ImGui::SliderInt("##hidelabel", &level, 0, to_I32(PostAAPreRenderOperator::MaxQualityLevel(aaOp.useSMAA()))))
                {
                    aaOp.postAAQualityLevel(to_U8(level));
                }
                ImGui::PopID();
            }
            ImGui::PopItemWidth();
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Method: "); ImGui::SameLine();
            static I32 selection = _postFX.getFilterState(FilterType::FILTER_SS_ANTIALIASING) ? (aaOp.useSMAA() ? 0 : 1) : 2;
            const bool a = ImGui::RadioButton("SMAA", &selection, 0); ImGui::SameLine();
            const bool b = ImGui::RadioButton("FXAA", &selection, 1); ImGui::SameLine();
            const bool c = ImGui::RadioButton("NONE", &selection, 2);
            if (a || b|| c)
            {
                if (selection != 2)
                {
                    _postFX.setFilterState(FilterType::FILTER_SS_ANTIALIASING, true);
                    aaOp.useSMAA(selection == 0);
                }
                else
                {
                    _postFX.setFilterState(FilterType::FILTER_SS_ANTIALIASING, false);
                }
            }
        }

        if (ImGui::CollapsingHeader("SS Ambient Occlusion"))
        {
            checkBox(FilterType::FILTER_SS_AMBIENT_OCCLUSION);
            PreRenderOperator* op = batch.getOperator(FilterType::FILTER_SS_AMBIENT_OCCLUSION);
            SSAOPreRenderOperator& ssaoOp = static_cast<SSAOPreRenderOperator&>(*op);
            F32 radius = ssaoOp.radius();
            F32 power = ssaoOp.power();
            F32 bias = ssaoOp.bias();
            F32 range = ssaoOp.maxRange() * 100.f;
            F32 fade = ssaoOp.fadeStart() * 100.f;
            bool halfRes = ssaoOp.genHalfRes();

            if (ImGui::Checkbox("Generate Half Resolution", &halfRes))
            {
                ssaoOp.genHalfRes(halfRes);
            }
            if (ImGui::SliderFloat("Radius", &radius, 0.01f, 50.0f))
            {
                ssaoOp.radius(radius);
            }
            if (ImGui::SliderFloat("Power", &power, 1.0f, 10.0f))
            {
                ssaoOp.power(power);
            }
            if (ImGui::SliderFloat("Bias", &bias, 0.001f, 0.99f))
            {
                ssaoOp.bias(bias);
            }
            if (ImGui::SliderFloat("Max Range (%)", &range, 0.001f, 100.f))
            {
                ssaoOp.maxRange(range * 0.01f);
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("100% - Far plane");
            }
            if (ImGui::SliderFloat("Fade Start (%)", &fade, 0.001f, 100.f))
            {
                ssaoOp.fadeStart(fade * 0.01f);
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Applies to the range [0 - Max Range], not to the far plane!");
            }
            bool blur = ssaoOp.blurResults();
            if (ImGui::Checkbox("Blur results", &blur))
            {
                ssaoOp.blurResults(blur);
            }
            if (!blur)
            {
                ImGui::BeginDisabled();
            }
            F32 blurThreshold = ssaoOp.blurThreshold();
            if (ImGui::SliderFloat("Blur threshold", &blurThreshold, 0.001f, 0.999f))
            {
                ssaoOp.blurThreshold(blurThreshold);
            }
            F32 blurSharpness = ssaoOp.blurSharpness();
            if (ImGui::SliderFloat("Blur sharpness", &blurSharpness, 0.001f, 128.0f))
            {
                ssaoOp.blurSharpness(blurSharpness);
            }
            I32 kernelSize = ssaoOp.blurKernelSize();
            if (ImGui::SliderInt("Blur kernel size", &kernelSize, 0, 16))
            {
                ssaoOp.blurKernelSize(kernelSize);
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("0 = no blur");
            }
            if (!blur)
            {
                ImGui::EndDisabled();
            }
            ImGui::Text("SSAO Sample Count: %d", ssaoOp.sampleCount());
        }

        if (ImGui::CollapsingHeader("SS Sun Shadows"))
        {
            ImGui::PushID("SunShadows");
            checkBox(FilterType::FILTER_SS_SHADOWS);

            Scene* scene = _context.kernel().projectManager()->activeProject()->getActiveScene();
            ImGui::SeparatorText("Scene overrides");
            // The global sliders below share these labels
            ImGui::PushID("Scene");
            if (DrawScreenSpaceShadowOverrides(context().config(), scene->state()->renderState().screenSpaceShadowSettings()))
            {
                Attorney::EditorGeneralWidget::registerUnsavedSceneChanges(_context.editor());
            }
            ImGui::PopID();

            ImGui::SeparatorText("Global settings");
            auto& params = context().config().rendering.postFX.screenSpaceShadows;
            constexpr U8 minSamples = ScreenSpaceShadows::MIN_SAMPLE_COUNT;
            constexpr U8 maxSamples = ScreenSpaceShadows::MAX_SAMPLE_COUNT;
            constexpr U8 minRays = ScreenSpaceShadows::MIN_RAY_COUNT;
            constexpr U8 maxRays = ScreenSpaceShadows::MAX_RAY_COUNT;
            bool dirty = ImGui::SliderScalar("Rays", ImGuiDataType_U8, &params.rayCount, &minRays, &maxRays);
            dirty |= ImGui::SliderScalar("Samples per ray", ImGuiDataType_U8, &params.sampleCount, &minSamples, &maxSamples);
            dirty |= ImGui::SliderFloat("Strength", &params.strength, 0.f, 1.f);
            dirty |= ImGui::SliderFloat("Reach (m)", &params.reach, 0.01f, 5.f);
            dirty |= ImGui::SliderFloat("Thickness (m)", &params.thickness, 0.005f, 1.f, "%.3f");
            dirty |= ImGui::SliderFloat("Fade distance (m)", &params.fadeDistance, 1.f, 200.f);
            if (dirty)
            {
                context().config().changed(true);
            }
            ImGui::PopID();
        }

        if (ImGui::CollapsingHeader("SS Reflections"))
        {
            checkBox(FilterType::FILTER_SS_REFLECTIONS);

            auto& params = context().config().rendering.postFX.ssr;
            F32& maxDistance = params.maxDistance;
            F32& jitterAmount = params.jitterAmount;
            F32& stride = params.stride;
            F32& zThickness = params.zThickness;
            F32& strideZCutoff = params.strideZCutoff;
            F32& screenEdgeFadeStart = params.screenEdgeFadeStart;
            F32& eyeFadeStart = params.eyeFadeStart;
            F32& eyeFadeEnd = params.eyeFadeEnd;
            U16& maxSteps = params.maxSteps;
            U8&  binarySearchIterations = params.binarySearchIterations;

            bool dirty = false;
            if (ImGui::SliderFloat("Max Distance", &maxDistance, 0.01f, 5000.0f))
            {
                dirty = true;
            }
            if (ImGui::SliderFloat("Jitter Amount", &jitterAmount, 0.01f, 10.0f))
            {
                dirty = true;
            }
            if (ImGui::SliderFloat("Stride", &stride, 1.0f, maxSteps))
            {
                dirty = true;
            }
            if (ImGui::SliderFloat("Z Thickness", &zThickness, 0.01f, 10.0f))
            {
                dirty = true;
            }
            if (ImGui::SliderFloat("Strode Z Cutoff", &strideZCutoff, 0.01f, 1000.0f))
            {
                dirty = true;
            }
            if (ImGui::SliderFloat("Screen Edge Fade Start", &screenEdgeFadeStart, 0.01f, 1.0f))
            {
                dirty = true;
            }
            if (ImGui::SliderFloat("Eye fade start", &eyeFadeStart, 0.01f, 1.0f))
            {
                dirty = true;
            }
            if (ImGui::SliderFloat("Eye fade end", &eyeFadeEnd, eyeFadeStart, 1.0f))
            {
                dirty = true;
            }

            constexpr U16 stepsMin = 1u; 
            constexpr U16 stepsMax = 1 << 15;

            if (ImGui::SliderScalar("Max Steps", ImGuiDataType_U16, &maxSteps, &stepsMin, &stepsMax))
            {
                dirty = true;
            } 
            constexpr U8 iterMin = 1u;
            constexpr U8 iterMax = 1 << 7;
            if (ImGui::SliderScalar("Binary Search Iterations", ImGuiDataType_U8, &binarySearchIterations, &iterMin, &iterMax))
            {
                dirty = true;
            }

            if (dirty)
            {
                PreRenderOperator* op = batch.getOperator(FilterType::FILTER_SS_REFLECTIONS);
                static_cast<SSRPreRenderOperator&>(*op).parametersChanged();
                context().config().changed(true);
            }
        }

        if (ImGui::CollapsingHeader("Volumetric Scattering"))
        {
            checkBox(FilterType::FILTER_VOLUMETRIC_SCATTERING);
            ImGui::TextDisabled("Directional Light or Spot Light > Volumetric Scattering");
            ImGui::TextDisabled("Medium: the scene fog's density and scatter (Fog Settings)");

            auto& params = context().config().rendering.postFX.volumetricScattering;

            ImGui::PushID("VolumetricScattering");
            bool dirty = false;
            dirty = ImGui::SliderFloat("Anisotropy (g)", &params.anisotropy, -VolumetricScattering::MAX_ANISOTROPY, VolumetricScattering::MAX_ANISOTROPY) || dirty;
            dirty = ImGui::SliderFloat("Intensity", &params.intensity, 0.f, 10.f) || dirty;
            dirty = ImGui::SliderFloat("Max Distance", &params.maxDistance, VolumetricScattering::MIN_MAX_DISTANCE, 2000.f) || dirty;
            dirty = ImGui::SliderScalar("Samples", ImGuiDataType_U8, &params.sampleCount, &VolumetricScattering::MIN_SAMPLE_COUNT, &VolumetricScattering::MAX_SAMPLE_COUNT) || dirty;

            constexpr const char* resolutionLabels[] = { "Full", "Half", "Quarter" };
            I32 resolutionIndex = params.resolutionScale <= 1u ? 0 : params.resolutionScale <= 2u ? 1 : 2;
            if (ImGui::Combo("Resolution", &resolutionIndex, resolutionLabels, 3))
            {
                params.resolutionScale = to_U8(1u << resolutionIndex);
                dirty = true;
            }

            dirty = ImGui::Checkbox("Temporal accumulation", &params.temporal) || dirty;
            ImGui::PopID();

            if (dirty)
            {
                PreRenderOperator* op = batch.getOperator(FilterType::FILTER_VOLUMETRIC_SCATTERING);
                static_cast<VolumetricScatterPreRenderOperator&>(*op).parametersChanged();
                context().config().changed(true);
            }
        }

        if (ImGui::CollapsingHeader("Depth of Field"))
        {
            checkBox(FilterType::FILTER_DEPTH_OF_FIELD);

            auto& params = context().config().rendering.postFX.dof;
           
            bool dirty = false;
            F32& focalLength = params.focalLength;
            if (ImGui::SliderFloat("Focal Length (mm)", &focalLength, 0.0f, 100.0f))
            {
                dirty = true;
            }

            I32 crtStop = to_I32(TypeUtil::StringToFStops(params.fStop));
            const char* crtStopName = params.fStop.c_str();
            if (ImGui::SliderInt("FStop", &crtStop, 0, to_base(FStops::COUNT) - 1, crtStopName))
            {
                params.fStop = TypeUtil::FStopsToString(static_cast<FStops>(crtStop));
                dirty = true;
            }

            bool& autoFocus = params.autoFocus;
            if (ImGui::Checkbox("Auto Focus", &autoFocus))
            {
                dirty = true;
            }

            if (autoFocus)
            {
                ImGui::BeginDisabled();
            }
            F32& focalDepth = params.focalDepth;
            if (ImGui::SliderFloat("Focal Depth (m)", &focalDepth, 0.0f, 100.0f))
            {
                dirty = true;
            }
            float2& focalPosition = params.focalPoint;
            if (ImGui::SliderFloat2("Focal Position", focalPosition._v, 0.0f, 1.0f))
            {
                dirty = true;
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Position of focused point on screen (0.0,0.0 - left lower corner, 1.0,1.0 - upper right)");
            }
            if (autoFocus)
            {
                ImGui::EndDisabled();
            }

            bool& manualdof = params.manualdof;
            if (ImGui::Checkbox("Manual dof calculation", &manualdof))
            {
                dirty = true;
            }
            if (!manualdof)
            {
                ImGui::BeginDisabled();
            }
            F32& ndofstart = params.ndofstart;
            if (ImGui::SliderFloat("Near dof blur start", &ndofstart, 0.0f, 100.0f))
            {
                dirty = true;
            }
            F32& ndofdist = params.ndofdist;
            if (ImGui::SliderFloat("Near dof blur falloff distance", &ndofdist, 0.0f, 100.0f))
            {
                dirty = true;
            }
            F32& fdofstart = params.fdofstart;
            if (ImGui::SliderFloat("Far dof blur start", &fdofstart, 0.0f, 100.0f))
            {
                dirty = true;
            }
            F32& fdofdist = params.fdofdist;
            if (ImGui::SliderFloat("Far dof blur falloff distance", &fdofdist, 0.0f, 100.0f))
            {
                dirty = true;
            }
            if (!manualdof)
            {
                ImGui::EndDisabled();
            }
            bool& vignetting = params.vignetting;
            if (ImGui::Checkbox("Use optical lens vignetting", &vignetting))
            {
                dirty = true;
            }
            if (!vignetting)
            {
                ImGui::BeginDisabled();
            }
            F32& vignout = params.vignout;
            if (ImGui::SliderFloat("Vignetting outer border", &vignout, 0.0f, 100.0f))
            {
                dirty = true;
            }
            F32& vignin = params.vignin;
            if (ImGui::SliderFloat("Vignetting inner border", &vignin, 0.0f, 100.0f))
            {
                dirty = true;
            }
            if (!vignetting)
            {
                ImGui::EndDisabled();
            }
          
            bool& debugFocus = params.debugFocus;
            if (ImGui::Checkbox("Show debug focus point and focal range", &debugFocus))
            {
                dirty = true;
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("red = focal point, green = focal range");
            }
 
            if (dirty)
            {
                PreRenderOperator* op = batch.getOperator(FilterType::FILTER_DEPTH_OF_FIELD);
                DoFPreRenderOperator& dofOp = static_cast<DoFPreRenderOperator&>(*op);
                dofOp.parametersChanged();
                context().config().changed(true);
            }
        }

        if (ImGui::CollapsingHeader("Bloom"))
        {
            checkBox(FilterType::FILTER_BLOOM);
            PreRenderOperator* op = batch.getOperator(FilterType::FILTER_BLOOM);
            BloomPreRenderOperator& bloomOp = static_cast<BloomPreRenderOperator&>(*op);
            F32 radius = bloomOp.filterRadius();
            if (ImGui::SliderFloat("Filter Radius", &radius, 0.001f, 0.999f))
            {
                bloomOp.filterRadius(radius);
            } 
            F32 strength = bloomOp.strength();
            if (ImGui::SliderFloat("Strength", &strength, 0.001f, 0.999f))
            {
                bloomOp.strength(strength);
            }
            bool useThreshold = bloomOp.useThreshold();
            if (ImGui::Checkbox("Use thresholding", &useThreshold))
            {
                bloomOp.useThreshold(useThreshold);
            }
            if (!useThreshold)
            {
                ImGui::BeginDisabled();
            }
            F32 threshold = bloomOp.threshold();
            if (ImGui::SliderFloat("Threshold", &threshold, 0.001f, 15.f))
            {
                bloomOp.threshold(threshold);
            }
            F32 knee = bloomOp.knee();
            if (ImGui::SliderFloat("Knee", &knee, 0.001f, 1.f))
            {
                bloomOp.knee(knee);
            }
            if (!useThreshold)
            {
                ImGui::EndDisabled();
            }
        }

        if (ImGui::CollapsingHeader("God Rays"))
        {
            checkBox(FilterType::FILTER_GOD_RAYS);
            PreRenderOperator* op = batch.getOperator(FilterType::FILTER_GOD_RAYS);
            GodRaysPreRenderOperator& godRaysOp = static_cast<GodRaysPreRenderOperator&>(*op);
            F32 density = godRaysOp.density();
            if (ImGui::SliderFloat("Density", &density, 0.01f, 1.f))
            {
                godRaysOp.density(density);
            }
            F32 decay = godRaysOp.decay();
            if (ImGui::SliderFloat("Decay", &decay, 0.5f, 1.f))
            {
                godRaysOp.decay(decay);
            }
            F32 weight = godRaysOp.weight();
            if (ImGui::SliderFloat("Weight", &weight, 0.01f, 1.f))
            {
                godRaysOp.weight(weight);
            }
            F32 exposure = godRaysOp.exposure();
            if (ImGui::SliderFloat("Exposure", &exposure, 0.01f, 1.f))
            {
                godRaysOp.exposure(exposure);
            }
            U8 samples = godRaysOp.sampleCount();
            constexpr U8 minSamples = 8u, maxSamples = 128u;
            if (ImGui::SliderScalar("Sample Count", ImGuiDataType_U8, &samples, &minSamples, &maxSamples))
            {
                godRaysOp.sampleCount(samples);
            }
        }

        if (ImGui::CollapsingHeader("Motion Blur"))
        {
            checkBox(FilterType::FILTER_MOTION_BLUR);
            PreRenderOperator* op = batch.getOperator(FilterType::FILTER_MOTION_BLUR);
            MotionBlurPreRenderOperator& blurOP = static_cast<MotionBlurPreRenderOperator&>(*op);
            F32& velocity = _context.config().rendering.postFX.motionBlur.velocityScale;
            if (ImGui::SliderFloat("Veclocity Scale", &velocity, 0.01f, 3.0f))
            {
                blurOP.parametersChanged();
                _context.config().changed(true);
            }
            U8 samples = blurOP.maxSamples(); constexpr U8 min = 1u, max = 16u;
            if (ImGui::SliderScalar("Max Samples", ImGuiDataType_U8, &samples, &min, &max))
            {
                blurOP.maxSamples(samples);
            }
        }

        if (ImGui::CollapsingHeader("Tone Mapping"))
        {
            Scene* scene = _context.kernel().projectManager()->activeProject()->getActiveScene();
            auto& settings = scene->state()->renderState().toneMapSettings();
            ImGui::SeparatorText( "Scene overrides" );
            ImGui::PushID( scene );
            if ( DrawToneMapOverrides( _context.config(), settings ) )
            {
                Attorney::EditorGeneralWidget::registerUnsavedSceneChanges( _context.editor() );
            }
            ImGui::PopID();

            if ( ImGui::TreeNode( "Global settings" ) )
            {
                auto& global = _context.config().rendering.postFX.toneMap;
                I32 function = to_I32( ResolveToneMap( _context.config(), {} )._function );
                bool dirty = ImGui::Combo( "Function", &function, Names::toneMapFunctions, to_I32( ToneMapFunction::COUNT ) );
                if ( dirty )
                {
                    global.mappingFunction = Names::toneMapFunctions[function];
                }
                dirty |= ImGui::SliderFloat( "Manual exposure", &global.manualExposureFactor, 0.01f, 100.f );
                dirty |= ImGui::Checkbox( "Adaptive exposure", &global.adaptive );
                dirty |= ImGui::SliderFloat( "Min Log Luminance", &global.minLogLuminance, Config::ColourGrading::LOWEST_MIN_LOG_LUMINANCE, Config::ColourGrading::HIGHEST_MIN_LOG_LUMINANCE );
                dirty |= ImGui::SliderFloat( "Max Log Luminance", &global.maxLogLuminance, 0.f, 16.f );
                dirty |= ImGui::SliderFloat( "Tau", &global.tau, 0.1f, 2.f );

                using namespace Config::ColourGrading;
                auto& grading = global.grading;
                ImGui::SeparatorText( "Colour grading" );
                dirty |= ClampedSlider( "Temperature", grading.temperature, -MAX_WHITE_BALANCE, MAX_WHITE_BALANCE );
                dirty |= ClampedSlider( "Tint", grading.tint, -MAX_WHITE_BALANCE, MAX_WHITE_BALANCE );
                dirty |= ClampedSlider( "Exposure offset", grading.exposureOffset, -MAX_EXPOSURE_OFFSET, MAX_EXPOSURE_OFFSET );
                dirty |= ClampedSlider( "Contrast", grading.contrast, MIN_CONTRAST, MAX_CONTRAST );
                dirty |= ClampedSlider( "Saturation", grading.saturation, 0.f, MAX_SATURATION );
                dirty |= ClampedSlider( "Vibrance", grading.vibrance, -MAX_VIBRANCE, MAX_VIBRANCE );
                dirty |= ClampedSlider( "Lift", grading.lift, MIN_LIFT, MAX_LIFT );
                dirty |= ClampedSlider( "Gamma", grading.gamma, MIN_GAMMA, MAX_GAMMA );
                dirty |= ClampedSlider( "Gain", grading.gain, MIN_GAIN, MAX_GAIN );
                if ( dirty )
                {
                    _context.config().changed( true );
                }
                ImGui::TreePop();
            }

            const bool adaptiveExposure = ResolveToneMap( _context.config(), settings )._adaptive;
            ImGui::BeginDisabled( !adaptiveExposure );
            static I32 exposureRefreshFrameCount = 1;
            static F32 exposure = 1.0f;
            if (adaptiveExposure && --exposureRefreshFrameCount == 0)
            {
                exposure = batch.adaptiveExposureValue();
                exposureRefreshFrameCount = g_exposureRefreshFrameCount;
            }

            ImGui::Text("Current exposure value: %5.2f", exposure);
            I32 id = 32132131;
            if (PreviewTextureButton(id, batch.luminanceTex(), false))
            {
                _previewTexture = batch.luminanceTex();
            }
            ImGui::EndDisabled();
        }

        if (ImGui::CollapsingHeader("Test Effects"))
        {
            checkBox(FilterType::FILTER_NOISE, PostFX::FilterName(FilterType::FILTER_NOISE), true);
            checkBox(FilterType::FILTER_VIGNETTE, PostFX::FilterName(FilterType::FILTER_VIGNETTE), true);
            checkBox(FilterType::FILTER_UNDERWATER, PostFX::FilterName(FilterType::FILTER_UNDERWATER), true);
            checkBox(FilterType::FILTER_LUT_CORECTION, PostFX::FilterName(FilterType::FILTER_LUT_CORECTION), true);
        }

        if (_previewTexture != INVALID_HANDLE<Texture>)
        {
            const string modalName = Util::StringFormat( "Image Preview: {}", Get( _previewTexture )->resourceName() );
            if (Attorney::EditorGeneralWidget::modalTextureView(_context.editor(), modalName, _previewTexture, float2(512, 512), true, false))
            {
                _previewTexture = INVALID_HANDLE<Texture>;
            }
        }
    }

} //namespace Divide
