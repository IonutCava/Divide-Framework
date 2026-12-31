// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/PostFXWindow.h"


#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Editor/Headers/Editor.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"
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
            ImGui::SetTooltip("%s", Util::StringFormat(LOCALE_TEXT("EDITOR_POSTFX_PREVIEW_TEXTURE_TIP"), Get(tex)->assetName()).c_str());
        }
        if (readOnly)
        {
            ImGui::EndDisabled();
        }
        ImGui::PopID();
        return ret;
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

    /// Sliders that also clamp typed values, so a control never stores a value outside its limits.
    bool ClampedSlider( const char* label, F32& valueInOut, const F32 min, const F32 max )
    {
        return Util::SliderFloat( label,                           //label
                                  &valueInOut,                     //v
                                  min,                             //v_min
                                  max,                             //v_max
                                  "%.3f",                          //format
                                  ImGuiSliderFlags_AlwaysClamp );  //flags
    }

    bool ClampedSlider( const char* label, float3& valueInOut, const F32 min, const F32 max )
    {
        return Util::SliderFloat3( label,                           //label
                                   valueInOut._v,                   //v
                                   min,                             //v_min
                                   max,                             //v_max
                                   "%.3f",                          //format
                                   ImGuiSliderFlags_AlwaysClamp );  //flags
    }

    bool DrawScreenSpaceShadowOverrides( const Configuration& config, SceneScreenSpaceShadowSettings& settings )
    {
        const SceneScreenSpaceShadowSettings previous = settings;
        const auto& global = config.rendering.postFX.screenSpaceShadows;
        ImGui::TextWrapped( "%s", LOCALE_TEXT( "EDITOR_POSTFX_INHERIT_HINT" ) );

        BeginSceneOverride( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_SS_SHADOWS_STRENGTH" ), "Strength" ).c_str(), settings._strength, global.strength );
        F32 strength = settings._strength.value_or( global.strength );
        if ( ClampedSlider( "##sceneStrength", strength, 0.f, 1.f ) )
        {
            settings._strength = strength;
        }
        ImGui::EndDisabled();

        BeginSceneOverride( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_SS_SHADOWS_REACH" ), "Reach (m)" ).c_str(), settings._reach, global.reach );
        F32 reach = settings._reach.value_or( global.reach );
        if ( ClampedSlider( "##sceneReach", reach, 0.01f, 5.f ) )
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
        ImGui::TextWrapped( "%s", LOCALE_TEXT( "EDITOR_POSTFX_INHERIT_HINT" ) );

        BeginSceneOverride( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_FUNCTION" ), "Function" ).c_str(), settings._function, inherited._function );
        I32 function = to_I32( settings._function.value_or( inherited._function ) );
        if ( Util::Combo( "##sceneFunction", &function, Names::toneMapFunctions, to_I32( ToneMapFunction::COUNT ) ) )
        {
            settings._function = static_cast<ToneMapFunction>( function );
        }
        ImGui::EndDisabled();

        BeginSceneOverride( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_MANUAL_FACTOR" ), "Manual factor" ).c_str(), settings._manualExposureFactor, global.manualExposureFactor );
        F32 manual = settings._manualExposureFactor.value_or( global.manualExposureFactor );
        constexpr F32 MIN_FACTOR = 0.01f;
        constexpr F32 MAX_FACTOR = 100.f;
        if ( Util::DragScalar( "##sceneManual",                 //label
                               ImGuiDataType_Float,             //dataType
                               &manual,                         //data
                               0.01f,                           //speed
                               &MIN_FACTOR,                     //min
                               &MAX_FACTOR,                     //max
                               "%.3f",                          //format
                               ImGuiSliderFlags_AlwaysClamp ) ) //flags
        {
            settings._manualExposureFactor = manual;
        }
        ImGui::EndDisabled();

        BeginSceneOverride( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_ADAPTIVE_EXPOSURE" ), "Adaptive exposure" ).c_str(), settings._adaptive, global.adaptive );
        bool adaptive = settings._adaptive.value_or( global.adaptive );
        if ( ImGui::Checkbox( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_COMMON_ENABLED" ), "sceneAdaptive" ).c_str(), &adaptive ) )
        {
            settings._adaptive = adaptive;
        }
        ImGui::EndDisabled();

        ImGui::SeparatorText( LOCALE_TEXT( "EDITOR_POSTFX_COLOUR_GRADING_OVERRIDES" ) );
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
            overrideValue( LOCALE_TEXT( "EDITOR_POSTFX_TEMPERATURE" ), grading._temperature, fallback._temperature, -MAX_WHITE_BALANCE, MAX_WHITE_BALANCE );
            overrideValue( LOCALE_TEXT( "EDITOR_POSTFX_TINT" ), grading._tint, fallback._tint, -MAX_WHITE_BALANCE, MAX_WHITE_BALANCE );
            overrideValue( LOCALE_TEXT( "EDITOR_POSTFX_EXPOSURE_OFFSET" ), grading._exposureOffset, fallback._exposureOffset, -MAX_EXPOSURE_OFFSET, MAX_EXPOSURE_OFFSET );
            overrideValue( LOCALE_TEXT( "EDITOR_POSTFX_CONTRAST" ), grading._contrast, fallback._contrast, MIN_CONTRAST, MAX_CONTRAST );
            overrideValue( LOCALE_TEXT( "EDITOR_POSTFX_SATURATION" ), grading._saturation, fallback._saturation, 0.f, MAX_SATURATION );
            overrideValue( LOCALE_TEXT( "EDITOR_POSTFX_VIBRANCE" ), grading._vibrance, fallback._vibrance, -MAX_VIBRANCE, MAX_VIBRANCE );
            overrideColour( LOCALE_TEXT( "EDITOR_POSTFX_LIFT" ), grading._lift, fallback._lift, MIN_LIFT, MAX_LIFT );
            overrideColour( LOCALE_TEXT( "EDITOR_POSTFX_GAMMA" ), grading._gamma, fallback._gamma, MIN_GAMMA, MAX_GAMMA );
            overrideColour( LOCALE_TEXT( "EDITOR_POSTFX_GAIN" ), grading._gain, fallback._gain, MIN_GAIN, MAX_GAIN );
            ImGui::PopID();
        };
        overrideValue( LOCALE_TEXT( "EDITOR_POSTFX_DAY_MIN_LOG_LUMINANCE" ), settings._minLogLuminance, global.minLogLuminance, LOWEST_MIN_LOG_LUMINANCE, HIGHEST_MIN_LOG_LUMINANCE );
        overrideGrading( "day", settings._grading, inherited._grading );
        if ( ImGui::TreeNode( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_NIGHT_GRADING" ), "Night" ).c_str() ) )
        {
            ImGui::TextWrapped( "%s", LOCALE_TEXT( "EDITOR_POSTFX_NIGHT_GRADING_HINT" ) );
            overrideGrading( "night", settings._nightGrading, ResolveToneMap( config, settings )._grading );
            ImGui::TreePop();
        }

        ImGui::BeginDisabled( settings == SceneToneMapSettings{} );
        if ( ImGui::Button( LOCALE_TEXT( "EDITOR_POSTFX_CLEAR_SCENE_OVERRIDES" ) ) )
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

        const auto checkBox = [this](const FilterType filter, const char* label = nullptr, const bool overrideScene = false)
        {
            bool filterEnabled = _postFX.getFilterState(filter);
            ImGui::PushID(to_base(filter));
            if (ImGui::Checkbox(label != nullptr ? label : LOCALE_TEXT("EDITOR_COMMON_ENABLED"), &filterEnabled))
            {
                _postFX.setFilterState(filter, filterEnabled, overrideScene);
            }
            ImGui::PopID();
        };

        F32 edgeThreshold = batch.edgeDetectionThreshold();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_POSTFX_EDGE_THRESHOLD" ) ); ImGui::SameLine();

        ImGui::PushItemWidth(170);
        {
            if (Util::SliderFloat("##hidelabel", &edgeThreshold, 0.01f, 1.0f))
            {
                batch.edgeDetectionThreshold(edgeThreshold);
            }
        }
        ImGui::PopItemWidth();

        if (ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_FOG_SETTINGS" ), "Fog Settings" ).c_str() ))
        {
            bool sceneChanged = false;
            auto& projectManager = context().kernel().projectManager();
            Scene* activeScene = projectManager->activeProject()->getActiveScene();
            auto& activeSceneState = activeScene->state();
            bool fogEnabled = context().config().rendering.enableFog;
            if (ImGui::Checkbox( LOCALE_TEXT( "EDITOR_COMMON_ENABLED" ), &fogEnabled ))
            {
                context().config().rendering.enableFog = fogEnabled;
                context().config().changed(true);
                sceneChanged = true;
            }
            {
                F32 fogDensity = activeSceneState->renderState().fogDetails()._colourAndDensity.a;
                // No clamp: the shader uses any density above epsilon, and AlwaysClamp's 0.0001 minimum
                // would raise a typed 0, which turns height fog off.
                if ( Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_FOG_DENSITY" ), &fogDensity, 0.0001f, 0.25f, "%.6f" ) )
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
                if ( Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_FOG_SCATTER" ), //label
                                        &fogScatter,      //value
                                        0.f,              //min
                                        1.f,              //max
                                        "%.6f",           //format
                                        SCATTER_FLAGS ) ) //flags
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
                tempField._name = LOCALE_TEXT( "EDITOR_POSTFX_FOG_COLOUR" );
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
                if ( Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_FOG_SUN_GLOW" ), //label
                                        &sunGlow,                                    //value
                                        0.f,                                         //min
                                        2.f,                                         //max
                                        "%.2f",                                      //format
                                        ImGuiSliderFlags_AlwaysClamp )               //flags
                     && std::isfinite( sunGlow ) )
                {
                    activeSceneState->renderState().fogSunGlow( sunGlow );
                    sceneChanged = true;
                }
            }
            {
                SceneRenderState& renderState = activeSceneState->renderState();
                bool hasNightColour = renderState.nightFogColour().has_value();
                if ( ImGui::Checkbox( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_NIGHT_FOG_OWN_COLOUR" ), "Own colour at night" ).c_str(), &hasNightColour ) )
                {
                    const FColour3 dayColour = renderState.fogDetails()._colourAndDensity.rgb;
                    renderState.nightFogColour( hasNightColour ? std::optional<FColour3>{ dayColour } : std::nullopt );
                    sceneChanged = true;
                }
                if ( hasNightColour )
                {
                    FColour3 nightColour = *renderState.nightFogColour();
                    EditorComponentField tempField = {};
                    tempField._name = LOCALE_TEXT( "EDITOR_POSTFX_NIGHT_FOG_COLOUR" );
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

        if (ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_SS_ANTIALIASING" ), "SS Antialiasing" ).c_str() ))
        {
            PreRenderOperator* op = batch.getOperator(FilterType::FILTER_SS_ANTIALIASING);
            PostAAPreRenderOperator& aaOp = static_cast<PostAAPreRenderOperator&>(*op);
            I32 level = to_I32(aaOp.postAAQualityLevel());

            ImGui::PushItemWidth(175);
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_POSTFX_QUALITY_LEVEL" ) ); ImGui::SameLine();
                ImGui::PushID("quality_level_slider");
                if (Util::SliderInt("##hidelabel", &level, 0, to_I32(PostAAPreRenderOperator::MaxQualityLevel(aaOp.useSMAA()))))
                {
                    aaOp.postAAQualityLevel(to_U8(level));
                }
                ImGui::PopID();
            }
            ImGui::PopItemWidth();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_POSTFX_METHOD" ) ); ImGui::SameLine();
            static I32 selection = _postFX.getFilterState(FilterType::FILTER_SS_ANTIALIASING) ? (aaOp.useSMAA() ? 0 : 1) : 2;
            const bool a = ImGui::RadioButton("SMAA", &selection, 0); ImGui::SameLine();
            const bool b = ImGui::RadioButton("FXAA", &selection, 1); ImGui::SameLine();
            const bool c = ImGui::RadioButton( LOCALE_TEXT( "EDITOR_POSTFX_METHOD_NONE" ), &selection, 2 );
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

        if (ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_SSAO" ), "SS Ambient Occlusion" ).c_str() ))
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

            if (ImGui::Checkbox( LOCALE_TEXT( "EDITOR_POSTFX_SSAO_HALF_RES" ), &halfRes ))
            {
                ssaoOp.genHalfRes(halfRes);
            }
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSAO_RADIUS" ), &radius, 0.01f, 50.0f ))
            {
                ssaoOp.radius(radius);
            }
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSAO_POWER" ), &power, 1.0f, 10.0f ))
            {
                ssaoOp.power(power);
            }
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSAO_BIAS" ), &bias, 0.001f, 0.99f ))
            {
                ssaoOp.bias(bias);
            }
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSAO_MAX_RANGE" ), &range, 0.001f, 100.f ))
            {
                ssaoOp.maxRange(range * 0.01f);
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_POSTFX_SSAO_MAX_RANGE_TIP" ) );
            }
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSAO_FADE_START" ), &fade, 0.001f, 100.f ))
            {
                ssaoOp.fadeStart(fade * 0.01f);
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_POSTFX_SSAO_FADE_START_TIP" ) );
            }
            bool blur = ssaoOp.blurResults();
            if (ImGui::Checkbox( LOCALE_TEXT( "EDITOR_POSTFX_SSAO_BLUR_RESULTS" ), &blur ))
            {
                ssaoOp.blurResults(blur);
            }
            if (!blur)
            {
                ImGui::BeginDisabled();
            }
            F32 blurThreshold = ssaoOp.blurThreshold();
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSAO_BLUR_THRESHOLD" ), &blurThreshold, 0.001f, 0.999f ))
            {
                ssaoOp.blurThreshold(blurThreshold);
            }
            F32 blurSharpness = ssaoOp.blurSharpness();
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSAO_BLUR_SHARPNESS" ), &blurSharpness, 0.001f, 128.0f ))
            {
                ssaoOp.blurSharpness(blurSharpness);
            }
            I32 kernelSize = ssaoOp.blurKernelSize();
            if (Util::SliderInt( LOCALE_TEXT( "EDITOR_POSTFX_SSAO_BLUR_KERNEL_SIZE" ), &kernelSize, 0, 16 ))
            {
                ssaoOp.blurKernelSize(kernelSize);
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_POSTFX_SSAO_BLUR_KERNEL_TIP" ) );
            }
            if (!blur)
            {
                ImGui::EndDisabled();
            }
            ImGui::Text( LOCALE_TEXT( "EDITOR_POSTFX_SSAO_SAMPLE_COUNT" ), ssaoOp.sampleCount() );
        }

        if (ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_SS_SHADOWS" ), "SS Sun Shadows" ).c_str() ))
        {
            ImGui::PushID("SunShadows");
            checkBox(FilterType::FILTER_SS_SHADOWS);

            Scene* scene = _context.kernel().projectManager()->activeProject()->getActiveScene();
            ImGui::SeparatorText( LOCALE_TEXT( "EDITOR_POSTFX_SCENE_OVERRIDES" ) );
            // The global sliders below share these labels
            ImGui::PushID("Scene");
            if (DrawScreenSpaceShadowOverrides(context().config(), scene->state()->renderState().screenSpaceShadowSettings()))
            {
                Attorney::EditorGeneralWidget::registerUnsavedSceneChanges(_context.editor());
            }
            ImGui::PopID();

            ImGui::SeparatorText( LOCALE_TEXT( "EDITOR_POSTFX_GLOBAL_SETTINGS" ) );
            auto& params = context().config().rendering.postFX.screenSpaceShadows;
            constexpr U8 minSamples = ScreenSpaceShadows::MIN_SAMPLE_COUNT;
            constexpr U8 maxSamples = ScreenSpaceShadows::MAX_SAMPLE_COUNT;
            constexpr U8 minRays = ScreenSpaceShadows::MIN_RAY_COUNT;
            constexpr U8 maxRays = ScreenSpaceShadows::MAX_RAY_COUNT;
            bool dirty = Util::SliderScalar( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_SS_SHADOWS_RAYS" ), "Rays" ).c_str(), ImGuiDataType_U8, &params.rayCount, &minRays, &maxRays );
            dirty |= Util::SliderScalar( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_SS_SHADOWS_SAMPLES" ), "Samples per ray" ).c_str(), ImGuiDataType_U8, &params.sampleCount, &minSamples, &maxSamples );
            dirty |= Util::SliderFloat( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_SS_SHADOWS_STRENGTH" ), "Strength" ).c_str(), &params.strength, 0.f, 1.f );
            dirty |= Util::SliderFloat( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_SS_SHADOWS_REACH" ), "Reach (m)" ).c_str(), &params.reach, 0.01f, 5.f );
            dirty |= Util::SliderFloat( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_SS_SHADOWS_THICKNESS" ), "Thickness (m)" ).c_str(), &params.thickness, 0.005f, 1.f, "%.3f" );
            dirty |= Util::SliderFloat( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_SS_SHADOWS_FADE_DISTANCE" ), "Fade distance (m)" ).c_str(), &params.fadeDistance, 1.f, 200.f );
            if (dirty)
            {
                context().config().changed(true);
            }
            ImGui::PopID();
        }

        if (ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_SSR" ), "SS Reflections" ).c_str() ))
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
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_MAX_DISTANCE" ), &maxDistance, 0.01f, 5000.0f ))
            {
                dirty = true;
            }
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSR_JITTER" ), &jitterAmount, 0.01f, 10.0f ))
            {
                dirty = true;
            }
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSR_STRIDE" ), &stride, 1.0f, maxSteps ))
            {
                dirty = true;
            }
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSR_Z_THICKNESS" ), &zThickness, 0.01f, 10.0f ))
            {
                dirty = true;
            }
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSR_STRIDE_Z_CUTOFF" ), &strideZCutoff, 0.01f, 1000.0f ))
            {
                dirty = true;
            }
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSR_EDGE_FADE" ), &screenEdgeFadeStart, 0.01f, 1.0f ))
            {
                dirty = true;
            }
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSR_EYE_FADE_START" ), &eyeFadeStart, 0.01f, 1.0f ))
            {
                dirty = true;
            }
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_SSR_EYE_FADE_END" ), &eyeFadeEnd, eyeFadeStart, 1.0f ))
            {
                dirty = true;
            }

            constexpr U16 stepsMin = 1u; 
            constexpr U16 stepsMax = 1 << 15;

            if (Util::SliderScalar( LOCALE_TEXT( "EDITOR_POSTFX_SSR_MAX_STEPS" ), ImGuiDataType_U16, &maxSteps, &stepsMin, &stepsMax ))
            {
                dirty = true;
            } 
            constexpr U8 iterMin = 1u;
            constexpr U8 iterMax = 1 << 7;
            if (Util::SliderScalar( LOCALE_TEXT( "EDITOR_POSTFX_SSR_BINARY_SEARCH" ), ImGuiDataType_U8, &binarySearchIterations, &iterMin, &iterMax ))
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

        if (ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_HEAT_HAZE" ), "Heat Haze" ).c_str() ))
        {
            checkBox(FilterType::FILTER_HEAT_HAZE);
            ImGui::TextDisabled( "%s", LOCALE_TEXT( "EDITOR_POSTFX_HEAT_HAZE_HINT" ) );
        }

        if (ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_VOLUMETRIC" ), "Volumetric Scattering" ).c_str() ))
        {
            checkBox(FilterType::FILTER_VOLUMETRIC_SCATTERING);
            ImGui::TextDisabled( "%s", LOCALE_TEXT( "EDITOR_POSTFX_VOLUMETRIC_HINT1" ) );
            ImGui::TextDisabled( "%s", LOCALE_TEXT( "EDITOR_POSTFX_VOLUMETRIC_HINT2" ) );

            auto& params = context().config().rendering.postFX.volumetricScattering;

            ImGui::PushID("VolumetricScattering");
            bool dirty = false;
            dirty = Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_VOLUMETRIC_ANISOTROPY" ), &params.anisotropy, -VolumetricScattering::MAX_ANISOTROPY, VolumetricScattering::MAX_ANISOTROPY ) || dirty;
            dirty = Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_VOLUMETRIC_INTENSITY" ), &params.intensity, 0.f, 10.f ) || dirty;
            dirty = Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_MAX_DISTANCE" ), &params.maxDistance, VolumetricScattering::MIN_MAX_DISTANCE, 2000.f ) || dirty;
            dirty = Util::SliderScalar( LOCALE_TEXT( "EDITOR_POSTFX_VOLUMETRIC_SAMPLES" ), ImGuiDataType_U8, &params.sampleCount, &VolumetricScattering::MIN_SAMPLE_COUNT, &VolumetricScattering::MAX_SAMPLE_COUNT ) || dirty;

            const char* resolutionLabels[] =
            {
                LOCALE_TEXT( "EDITOR_POSTFX_RES_FULL" ),
                LOCALE_TEXT( "EDITOR_POSTFX_RES_HALF" ),
                LOCALE_TEXT( "EDITOR_POSTFX_RES_QUARTER" )
            };
            I32 resolutionIndex = params.resolutionScale <= 1u ? 0 : params.resolutionScale <= 2u ? 1 : 2;
            if (Util::Combo( LOCALE_TEXT( "EDITOR_POSTFX_VOLUMETRIC_RESOLUTION" ), &resolutionIndex, resolutionLabels, 3 ))
            {
                params.resolutionScale = to_U8(1u << resolutionIndex);
                dirty = true;
            }

            dirty = ImGui::Checkbox( LOCALE_TEXT( "EDITOR_POSTFX_TEMPORAL_ACCUM" ), &params.temporal ) || dirty;
            ImGui::PopID();

            if (dirty)
            {
                PreRenderOperator* op = batch.getOperator(FilterType::FILTER_VOLUMETRIC_SCATTERING);
                static_cast<VolumetricScatterPreRenderOperator&>(*op).parametersChanged();
                context().config().changed(true);
            }
        }

        if (ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_DOF" ), "Depth of Field" ).c_str() ))
        {
            checkBox(FilterType::FILTER_DEPTH_OF_FIELD);

            auto& params = context().config().rendering.postFX.dof;
           
            bool dirty = false;
            I32 blurType = to_I32( TypeUtil::StringToDepthOfFieldBlurType( params.blurType ) );
            if ( Util::Combo( LOCALE_TEXT( "EDITOR_POSTFX_DOF_BLUR_TYPE" ), &blurType, Names::depthOfFieldBlurType, to_I32( DepthOfFieldBlurType::COUNT ) ) )
            {
                params.blurType = Names::depthOfFieldBlurType[blurType];
                dirty = true;
            }
            const bool isBokeh = blurType == to_I32( DepthOfFieldBlurType::BOKEH );
            if ( isBokeh )
            {
                const auto shareSlider = [&dirty]( const char* label, F32& share )
                {
                    F32 value = share;
                    if ( Util::SliderFloat( label,                         //label
                                            &value,                        //value
                                            0.f,                           //min
                                            1.f,                           //max
                                            "%.3f",                        //format
                                            ImGuiSliderFlags_AlwaysClamp ) ) //flags
                    {
                        share = value;
                        dirty = true;
                    }
                };
                shareSlider( LOCALE_TEXT( "EDITOR_POSTFX_DOF_HIGHLIGHTS" ), params.highlights );
                shareSlider( LOCALE_TEXT( "EDITOR_POSTFX_DOF_DISC_RIM" ), params.discRim );
                shareSlider( LOCALE_TEXT( "EDITOR_POSTFX_DOF_CAT_EYE" ), params.catEye );

                const bool isRound = params.blades < DepthOfFieldBlur::MIN_BLADES;
                I32 blades = isRound ? DepthOfFieldBlur::MIN_BLADES - 1 : params.blades;
                if ( Util::SliderInt( LOCALE_TEXT( "EDITOR_POSTFX_DOF_APERTURE_BLADES" ), //label
                                      &blades,                                             //value
                                      DepthOfFieldBlur::MIN_BLADES - 1,                    //min
                                      DepthOfFieldBlur::MAX_BLADES,                        //max
                                      isRound ? LOCALE_TEXT( "EDITOR_POSTFX_DOF_ROUND" ) : "%d", //format
                                      ImGuiSliderFlags_AlwaysClamp ) )                     //flags
                {
                    params.blades = blades < DepthOfFieldBlur::MIN_BLADES ? U8{ 0u } : to_U8( blades );
                    dirty = true;
                }
            }

            F32& focalLength = params.focalLength;
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_DOF_FOCAL_LENGTH" ), &focalLength, 0.0f, 100.0f ))
            {
                dirty = true;
            }

            I32 crtStop = to_I32(TypeUtil::StringToFStops(params.fStop));
            const char* crtStopName = params.fStop.c_str();
            if (Util::SliderInt( LOCALE_TEXT( "EDITOR_POSTFX_DOF_FSTOP" ), &crtStop, 0, to_base(FStops::COUNT) - 1, crtStopName ))
            {
                params.fStop = TypeUtil::FStopsToString(static_cast<FStops>(crtStop));
                dirty = true;
            }

            bool& autoFocus = params.autoFocus;
            if (ImGui::Checkbox( LOCALE_TEXT( "EDITOR_POSTFX_DOF_AUTO_FOCUS" ), &autoFocus ))
            {
                dirty = true;
            }

            if (autoFocus)
            {
                ImGui::BeginDisabled();
            }
            F32& focalDepth = params.focalDepth;
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_DOF_FOCAL_DEPTH" ), &focalDepth, 0.0f, 100.0f ))
            {
                dirty = true;
            }
            float2& focalPosition = params.focalPoint;
            if (Util::SliderFloat2( LOCALE_TEXT( "EDITOR_POSTFX_DOF_FOCAL_POS" ), focalPosition._v, 0.0f, 1.0f ))
            {
                dirty = true;
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_POSTFX_DOF_FOCAL_POS_TIP" ) );
            }
            if (autoFocus)
            {
                ImGui::EndDisabled();
            }

            bool& manualdof = params.manualdof;
            if (ImGui::Checkbox( LOCALE_TEXT( "EDITOR_POSTFX_DOF_MANUAL" ), &manualdof ))
            {
                dirty = true;
            }
            if (!manualdof)
            {
                ImGui::BeginDisabled();
            }
            F32& ndofstart = params.ndofstart;
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_DOF_NEAR_START" ), &ndofstart, 0.0f, 100.0f ))
            {
                dirty = true;
            }
            F32& ndofdist = params.ndofdist;
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_DOF_NEAR_DIST" ), &ndofdist, 0.0f, 100.0f ))
            {
                dirty = true;
            }
            F32& fdofstart = params.fdofstart;
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_DOF_FAR_START" ), &fdofstart, 0.0f, 100.0f ))
            {
                dirty = true;
            }
            F32& fdofdist = params.fdofdist;
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_DOF_FAR_DIST" ), &fdofdist, 0.0f, 100.0f ))
            {
                dirty = true;
            }
            if (!manualdof)
            {
                ImGui::EndDisabled();
            }
            if ( isBokeh )
            {
                ImGui::BeginDisabled();
            }
            bool& vignetting = params.vignetting;
            if (ImGui::Checkbox( LOCALE_TEXT( "EDITOR_POSTFX_DOF_VIGNETTING" ), &vignetting ))
            {
                dirty = true;
            }
            if (!vignetting)
            {
                ImGui::BeginDisabled();
            }
            F32& vignout = params.vignout;
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_DOF_VIGNETTING_OUTER" ), &vignout, 0.0f, 100.0f ))
            {
                dirty = true;
            }
            F32& vignin = params.vignin;
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_DOF_VIGNETTING_INNER" ), &vignin, 0.0f, 100.0f ))
            {
                dirty = true;
            }
            if (!vignetting)
            {
                ImGui::EndDisabled();
            }
            if ( isBokeh )
            {
                ImGui::EndDisabled();
            }
          
            bool& debugFocus = params.debugFocus;
            if (ImGui::Checkbox( LOCALE_TEXT( "EDITOR_POSTFX_DOF_DEBUG_FOCUS" ), &debugFocus ))
            {
                dirty = true;
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_POSTFX_DOF_DEBUG_FOCUS_TIP" ) );
            }
 
            if (dirty)
            {
                PreRenderOperator* op = batch.getOperator(FilterType::FILTER_DEPTH_OF_FIELD);
                DoFPreRenderOperator& dofOp = static_cast<DoFPreRenderOperator&>(*op);
                dofOp.parametersChanged();
                context().config().changed(true);
            }
        }

        if (ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_BLOOM" ), "Bloom" ).c_str() ))
        {
            checkBox(FilterType::FILTER_BLOOM);
            PreRenderOperator* op = batch.getOperator(FilterType::FILTER_BLOOM);
            BloomPreRenderOperator& bloomOp = static_cast<BloomPreRenderOperator&>(*op);
            F32 radius = bloomOp.filterRadius();
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_BLOOM_FILTER_RADIUS" ), &radius, 0.001f, 0.999f ))
            {
                bloomOp.filterRadius(radius);
            } 
            F32 strength = bloomOp.strength();
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_BLOOM_STRENGTH" ), &strength, 0.001f, 0.999f ))
            {
                bloomOp.strength(strength);
            }
            bool useThreshold = bloomOp.useThreshold();
            if (ImGui::Checkbox( LOCALE_TEXT( "EDITOR_POSTFX_BLOOM_USE_THRESHOLD" ), &useThreshold ))
            {
                bloomOp.useThreshold(useThreshold);
            }
            if (!useThreshold)
            {
                ImGui::BeginDisabled();
            }
            F32 threshold = bloomOp.threshold();
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_BLOOM_THRESHOLD" ), &threshold, 0.001f, 15.f ))
            {
                bloomOp.threshold(threshold);
            }
            F32 knee = bloomOp.knee();
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_BLOOM_KNEE" ), &knee, 0.001f, 1.f ))
            {
                bloomOp.knee(knee);
            }
            if (!useThreshold)
            {
                ImGui::EndDisabled();
            }
        }

        if (ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_GOD_RAYS" ), "God Rays" ).c_str() ))
        {
            checkBox(FilterType::FILTER_GOD_RAYS);
            PreRenderOperator* op = batch.getOperator(FilterType::FILTER_GOD_RAYS);
            GodRaysPreRenderOperator& godRaysOp = static_cast<GodRaysPreRenderOperator&>(*op);
            F32 density = godRaysOp.density();
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_GOD_RAYS_DENSITY" ), &density, 0.01f, 1.f ))
            {
                godRaysOp.density(density);
            }
            F32 decay = godRaysOp.decay();
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_GOD_RAYS_DECAY" ), &decay, 0.5f, 1.f ))
            {
                godRaysOp.decay(decay);
            }
            F32 weight = godRaysOp.weight();
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_GOD_RAYS_WEIGHT" ), &weight, 0.01f, 1.f ))
            {
                godRaysOp.weight(weight);
            }
            F32 exposure = godRaysOp.exposure();
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_GOD_RAYS_EXPOSURE" ), &exposure, 0.01f, 1.f ))
            {
                godRaysOp.exposure(exposure);
            }
            U8 samples = godRaysOp.sampleCount();
            constexpr U8 minSamples = 8u, maxSamples = 128u;
            if (Util::SliderScalar( LOCALE_TEXT( "EDITOR_POSTFX_GOD_RAYS_SAMPLES" ), ImGuiDataType_U8, &samples, &minSamples, &maxSamples ))
            {
                godRaysOp.sampleCount(samples);
            }
        }

        if (ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_MOTION_BLUR" ), "Motion Blur" ).c_str() ))
        {
            checkBox(FilterType::FILTER_MOTION_BLUR);
            PreRenderOperator* op = batch.getOperator(FilterType::FILTER_MOTION_BLUR);
            MotionBlurPreRenderOperator& blurOP = static_cast<MotionBlurPreRenderOperator&>(*op);
            F32& velocity = _context.config().rendering.postFX.motionBlur.velocityScale;
            if (Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_MOTION_BLUR_VELOCITY" ), &velocity, 0.01f, 3.0f ))
            {
                blurOP.parametersChanged();
                _context.config().changed(true);
            }
            U8 samples = blurOP.maxSamples(); constexpr U8 min = 1u, max = 16u;
            if (Util::SliderScalar( LOCALE_TEXT( "EDITOR_POSTFX_MOTION_BLUR_MAX_SAMPLES" ), ImGuiDataType_U8, &samples, &min, &max ))
            {
                blurOP.maxSamples(samples);
            }
        }

        if (ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_TONE_MAPPING" ), "Tone Mapping" ).c_str() ))
        {
            Scene* scene = _context.kernel().projectManager()->activeProject()->getActiveScene();
            auto& settings = scene->state()->renderState().toneMapSettings();
            ImGui::SeparatorText( LOCALE_TEXT( "EDITOR_POSTFX_SCENE_OVERRIDES" ) );
            ImGui::PushID( scene );
            if ( DrawToneMapOverrides( _context.config(), settings ) )
            {
                Attorney::EditorGeneralWidget::registerUnsavedSceneChanges( _context.editor() );
            }
            ImGui::PopID();

            if ( ImGui::TreeNode( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_GLOBAL_SETTINGS" ), "Global settings" ).c_str() ) )
            {
                auto& global = _context.config().rendering.postFX.toneMap;
                I32 function = to_I32( ResolveToneMap( _context.config(), {} )._function );
                bool dirty = Util::Combo( LOCALE_TEXT( "EDITOR_POSTFX_FUNCTION" ), &function, Names::toneMapFunctions, to_I32( ToneMapFunction::COUNT ) );
                if ( dirty )
                {
                    global.mappingFunction = Names::toneMapFunctions[function];
                }
                dirty |= Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_MANUAL_EXPOSURE" ), &global.manualExposureFactor, 0.01f, 100.f );
                dirty |= ImGui::Checkbox( LOCALE_TEXT( "EDITOR_POSTFX_ADAPTIVE_EXPOSURE" ), &global.adaptive );
                dirty |= Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_MIN_LOG_LUMINANCE" ), &global.minLogLuminance, Config::ColourGrading::LOWEST_MIN_LOG_LUMINANCE, Config::ColourGrading::HIGHEST_MIN_LOG_LUMINANCE );
                dirty |= Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_MAX_LOG_LUMINANCE" ), &global.maxLogLuminance, 0.f, 16.f );
                dirty |= Util::SliderFloat( LOCALE_TEXT( "EDITOR_POSTFX_TAU" ), &global.tau, 0.1f, 2.f );

                using namespace Config::ColourGrading;
                auto& grading = global.grading;
                ImGui::SeparatorText( LOCALE_TEXT( "EDITOR_POSTFX_COLOUR_GRADING" ) );
                dirty |= ClampedSlider( LOCALE_TEXT( "EDITOR_POSTFX_TEMPERATURE" ), grading.temperature, -MAX_WHITE_BALANCE, MAX_WHITE_BALANCE );
                dirty |= ClampedSlider( LOCALE_TEXT( "EDITOR_POSTFX_TINT" ), grading.tint, -MAX_WHITE_BALANCE, MAX_WHITE_BALANCE );
                dirty |= ClampedSlider( LOCALE_TEXT( "EDITOR_POSTFX_EXPOSURE_OFFSET" ), grading.exposureOffset, -MAX_EXPOSURE_OFFSET, MAX_EXPOSURE_OFFSET );
                dirty |= ClampedSlider( LOCALE_TEXT( "EDITOR_POSTFX_CONTRAST" ), grading.contrast, MIN_CONTRAST, MAX_CONTRAST );
                dirty |= ClampedSlider( LOCALE_TEXT( "EDITOR_POSTFX_SATURATION" ), grading.saturation, 0.f, MAX_SATURATION );
                dirty |= ClampedSlider( LOCALE_TEXT( "EDITOR_POSTFX_VIBRANCE" ), grading.vibrance, -MAX_VIBRANCE, MAX_VIBRANCE );
                dirty |= ClampedSlider( LOCALE_TEXT( "EDITOR_POSTFX_LIFT" ), grading.lift, MIN_LIFT, MAX_LIFT );
                dirty |= ClampedSlider( LOCALE_TEXT( "EDITOR_POSTFX_GAMMA" ), grading.gamma, MIN_GAMMA, MAX_GAMMA );
                dirty |= ClampedSlider( LOCALE_TEXT( "EDITOR_POSTFX_GAIN" ), grading.gain, MIN_GAIN, MAX_GAIN );
                if ( dirty )
                {
                    _context.config().changed( true );
                }
                ImGui::TreePop();
            }

            const bool adaptiveExposure = ResolveToneMap( _context.config(), settings )._adaptive;
            ImGui::BeginDisabled( !adaptiveExposure );
            static I32 exposureRefreshFrameCount = 1;
            static std::array<F32, Config::MAX_LOCAL_PLAYER_COUNT> exposure = create_array<Config::MAX_LOCAL_PLAYER_COUNT, F32>( 1.f );
            const bool refreshExposure = adaptiveExposure && --exposureRefreshFrameCount == 0;
            if (refreshExposure)
            {
                exposureRefreshFrameCount = g_exposureRefreshFrameCount;
            }

            I32 id = 32132131;
            for (PlayerIndex player = 0u; player < Config::MAX_LOCAL_PLAYER_COUNT; ++player)
            {
                if (!batch.viewActive(player))
                {
                    continue;
                }
                if (refreshExposure)
                {
                    exposure[player] = batch.adaptiveExposureValue(player);
                }

                ImGui::Text( LOCALE_TEXT( "EDITOR_POSTFX_AVG_SCENE_LUMINANCE" ), to_U32(player) + 1u, exposure[player] );
                if (PreviewTextureButton(id, batch.luminanceTex(player), false))
                {
                    _previewTexture = batch.luminanceTex(player);
                }
            }
            ImGui::EndDisabled();
        }

        if (ImGui::CollapsingHeader( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POSTFX_TEST_EFFECTS" ), "Test Effects" ).c_str() ))
        {
            checkBox(FilterType::FILTER_NOISE, PostFX::FilterName(FilterType::FILTER_NOISE), true);
            checkBox(FilterType::FILTER_VIGNETTE, PostFX::FilterName(FilterType::FILTER_VIGNETTE), true);
            checkBox(FilterType::FILTER_UNDERWATER, PostFX::FilterName(FilterType::FILTER_UNDERWATER), true);
            checkBox(FilterType::FILTER_LUT_CORECTION, PostFX::FilterName(FilterType::FILTER_LUT_CORECTION), true);
        }

        if (_previewTexture != INVALID_HANDLE<Texture>)
        {
            const string modalName = Util::StringFormat( LOCALE_TEXT( "EDITOR_POSTFX_IMAGE_PREVIEW_TITLE" ), Get( _previewTexture )->resourceName() );
            if (Attorney::EditorGeneralWidget::modalTextureView(_context.editor(), modalName, _previewTexture, float2(512, 512), true, false))
            {
                _previewTexture = INVALID_HANDLE<Texture>;
            }
        }
    }

} //namespace Divide
