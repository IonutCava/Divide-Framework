// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "ECS/Components/Headers/PointLightComponent.h"
#include "Editor/Headers/UndoManager.h"
#include "Editor/Widgets/DockedWindows/Headers/SolutionExplorerWindow.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    namespace Attorney
    {
        class EditorComponentTestAccess
        {
        public:
            static void Save(const EditorComponent& component, const XML::Node& tree)
            {
                component.saveToXML(tree);
            }

            static void Load(EditorComponent& component, const XML::Node& tree)
            {
                component.loadFromXML(tree);
            }
        };
    }

    TEST_CASE("Rectangle fields round trip alongside legacy point light intensity", "[lighting][editor][serialization]")
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{app};
        RectangleEmitter emitter{};
        EditorComponent component{context, ComponentType::POINT_LIGHT, "POINT_LIGHT"};
        emitter.registerFields(component);

        emitter = { ._size = { 0.5f, 3.f }, ._radiance = 12.f, ._enabled = true };
        XML::Document saved;
        const XML::Node light = saved.root().appendChild("POINT_LIGHT");
        light.appendChild("Intensity").setValue(2.f);
        Attorney::EditorComponentTestAccess::Save(component, saved.root());
        CHECK(light.child("Intensity").tryValue<F32>() == 2.f);
        CHECK(light.child("Rectangular").tryValue<bool>() == true);
        CHECK(light.child("Radiance").tryValue<F32>() == 12.f);
        CHECK(light.child("Rectangle__Size").attribute<F32>("y", 0.f) == 3.f);
        emitter = {};
        Attorney::EditorComponentTestAccess::Load(component, saved.root());
        REQUIRE(emitter.active());
        CHECK(emitter._size == float2(0.5f, 3.f));
        CHECK(emitter._radiance == 12.f);
    }

    TEST_CASE( "Component fields that a file leaves out are not set", "[editor][xml]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        EditorComponent component{ context, ComponentType::SPOT_LIGHT, "SPOT_LIGHT" };

        F32 range = 1.f;
        EditorComponentField rangeField{};
        rangeField._name = "Range";
        rangeField._data = &range;
        rangeField._type = EditorComponentFieldType::PUSH_TYPE;
        rangeField._basicType = PushConstantType::FLOAT;
        component.registerField( MOV( rangeField ) );

        U32 directionSets = 0u;
        EditorComponentField directionField{};
        directionField._name = "Direction";
        directionField._dataGetter = []( void* dataOut, [[maybe_unused]] void* userData ) { static_cast<float3*>( dataOut )->set( WORLD_Z_NEG_AXIS ); };
        directionField._dataSetter = [&directionSets]( [[maybe_unused]] const void* data, [[maybe_unused]] void* userData ) { ++directionSets; };
        directionField._type = EditorComponentFieldType::PUSH_TYPE;
        directionField._basicType = PushConstantType::VEC3;
        component.registerField( MOV( directionField ) );

        XML::Document tree;
        const XML::Node saved = tree.root().ensureChild( "SPOT_LIGHT" );
        REQUIRE( saved.ensureChild( "Range" ).setValue( 25.f ) );
        Attorney::EditorComponentTestAccess::Load( component, tree.root() );
        CHECK( range == 25.f );
        CHECK( directionSets == 0u );

        REQUIRE( saved.ensureChild( "Direction" ).setAttribute( "y", -1.f ) );
        Attorney::EditorComponentTestAccess::Load( component, tree.root() );
        CHECK( directionSets == 1u );
    }

    TEST_CASE("Typed dropdown fields preserve automatic and explicit values through XML and undo", "[editor][serialization][worldAO]")
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{app};
        EditorComponent component{context, ComponentType::RENDERING, "RENDERING"};
        U32 value = 0u;
        U32 notifications = 0u;
        component.onChangedCbk([&notifications](std::string_view) { ++notifications; });
        EditorComponentField field{};
        field._name = "World AO Participation";
        field._type = EditorComponentFieldType::DROPDOWN_TYPE;
        field._basicType = PushConstantType::UINT;
        field._range = {0.f, 3.f};
        field._data = &value;
        component.registerField(MOV(field));

        for (const U32 saved : {0u, 1u, 2u})
        {
            value = saved;
            XML::Document tree;
            Attorney::EditorComponentTestAccess::Save(component, tree.root());
            CHECK(tree.root().child("RENDERING").child("World__AO__Participation").tryValue<U32>() == saved);
            value = (saved + 1u) % 3u;
            Attorney::EditorComponentTestAccess::Load(component, tree.root());
            CHECK(value == saved);
        }

        XML::Document missing;
        missing.root().appendChild("RENDERING").appendChild("Unrelated").setValue(0u);
        value = 0u;
        Attorney::EditorComponentTestAccess::Load(component, missing.root());
        CHECK(value == 0u);

        XML::Document invalid;
        const XML::Node invalidValue = invalid.root().appendChild("RENDERING").appendChild("World__AO__Participation");
        invalidValue.setValue(3u);
        value = 2u;
        Attorney::EditorComponentTestAccess::Load(component, invalid.root());
        CHECK(value == 2u);
        invalidValue.setText("not-an-index");
        Attorney::EditorComponentTestAccess::Load(component, invalid.root());
        CHECK(value == 2u);

        EditorComponentField& registered = component.fields().front();
        UndoEntry<U32> edit{};
        edit._name = registered._name;
        edit._oldVal = 0u;
        edit._newVal = 2u;
        edit._dataSetter = [&registered](const U32& state) { registered.set<U32>(state); };
        edit._onChangedCbk = registered._onUndoRedo;
        UndoManager history{4u};
        history.registerUndoEntry(edit);
        CHECK(history.Undo());
        CHECK(value == 0u);
        CHECK(history.Redo());
        CHECK(value == 2u);
        CHECK(notifications == 2u);
    }

    TEST_CASE("Solution Explorer FPS cap remembers session values and observes external configuration", "[editor][fps_limit]")
    {
        SolutionExplorerWindow::FrameRateLimitState state;
        I16 configuredLimit = GENERATE(I16{-1}, I16{0});
        state.observe(configuredLimit);
        CHECK(state.lastPositiveLimit() == 120);
        CHECK_FALSE(state.setEnabled(false, configuredLimit));
        CHECK_FALSE(state.setValue(144, configuredLimit));
        REQUIRE(state.setEnabled(true, configuredLimit));
        CHECK(configuredLimit == 120);
        CHECK_FALSE(state.setEnabled(true, configuredLimit));
        CHECK_FALSE(state.setValue(120, configuredLimit));

        REQUIRE(state.setValue(144, configuredLimit));
        for (U8 i = 0u; i < 3u; ++i)
        {
            REQUIRE(state.setEnabled(false, configuredLimit));
            CHECK(configuredLimit == 0);
            CHECK(state.lastPositiveLimit() == 144);
            REQUIRE(state.setEnabled(true, configuredLimit));
            CHECK(configuredLimit == 144);
        }

        configuredLimit = 240;
        state.observe(configuredLimit);
        CHECK(configuredLimit == 240);
        CHECK(state.lastPositiveLimit() == 240);
        configuredLimit = -1;
        state.observe(configuredLimit);
        CHECK(configuredLimit == -1);
        REQUIRE(state.setEnabled(true, configuredLimit));
        CHECK(configuredLimit == 240);

        configuredLimit = 480;
        state.observe(configuredLimit);
        CHECK(configuredLimit == 480);
        REQUIRE(state.setEnabled(false, configuredLimit));
        REQUIRE(state.setEnabled(true, configuredLimit));
        CHECK(configuredLimit == 480);

        SolutionExplorerWindow::FrameRateLimitState newSession;
        CHECK(newSession.lastPositiveLimit() == 120);
    }

    TEST_CASE("Solution Explorer FPS edits clamp and only report actual config changes", "[editor][fps_limit]")
    {
        SolutionExplorerWindow::FrameRateLimitState state;
        I16 configuredLimit = 120;
        const I32 editedLimit = GENERATE(-50, 0, 9, 10, 120, 320, 321, 9999);
        const I32 expectedLimit = std::clamp(editedLimit,
                                            SolutionExplorerWindow::FrameRateLimitState::MIN_FPS,
                                            SolutionExplorerWindow::FrameRateLimitState::MAX_FPS);
        CHECK(state.setValue(editedLimit, configuredLimit) == (expectedLimit != 120));
        CHECK(configuredLimit == expectedLimit);
        CHECK(state.lastPositiveLimit() == expectedLimit);
        CHECK_FALSE(state.setValue(editedLimit, configuredLimit));
        REQUIRE(state.setEnabled(false, configuredLimit));
        CHECK_FALSE(state.setValue(200, configuredLimit));
        REQUIRE(state.setEnabled(true, configuredLimit));
        CHECK(configuredLimit == expectedLimit);
    }

    TEST_CASE("EditorComponentField set keeps backing store in sync when a setter is present", "[editor][fields]")
    {
        F32 backing = 1.25f;
        U32 setterCalls = 0u;

        // ZBias-style: setter owns the write through a by-value captured pointer.
        EditorComponentField both{};
        both._name = "ZBias";
        both._basicType = PushConstantType::FLOAT;
        both._type = EditorComponentFieldType::PUSH_TYPE;
        both._data = &backing;
        F32* backingPtr = &backing;
        both._dataSetter = [backingPtr, &setterCalls](const void* data, [[maybe_unused]] void* user_data)
        {
            *backingPtr = *static_cast<const F32*>(data);
            ++setterCalls;
        };

        both.set(4.5f);
        CHECK(setterCalls == 1u);
        CHECK(backing == 4.5f);
        CHECK(both.get<F32>() == 4.5f);

        F32 setterOnlyValue = 0.f;
        EditorComponentField setterOnly{};
        setterOnly._name = "SetterOnly";
        setterOnly._basicType = PushConstantType::FLOAT;
        setterOnly._type = EditorComponentFieldType::PUSH_TYPE;
        setterOnly._data = nullptr;
        setterOnly._dataSetter = [&setterOnlyValue](const void* data, [[maybe_unused]] void* user_data)
        {
            setterOnlyValue = *static_cast<const F32*>(data);
        };
        setterOnly._dataGetter = [&setterOnlyValue](void* dataOut, [[maybe_unused]] void* user_data)
        {
            *static_cast<F32*>(dataOut) = setterOnlyValue;
        };

        setterOnly.set(9.f);
        CHECK(setterOnlyValue == 9.f);
        CHECK(setterOnly.get<F32>() == 9.f);

        // Particle-style validation: setter restores previous on reject; set() must not overwrite.
        F32 validated = 7.f;
        EditorComponentField rejecting{};
        rejecting._name = "Capacity";
        rejecting._basicType = PushConstantType::FLOAT;
        rejecting._type = EditorComponentFieldType::PUSH_TYPE;
        rejecting._data = &validated;
        F32* validatedPtr = &validated;
        rejecting._dataSetter = [validatedPtr](const void* data, [[maybe_unused]] void* user_data)
        {
            const F32 previous = *validatedPtr;
            const F32 next = *static_cast<const F32*>(data);
            *validatedPtr = next;
            if (next <= 0.f)
            {
                *validatedPtr = previous;
            }
        };

        rejecting.set(0.f);
        CHECK(validated == 7.f);
        CHECK(rejecting.get<F32>() == 7.f);

        rejecting.set(3.f);
        CHECK(validated == 3.f);
        CHECK(rejecting.get<F32>() == 3.f);

        // Shininess-style: setter updates the material only; getter must read it so
        // reset/undo compare field.get() against the live value, not a stale local.
        F32 localShininess = 8.f;
        F32 materialShininess = 8.f;
        EditorComponentField shininessField{};
        shininessField._name = "Shininess";
        shininessField._basicType = PushConstantType::FLOAT;
        shininessField._type = EditorComponentFieldType::SLIDER_TYPE;
        shininessField._data = &localShininess;
        shininessField._dataGetter = [&materialShininess](void* dataOut, [[maybe_unused]] void* user_data)
        {
            *static_cast<F32*>(dataOut) = materialShininess;
        };
        shininessField._dataSetter = [&materialShininess](const void* data, [[maybe_unused]] void* user_data)
        {
            materialShininess = *static_cast<const F32*>(data);
        };

        shininessField.set(32.f);
        CHECK(materialShininess == 32.f);
        CHECK(localShininess == 8.f);
        CHECK(shininessField.get<F32>() == 32.f);

        // ZBias undo-factory style: live setter may capture a stack pointer; undo
        // factory must capture only durable state so undo survives after locals die.
        F32 materialZBias = 1.f;
        EditorComponentField::UndoSetter undoSetter{};
        {
            F32 stackLocal = 1.f;
            EditorComponentField zBiasField{};
            zBiasField._name = "ZBias";
            zBiasField._basicType = PushConstantType::FLOAT;
            zBiasField._type = EditorComponentFieldType::PUSH_TYPE;
            zBiasField._data = &stackLocal;
            F32* stackPtr = &stackLocal;
            zBiasField._dataSetter = [stackPtr, &materialZBias](const void* data, [[maybe_unused]] void* user_data)
            {
                const F32 value = *static_cast<const F32*>(data);
                *stackPtr = value;
                materialZBias = value;
            };
            zBiasField._undoDataSetterFactory = [&materialZBias]([[maybe_unused]] const void* oldValue,
                                                                 [[maybe_unused]] const void* newValue)
            {
                return EditorComponentField::UndoSetter{[&materialZBias](const void* data)
                {
                    materialZBias = *static_cast<const F32*>(data);
                }};
            };

            zBiasField.set(4.f);
            CHECK(stackLocal == 4.f);
            CHECK(materialZBias == 4.f);

            // Mirror RegisterFieldUndo / inputOrSlider: prefer factory when set.
            REQUIRE(zBiasField._undoDataSetterFactory != nullptr);
            const F32 oldValue = 4.f;
            const F32 newValue = 0.5f;
            undoSetter = zBiasField._undoDataSetterFactory(&oldValue, &newValue);
        }

        const F32 undone = 0.5f;
        undoSetter(&undone);
        CHECK(materialZBias == 0.5f);
    }

    // Mirrors PropertyWindow Light bleed bias / Minimum variance and PostFX fog colour:
    // frame-local `_data` plus getters/setters that read/write a durable external store.
    TEST_CASE("Scene-state style fields read and write their durable store through getters and setters", "[editor][fields]")
    {
        {
            F32 sceneBleedBias = 0.1f;
            F32 localBleedBias = sceneBleedBias;
            EditorComponentField bleedField{};
            bleedField._name = "Light bleed bias";
            bleedField._basicType = PushConstantType::FLOAT;
            bleedField._type = EditorComponentFieldType::PUSH_TYPE;
            bleedField._data = &localBleedBias;
            bleedField._undoOwnerGUID = 42;
            F32* store = &sceneBleedBias;
            bleedField._dataGetter = [store](void* out, [[maybe_unused]] void* user_data) noexcept
            {
                *static_cast<F32*>(out) = *store;
            };
            bleedField._dataSetter = [store](const void* bias, [[maybe_unused]] void* user_data) noexcept
            {
                *store = *static_cast<const F32*>(bias);
            };

            const F32 previous = bleedField.get<F32>();
            constexpr F32 resetValue = 0.f;
            bleedField.set(resetValue);
            const F32 current = bleedField.get<F32>();
            CHECK(current != previous);
            CHECK(current == resetValue);
            CHECK(sceneBleedBias == resetValue);
            CHECK(localBleedBias == previous);
        }

        {
            FColour3 sceneFogColour{0.2f, 0.4f, 0.6f};
            FColour3 localFogColour = sceneFogColour;
            EditorComponentField fogField{};
            fogField._name = "[Fog Colour]";
            fogField._basicType = PushConstantType::FCOLOUR3;
            fogField._type = EditorComponentFieldType::PUSH_TYPE;
            fogField._data = &localFogColour;
            fogField._undoOwnerGUID = 42;
            FColour3* store = &sceneFogColour;
            fogField._dataGetter = [store](void* out, [[maybe_unused]] void* user_data) noexcept
            {
                *static_cast<FColour3*>(out) = *store;
            };
            fogField._dataSetter = [store](const void* colour, [[maybe_unused]] void* user_data) noexcept
            {
                *store = *static_cast<const FColour3*>(colour);
            };

            const FColour3 previous = fogField.get<FColour3>();
            const FColour3 edited{0.8f, 0.1f, 0.3f};
            fogField.set(edited);
            const FColour3 current = fogField.get<FColour3>();
            CHECK_FALSE(COMPARE(current, previous));
            CHECK(COMPARE(current, edited));
            CHECK(COMPARE(sceneFogColour, edited));
            CHECK(COMPARE(localFogColour, previous));
        }

        // Without a getter, get() reads the stale frame-local after set() — why getters are required.
        {
            F32 store = 0.25f;
            F32 local = store;
            EditorComponentField noGetter{};
            noGetter._name = "Minimum variance";
            noGetter._basicType = PushConstantType::FLOAT;
            noGetter._type = EditorComponentFieldType::PUSH_TYPE;
            noGetter._data = &local;
            F32* storePtr = &store;
            noGetter._dataSetter = [storePtr](const void* variance, [[maybe_unused]] void* user_data) noexcept
            {
                *storePtr = *static_cast<const F32*>(variance);
            };

            const F32 previous = noGetter.get<F32>();
            noGetter.set(1e-5f);
            CHECK(store == 1e-5f);
            CHECK(local == previous);
            CHECK(noGetter.get<F32>() == previous);
        }
    }

    TEST_CASE("Matrix and vector fields round-trip through XML element by element", "[editor][serialization]")
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{app};
        EditorComponent component{context, ComponentType::RENDERING, "RENDERING"};

        mat4<F32> matrix{};
        for (U8 row = 0u; row < 4u; ++row)
        {
            for (U8 column = 0u; column < 4u; ++column)
            {
                matrix.m[row][column] = to_F32(row * 4u + column) + 0.5f;
            }
        }
        float3 vector{1.25f, -2.5f, 3.75f};

        EditorComponentField matrixField{};
        matrixField._name = "Test Matrix";
        matrixField._type = EditorComponentFieldType::PUSH_TYPE;
        matrixField._basicType = PushConstantType::MAT4;
        matrixField._data = &matrix;
        component.registerField(MOV(matrixField));

        EditorComponentField vectorField{};
        vectorField._name = "Test Vector";
        vectorField._type = EditorComponentFieldType::PUSH_TYPE;
        vectorField._basicType = PushConstantType::VEC3;
        vectorField._data = &vector;
        component.registerField(MOV(vectorField));

        XML::Document tree;
        Attorney::EditorComponentTestAccess::Save(component, tree.root());
        const XML::Node savedMatrix = tree.root().child("RENDERING").child("Test__Matrix");
        CHECK(savedMatrix.attribute("m01", 0.f) == 1.5f);
        CHECK(savedMatrix.attribute("m10", 0.f) == 4.5f);
        CHECK(savedMatrix.attribute("m32", 0.f) == 14.5f);
        CHECK(tree.root().child("RENDERING").child("Test__Vector").attribute("y", 0.f) == -2.5f);

        const mat4<F32> expectedMatrix = matrix;
        const float3 expectedVector = vector;
        matrix = mat4<F32>{};
        vector = float3{};
        Attorney::EditorComponentTestAccess::Load(component, tree.root());
        for (U8 row = 0u; row < 4u; ++row)
        {
            for (U8 column = 0u; column < 4u; ++column)
            {
                CAPTURE(row, column);
                CHECK(matrix.m[row][column] == expectedMatrix.m[row][column]);
            }
        }
        CHECK(vector == expectedVector);
    }

    TEST_CASE( "Floating Scene View takes precedence over the preview underneath it", "[editor][input][docking]" )
    {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* gui      = ImGui::CreateContext();
        SCOPE_EXIT
        {
            ImGui::DestroyContext( gui );
            ImGui::SetCurrentContext( previous );
        };
        ImGui::SetCurrentContext( gui );
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename   = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize   = ImVec2( 1024.f, 768.f );
        for ( U8 frame = 0u; frame < 2u; ++frame )
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos( ImVec2( 40.f, 40.f ) );
            ImGui::SetNextWindowSize( ImVec2( 400.f, 300.f ) );
            ImGui::Begin( "Preview" );
            ImGui::End();
            ImGui::SetNextWindowPos( ImVec2( 240.f, 40.f ) );
            ImGui::SetNextWindowSize( ImVec2( 400.f, 300.f ) );
            ImGui::Begin( "Scene" );
            ImGui::End();
            ImGui::Render();
        }
        CHECK( DockedWindow::HitTest( "Preview", ImVec2( 120.f, 150.f ), nullptr ) );
        CHECK_FALSE( DockedWindow::HitTest( "Preview", ImVec2( 300.f, 150.f ), nullptr ) );
        CHECK( DockedWindow::HitTest( "Scene", ImVec2( 300.f, 150.f ), nullptr ) );
    }
}
