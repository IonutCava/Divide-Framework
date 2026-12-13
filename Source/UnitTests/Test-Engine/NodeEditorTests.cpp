// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "Editor/Headers/UndoManager.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Widgets/DockedWindows/Headers/SceneViewWindow.h"
#include "Editor/Widgets/DockedWindows/Headers/SolutionExplorerWindow.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Utility/Headers/XMLNode.h"

#include <IconsForkAwesome.h>
#include "imgui-node-editor/imgui_node_editor_internal.h"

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

    TEST_CASE("Typed dropdown fields preserve automatic and explicit values through XML and undo", "[editor][serialization][worldAO]")
    {
        platformInitRunListener::PlatformInit();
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

        // Observing external caps must not rewrite them to the UI's editable range.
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
    // RegisterFieldUndo applies through the captured setter (scene pointer by value), not the stack local.
    TEST_CASE("Scene-state style field reset and colour edit undo and redo via getters", "[editor][fields][undo]")
    {
        const auto registerViaFieldSetter = []<typename T>(UndoManager& history,
                                                           EditorComponentField& field,
                                                           const T& oldValue,
                                                           const T& newValue)
        {
            UndoEntry<T> undo{};
            undo._type = field._basicType;
            undo._name = field._name;
            undo._oldVal = oldValue;
            undo._newVal = newValue;
            undo._ownerGUID = field._undoOwnerGUID;
            // Same capture shape as Util::RegisterFieldUndo when no undo factory is set.
            undo._dataSetter = [data = field._data, setter = field._dataSetter, userData = field._userData](const T& value)
            {
                if (setter != nullptr)
                {
                    setter(&value, userData);
                }
                else
                {
                    *static_cast<T*>(data) = value;
                }
            };
            history.registerUndoEntry(undo);
        };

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

            UndoManager history{4u};
            registerViaFieldSetter(history, bleedField, previous, current);
            REQUIRE(history.Undo());
            CHECK(sceneBleedBias == previous);
            CHECK(bleedField.get<F32>() == previous);
            REQUIRE(history.Redo());
            CHECK(sceneBleedBias == resetValue);
            CHECK(bleedField.get<F32>() == resetValue);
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

            UndoManager history{4u};
            registerViaFieldSetter(history, fogField, previous, current);
            REQUIRE(history.Undo());
            CHECK(COMPARE(sceneFogColour, previous));
            CHECK(COMPARE(fogField.get<FColour3>(), previous));
            REQUIRE(history.Redo());
            CHECK(COMPARE(sceneFogColour, edited));
            CHECK(COMPARE(fogField.get<FColour3>(), edited));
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

    TEST_CASE("Scene View uses the frame with in-game UI", "[editor][scene_view]")
    {
        const RenderTargetID previousScreen = RenderTargetNames::SCREEN;
        const RenderTargetID previousBackBuffer = RenderTargetNames::BACK_BUFFER;
        SCOPE_EXIT
        {
            RenderTargetNames::SCREEN = previousScreen;
            RenderTargetNames::BACK_BUFFER = previousBackBuffer;
        };

        RenderTargetNames::SCREEN = 42u;
        RenderTargetNames::BACK_BUFFER = 73u;
        CHECK(SceneViewWindow::GameViewRenderTarget() == RenderTargetNames::BACK_BUFFER);
        CHECK(SceneViewWindow::GameViewRenderTarget() != RenderTargetNames::SCREEN);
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

    TEST_CASE( "Preview centres the subject in front of the orbit camera and preserves zoom", "[editor][camera]" )
    {
        Camera camera{ "preview-camera-test", Camera::Mode::ORBIT };
        camera.setProjection( GENERATE( 0.5f, 3.f ), 50.f, float2{ 0.1f, 1000.f } );
        camera.lookAt( float3{ 2.f, 3.f, 8.f }, VECTOR3_ZERO, WORLD_Y_AXIS );
        const float3 centre{ -7.f, 4.f, 2.f };
        NodePreviewWindow::UpdateCamera( camera, centre, 2.f, true );
        const float4 target = camera.viewMatrix() * float4{ centre.x, centre.y, centre.z, 1.f };
        CHECK( std::abs( target.x ) < 0.0001f );
        CHECK( std::abs( target.y ) < 0.0001f );
        CHECK( target.z < -2.f );
        const F32 zoom = camera.curRadius() * 0.8f;
        camera.curRadius( zoom );
        NodePreviewWindow::UpdateCamera( camera, centre, 2.f, false );
        CHECK( camera.curRadius() == zoom );
    }

    TEST_CASE("First-run editor docks output, content and preview side by side without replacing saved layouts", "[editor][docking]")
    {
        ImGuiContext* previousGui = ImGui::GetCurrentContext();
        ImGuiContext* gui = ImGui::CreateContext();
        SCOPE_EXIT
        {
            ImGui::DestroyContext(gui);
            ImGui::SetCurrentContext(previousGui);
        };
        REQUIRE(gui != nullptr);
        ImGui::SetCurrentContext(gui);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(1024.f, 768.f);
        io.DeltaTime = 1.f / 60.f;

        const bool saved = GENERATE(false, true);
        if (saved)
        {
            ImGui::LoadIniSettingsFromMemory("[Window][Saved window]\nPos=20,20\nSize=200,200\n\n");
        }
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.f, 0.f));
        ImGui::SetNextWindowSize(ImVec2(1000.f, 700.f));
        ImGui::Begin("Editor test", nullptr, ImGuiWindowFlags_NoDocking);
        const ImGuiID id = ImGui::GetID("TestDockspace");
        DockedWindow::BuildDefaultLayoutIfNeeded(id, ImVec2(1000.f, 700.f),
            {"Content", "Output", "Solution", "PostFX", "Properties", "Preview", "Scene", "Diagnostics"});
        if (saved)
        {
            CHECK(ImGui::DockBuilderGetNode(id) == nullptr);
        }
        else
        {
            REQUIRE(ImGui::DockBuilderGetNode(id) != nullptr);
            ImGui::DockSpace(id);
            ImGui::Begin("Content");
            ImGui::End();
            ImGui::Begin("Output");
            ImGui::End();
            ImGui::Begin("Preview");
            ImGui::End();
            ImGui::Begin("Solution");
            ImGui::End();
            ImGui::Begin("Diagnostics");
            ImGui::End();
            const ImGuiWindow* content = ImGui::FindWindowByName("Content");
            const ImGuiWindow* output = ImGui::FindWindowByName("Output");
            REQUIRE(content != nullptr);
            REQUIRE(output != nullptr);
            CHECK(content->DockId != 0u);
            const ImGuiWindow* preview = ImGui::FindWindowByName("Preview");
            REQUIRE(preview != nullptr);
            CHECK(preview->DockId != 0u);
            CHECK(content->DockId != output->DockId);
            CHECK(content->DockId != preview->DockId);
            CHECK(output->Pos.x < content->Pos.x);
            CHECK(content->Pos.x < preview->Pos.x);
            CHECK(output->Pos.y == content->Pos.y);
            CHECK(content->Pos.y == preview->Pos.y);
            const ImGuiWindow* solution = ImGui::FindWindowByName("Solution");
            const ImGuiWindow* diagnostics = ImGui::FindWindowByName("Diagnostics");
            REQUIRE(solution != nullptr);
            REQUIRE(diagnostics != nullptr);
            CHECK(solution->DockId != diagnostics->DockId);
            REQUIRE(solution->DockNode != nullptr);
            REQUIRE(diagnostics->DockNode != nullptr);
            CHECK(solution->DockNode->ParentNode == diagnostics->DockNode->ParentNode);
            CHECK(solution->Pos.y < diagnostics->Pos.y);
        }
        ImGui::End();
        ImGui::Render();
    }

    TEST_CASE("Legacy preview tab moves beside content once", "[editor][docking]")
    {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* gui = ImGui::CreateContext();
        SCOPE_EXIT
        {
            ImGui::DestroyContext(gui);
            ImGui::SetCurrentContext(previous);
        };
        ImGui::SetCurrentContext(gui);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(1024.f, 768.f);
        io.DeltaTime = 1.f / 60.f;
        ImGui::LoadIniSettingsFromMemory(
            "[Window][Scene]\nPos=0,0\nSize=1000,500\nDockId=0x00001001,0\n\n"
            "[Window][Preview]\nPos=0,0\nSize=1000,500\nDockId=0x00001001,1\n\n"
            "[Window][Output]\nPos=0,502\nSize=1000,198\nDockId=0x00001002,0\n\n"
            "[Window][Content]\nPos=0,502\nSize=1000,198\nDockId=0x00001002,1\n\n"
            "[Docking][Data]\nDockSpace ID=0x00001000 Pos=0,0 Size=1000,700 Split=Y\n"
            "  DockNode ID=0x00001001 Parent=0x00001000 SizeRef=1000,500 CentralNode=1\n"
            "  DockNode ID=0x00001002 Parent=0x00001000 SizeRef=1000,198\n");
        const bool alreadyMigrated = GENERATE(false, true);
        ImGuiID previewDock = 0u;
        for (U8 frame = 0u; frame < 3u; ++frame)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowSize(ImVec2(1000.f, 700.f));
            ImGui::Begin("Editor test", nullptr, ImGuiWindowFlags_NoDocking);
            DockedWindow::BuildDefaultLayoutIfNeeded(0x1000u, ImVec2(1000.f, 700.f),
                {"Content", "Output", "Solution", "PostFX", "Properties", "Preview", "Scene", "Diagnostics",
                 !alreadyMigrated && frame == 0u});
            ImGui::DockSpace(0x1000u);
            ImGui::End();
            for (const char* name : {"Scene", "Output", "Content", "Preview"})
            {
                ImGui::Begin(name);
                ImGui::End();
            }
            const ImGuiWindow* preview = ImGui::FindWindowByName("Preview");
            const ImGuiWindow* content = ImGui::FindWindowByName("Content");
            const ImGuiWindow* output = ImGui::FindWindowByName("Output");
            CHECK(ImGui::FindWindowByName("Scene")->DockId == 0x1001u);
            CHECK(preview->DockId != content->DockId);
            if (alreadyMigrated)
            {
                CHECK(preview->DockId == 0x1001u);
                ImGui::Render();
                continue;
            }
            CHECK(preview->DockId != 0x1001u);
            if (frame > 0u)
            {
                CHECK(output->Pos.x < content->Pos.x);
                CHECK(content->Pos.x < preview->Pos.x);
                CHECK(preview->DockId == previewDock);
            }
            previewDock = preview->DockId;
            ImGui::Render();
            if (frame > 0u)
            {
                CHECK(DockedWindow::HitTest("Preview", preview->Rect().GetCenter(), nullptr));
                CHECK(DockedWindow::HitTest("Preview", ImVec2(preview->Pos.x + 10.f, preview->Pos.y + 5.f), nullptr));
                CHECK_FALSE(DockedWindow::HitTest("Preview", content->Rect().GetCenter(), nullptr));
            }
        }
    }

    TEST_CASE("Floating Scene View takes precedence over the preview underneath it", "[editor][input][docking]")
    {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* gui = ImGui::CreateContext();
        SCOPE_EXIT
        {
            ImGui::DestroyContext(gui);
            ImGui::SetCurrentContext(previous);
        };
        ImGui::SetCurrentContext(gui);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(1024.f, 768.f);
        for (U8 frame = 0u; frame < 2u; ++frame)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(40.f, 40.f));
            ImGui::SetNextWindowSize(ImVec2(400.f, 300.f));
            ImGui::Begin("Preview");
            ImGui::End();
            ImGui::SetNextWindowPos(ImVec2(240.f, 40.f));
            ImGui::SetNextWindowSize(ImVec2(400.f, 300.f));
            ImGui::Begin("Scene");
            ImGui::End();
            ImGui::Render();
        }
        CHECK(DockedWindow::HitTest("Preview", ImVec2(120.f, 150.f), nullptr));
        CHECK_FALSE(DockedWindow::HitTest("Preview", ImVec2(300.f, 150.f), nullptr));
        CHECK(DockedWindow::HitTest("Scene", ImVec2(300.f, 150.f), nullptr));
    }

    TEST_CASE("Diagnostics extends a saved hierarchy dock only once", "[editor][docking]")
    {
        ImGuiContext* previousGui = ImGui::GetCurrentContext();
        ImGuiContext* gui = ImGui::CreateContext();
        SCOPE_EXIT
        {
            ImGui::DestroyContext(gui);
            ImGui::SetCurrentContext(previousGui);
        };
        ImGui::SetCurrentContext(gui);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(1024.f, 768.f);
        io.DeltaTime = 1.f / 60.f;

        constexpr ImGuiID dockspace = 0x1000u;
        constexpr ImGuiID hierarchyDock = 0x1001u;
        constexpr ImGuiID sceneDock = 0x1002u;
        const bool alreadySaved = GENERATE(false, true);
        const bool sceneSharesHierarchy = GENERATE(false, true);
        const ImGuiID savedSceneDock = sceneSharesHierarchy ? hierarchyDock : sceneDock;
        const Str<1024> settings = Util::StringFormat(
            "[Window][Solution]\nPos=0,0\nSize=300,700\nDockId=0x00001001,0\n\n"
            "[Window][Scene]\nPos=302,0\nSize=698,700\nDockId=0x{:08X},0\n\n"
            "{}"
            "[Docking][Data]\nDockSpace ID=0x00001000 Pos=0,0 Size=1000,700 Split=X\n"
            "  DockNode ID=0x00001001 Parent=0x00001000 SizeRef=300,700{}\n"
            "  DockNode ID=0x00001002 Parent=0x00001000 SizeRef=698,700 CentralNode=1\n",
            savedSceneDock,
            alreadySaved ? "[Window][Diagnostics]\nPos=302,0\nSize=698,700\nDockId=0x00001002,1\n\n" : "",
            sceneSharesHierarchy ? " Selected=0x00000000\n" : "");
        ImGui::LoadIniSettingsFromMemory(settings.c_str());

        ImGuiID diagnosticsDock = 0u;
        for (U8 frame = 0u; frame < 3u; ++frame)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.f, 0.f));
            ImGui::SetNextWindowSize(ImVec2(1000.f, 700.f));
            ImGui::Begin("Editor test", nullptr, ImGuiWindowFlags_NoDocking);
            DockedWindow::BuildDefaultLayoutIfNeeded(dockspace, ImVec2(1000.f, 700.f),
                {"Content", "Output", "Solution", "PostFX", "Properties", "Preview", "Scene", "Diagnostics"});
            ImGui::DockSpace(dockspace);
            ImGui::End();
            for (const char* name : {"Solution", "Scene", "Diagnostics"})
            {
                ImGui::Begin(name);
                ImGui::End();
            }
            const ImGuiWindow* solution = ImGui::FindWindowByName("Solution");
            const ImGuiWindow* scene = ImGui::FindWindowByName("Scene");
            const ImGuiWindow* diagnostics = ImGui::FindWindowByName("Diagnostics");
            REQUIRE(solution != nullptr);
            REQUIRE(scene != nullptr);
            REQUIRE(diagnostics != nullptr);
            CHECK(scene->DockId == savedSceneDock);
            if (alreadySaved)
            {
                CHECK(solution->DockId == hierarchyDock);
                CHECK(diagnostics->DockId == sceneDock);
            }
            else
            {
                if (sceneSharesHierarchy)
                {
                    CHECK(solution->DockId == scene->DockId);
                    CHECK(diagnostics->DockId == 0u);
                }
                else
                {
                    REQUIRE(solution->DockNode != nullptr);
                    REQUIRE(diagnostics->DockNode != nullptr);
                    CHECK(solution->DockNode->ParentNode == diagnostics->DockNode->ParentNode);
                    CHECK(solution->Pos.y < diagnostics->Pos.y);
                    if (frame == 0u)
                    {
                        diagnosticsDock = diagnostics->DockId;
                    }
                    CHECK(diagnostics->DockId == diagnosticsDock);
                }
            }
            ImGui::Render();
        }
    }

    TEST_CASE("AnchoredSliderInt tracks mouse drag without feedback drift while rescaling", "[editor][scale]")
    {
        ImGuiContext* previousGui = ImGui::GetCurrentContext();
        ImGuiContext* gui = ImGui::CreateContext();
        SCOPE_EXIT
        {
            ImGui::DestroyContext(gui);
            ImGui::SetCurrentContext(previousGui);
        };
        REQUIRE(gui != nullptr);
        ImGui::SetCurrentContext(gui);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(1280.f, 720.f);
        io.DeltaTime = 1.f / 60.f;

        Util::AnchoredSliderState sliderState{};
        I32 scalePercent = 100;
        ImVec2 lastMin(0.f, 0.f);
        ImVec2 lastMax(0.f, 0.f);

        const auto runFrame = [&](const ImVec2 mousePos, const bool mouseDown) -> bool
        {
            io.AddMousePosEvent(mousePos.x, mousePos.y);
            io.AddMouseButtonEvent(0, mouseDown);

            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.f, 0.f));
            ImGui::SetNextWindowSize(ImVec2(1280.f, 120.f));
            ImGui::Begin("ScaleBar", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);

            // Simulate a right-anchored slider whose width and left offset shift live as scale changes.
            const F32 scaleFactor = static_cast<F32>(scalePercent) / 100.f;
            const F32 rightEdge = 1200.f - 120.f * scaleFactor;
            const F32 sliderWidth = 100.f * scaleFactor;
            ImGui::SetCursorPos(ImVec2(rightEdge - sliderWidth, 20.f));
            ImGui::SetNextItemWidth(sliderWidth);
            const bool changed = Util::AnchoredSliderInt("##Scale", scalePercent, 75, 200, "%d%%", sliderState);
            lastMin = ImGui::GetItemRectMin();
            lastMax = ImGui::GetItemRectMax();

            ImGui::End();
            ImGui::Render();
            return changed;
        };

        // Establish initial slider rect at 100%.
        runFrame(ImVec2(0.f, 0.f), false);
        const F32 initialMidX = (lastMin.x + lastMax.x) * 0.5f;
        const F32 initialMidY = (lastMin.y + lastMax.y) * 0.5f;

        // Press at midpoint -> should jump near the midpoint of [75, 200] (~137-138%), not slam to 200%.
        CHECK(runFrame(ImVec2(initialMidX, initialMidY), true));
        CHECK(sliderState._dragging);
        const I32 afterPress = scalePercent;
        CHECK(afterPress >= 130);
        CHECK(afterPress <= 145);

        // Hold pointer stationary across subsequent frames while the slider has shifted left & widened:
        // value must stay rock solid (no positive-feedback drift).
        CHECK_FALSE(runFrame(ImVec2(initialMidX, initialMidY), true));
        CHECK(scalePercent == afterPress);
        CHECK_FALSE(runFrame(ImVec2(initialMidX, initialMidY), true));
        CHECK(scalePercent == afterPress);

        // Drag slightly right (+12 px) -> monotonic increase, still nowhere near 200%.
        CHECK(runFrame(ImVec2(initialMidX + 12.f, initialMidY), true));
        CHECK(scalePercent > afterPress);
        CHECK(scalePercent < 170);

        // Release mouse -> dragging state clears.
        runFrame(ImVec2(initialMidX + 12.f, initialMidY), false);
        CHECK_FALSE(sliderState._dragging);
    }

    TEST_CASE("Scene View keeps its saved dock when the playback title changes", "[editor][docking]")
    {
        ImGuiContext* previousGui = ImGui::GetCurrentContext();
        ImGuiContext* gui = ImGui::CreateContext();
        SCOPE_EXIT
        {
            ImGui::DestroyContext(gui);
            ImGui::SetCurrentContext(previousGui);
        };
        REQUIRE(gui != nullptr);
        ImGui::SetCurrentContext(gui);
        ImGui::GetIO().IniFilename = nullptr;

        const std::string ini =
            "[Window][" ICON_FK_EYE " Node Preview]\n"
            "Pos=100,100\nSize=400,300\nDockId=0x00000008,0\n\n"
            "[Window][AnimatedTitlePlayState]\n"
            "Pos=100,100\nSize=400,300\nDockId=0x00000008,1\n";
        ImGui::LoadIniSettingsFromMemory(ini.c_str(), ini.size());

        const ImGuiID windowID = ImHashStr(SceneViewWindow::WINDOW_NAME);
        const std::string pausedName = std::string(ICON_FK_PAUSE_CIRCLE) + SceneViewWindow::WINDOW_NAME;
        const std::string playingName = std::string(ICON_FK_PLAY_CIRCLE) + SceneViewWindow::WINDOW_NAME;
        CHECK(ImHashStr(pausedName.c_str()) == windowID);
        CHECK(ImHashStr(playingName.c_str()) == windowID);

        const ImGuiWindowSettings* scene = ImGui::FindWindowSettingsByID(windowID);
        const ImGuiWindowSettings* preview = ImGui::FindWindowSettingsByID(ImHashStr(ICON_FK_EYE " Node Preview"));
        REQUIRE(scene != nullptr);
        REQUIRE(preview != nullptr);
        CHECK(scene->DockId != 0u);
        CHECK(scene->DockId == preview->DockId);
    }

    TEST_CASE("Scene View is selected initially without stealing later tab choices", "[editor][docking]")
    {
        ImGuiContext* previousGui = ImGui::GetCurrentContext();
        ImGuiContext* gui = ImGui::CreateContext();
        SCOPE_EXIT
        {
            ImGui::DestroyContext(gui);
            ImGui::SetCurrentContext(previousGui);
        };
        REQUIRE(gui != nullptr);
        ImGui::SetCurrentContext(gui);

        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(1024.f, 768.f);
        io.DeltaTime = 1.f / 60.f;

        constexpr const char* previewName = ICON_FK_EYE " Node Preview";
        const std::string pausedName = std::string(ICON_FK_PAUSE_CIRCLE) + SceneViewWindow::WINDOW_NAME;
        const std::string playingName = std::string(ICON_FK_PLAY_CIRCLE) + SceneViewWindow::WINDOW_NAME;
        const ImGuiID dockID = ImHashStr("SceneViewTestDock");
        const ImGuiID editorID = ImHashStr("Editor test");
        const ImGuiID previewID = ImHashStr(previewName);
        const ImGuiID sceneID = ImHashStr(SceneViewWindow::WINDOW_NAME);
        const ImGuiID savedPreviewTabID = ImHashStr("#TAB", 0u, previewID);
        const I32 previewOrder = GENERATE(0, 1);
        const I32 sceneOrder = GENERATE(0, 1);
        bool focusPending = true;
        bool selectPreview = false;
        const char* sceneName = pausedName.c_str();

        const string savedLayout = Util::StringFormat(
            "[Window][{}]\nPos=0,0\nSize=800,600\nDockId=0x{:08X},{}\n\n"
            "[Window][AnimatedTitlePlayState]\nPos=0,0\nSize=800,600\nDockId=0x{:08X},{}\n\n"
            "[Docking][Data]\nDockSpace ID=0x{:08X} Window=0x{:08X} Pos=0,0 Size=800,600 Selected=0x{:08X}\n",
            previewName, dockID, previewOrder, dockID, sceneOrder, dockID, editorID, savedPreviewTabID);
        ImGui::LoadIniSettingsFromMemory(savedLayout.c_str(), savedLayout.size());

        const auto drawFrame = [&](const bool focusOtherWindow)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.f, 0.f));
            ImGui::SetNextWindowSize(ImVec2(800.f, 600.f));
            ImGui::Begin("Editor test", nullptr, ImGuiWindowFlags_NoDocking);
            ImGui::DockSpace(dockID);
            if (selectPreview)
            {
                ImGui::SetNextWindowFocus();
                selectPreview = false;
            }
            ImGui::Begin(previewName);
            ImGui::End();
            ImGui::Begin(sceneName);
            DockedWindow::FocusOnFirstDraw(focusPending);
            ImGui::End();
            if (focusOtherWindow)
            {
                ImGui::SetNextWindowFocus();
            }
            ImGui::Begin("Other tool window");
            ImGui::End();
            ImGui::End();
            ImGui::Render();
        };

        drawFrame(true);
        drawFrame(false);
        drawFrame(false);
        ImGuiDockNode* dock = ImGui::DockBuilderGetNode(dockID);
        REQUIRE(dock != nullptr);
        const ImGuiWindow* scene = ImGui::FindWindowByID(sceneID);
        const ImGuiWindow* preview = ImGui::FindWindowByID(previewID);
        REQUIRE(scene != nullptr);
        REQUIRE(preview != nullptr);
        REQUIRE(preview->TabId == savedPreviewTabID);
        CHECK_FALSE(focusPending);
        CHECK(dock->SelectedTabId == scene->TabId);

        selectPreview = true;
        sceneName = playingName.c_str();
        drawFrame(false);
        drawFrame(false);
        CHECK(dock->SelectedTabId == preview->TabId);
        CHECK(scene->DockId == dockID);
        CHECK(preview->DockId == dockID);
    }

    TEST_CASE("Vendored node editor preserves node positions", "[node_editor]")
    {
        namespace ed = ax::NodeEditor;

        ImGuiContext* previousGui = ImGui::GetCurrentContext();
        ImGuiContext* gui = ImGui::CreateContext();
        SCOPE_EXIT
        {
            ImGui::DestroyContext(gui);
            ImGui::SetCurrentContext(previousGui);
        };
        REQUIRE(gui != nullptr);
        ImGui::SetCurrentContext(gui);

        ed::Config config;
        config.SettingsFile = nullptr;
        ed::EditorContext* previousEditor = ed::GetCurrentEditor();
        ed::EditorContext* editor = ed::CreateEditor(&config);
        SCOPE_EXIT
        {
            ed::SetCurrentEditor(previousEditor);
            ed::DestroyEditor(editor);
        };
        REQUIRE(editor != nullptr);
        ed::SetCurrentEditor(editor);

        const ed::NodeId node(1);
        ed::SetNodePosition(node, ImVec2(12.75f, 43.25f));
        const ImVec2 position = ed::GetNodePosition(node);
        CHECK(position.x == 12.f);
        CHECK(position.y == 43.f);

        ed::SetNodePosition(node, ImVec2(21.f, 31.f));
        const ImVec2 moved = ed::GetNodePosition(node);
        CHECK(moved.x == 21.f);
        CHECK(moved.y == 31.f);
    }

    TEST_CASE("Vendored node editor draws borders with the requested thickness", "[node_editor]")
    {
        namespace ed = ax::NodeEditor;

        ImDrawListSharedData shared;
        shared.InitialFlags = 0;
        shared.InitialFringeScale = 1.f;
        ImDrawList drawList(&shared);
        drawList._ResetForNewFrame();

        ed::Detail::Node node(nullptr, ed::NodeId(1));
        node.m_Bounds = ImRect(ImVec2(10.f, 20.f), ImVec2(110.f, 120.f));
        node.DrawBorder(&drawList, IM_COL32_WHITE, 3.f);

        REQUIRE(drawList.VtxBuffer.Size > 0);
        ImVec2 min = drawList.VtxBuffer[0].pos;
        ImVec2 max = min;
        for (const ImDrawVert& vertex : drawList.VtxBuffer)
        {
            min.x = ImMin(min.x, vertex.pos.x);
            min.y = ImMin(min.y, vertex.pos.y);
            max.x = ImMax(max.x, vertex.pos.x);
            max.y = ImMax(max.y, vertex.pos.y);
        }

        CHECK(min.x >= 8.9f);
        CHECK(min.x <= 9.1f);
        CHECK(max.x >= 110.9f);
        CHECK(max.x <= 111.1f);
        CHECK(min.y >= 18.9f);
        CHECK(min.y <= 19.1f);
        CHECK(max.y >= 120.9f);
        CHECK(max.y <= 121.1f);
    }
}
