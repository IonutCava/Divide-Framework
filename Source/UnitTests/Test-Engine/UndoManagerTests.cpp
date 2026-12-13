/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#include "UnitTests/unitTestCommon.h"
#include "Editor/Headers/PropertyEditState.h"
#include "Editor/Headers/UndoManager.h"
#include "Editor/Widgets/DockedWindows/Headers/PropertyWindowEdits.h"
#include "Editor/Widgets/DockedWindows/Headers/RenderStateUndo.h"
#include "Rendering/Lighting/Headers/SpotLightGeometry.h"

#include <vector>

namespace Divide
{
    TEST_CASE("Property edits retain each widget's original value", "[editor][undo]")
    {
        PropertyEditState<int> edits;
        edits.begin(11u, 10);
        edits.begin(22u, 20);
        REQUIRE(edits.finish(11u).value() == 10);
        CHECK_FALSE(edits.finish(11u).has_value());
        REQUIRE(edits.finish(22u).value() == 20);
        edits.begin(11u, 30);
        CHECK(edits.finish(11u).value() == 30);
    }

    TEST_CASE("Property edit events record complete edits and resets", "[editor][undo]")
    {
        PropertyEditState<int> edits;
        std::vector<std::pair<int, int>> changes;
        const auto record = [&changes](const int oldValue, const int newValue)
        {
            if (oldValue != newValue)
            {
                changes.emplace_back(oldValue, newValue);
            }
        };
        RecordPropertyEdits(edits, 1u, 0u, false, false, 5, 5, record);
        RecordPropertyEdits(edits, 0u, 0u, false, false, 5, 10, record);
        RecordPropertyEdits(edits, 0u, 1u, true, false, 10, 12, record);
        REQUIRE(changes.size() == 1u);
        CHECK((changes[0] == std::pair{ 5, 12 }));

        RecordPropertyEdits(edits, 0u, 0u, false, true, 12, 0, record);
        REQUIRE(changes.size() == 2u);
        CHECK((changes[1] == std::pair{ 12, 0 }));

        RecordPropertyEdits(edits, 2u, 0u, false, false, 0, 0, record);
        RecordPropertyEdits(edits, 0u, 2u, true, true, 7, 0, record);
        REQUIRE(changes.size() == 4u);
        CHECK((changes[2] == std::pair{ 0, 7 }));
        CHECK((changes[3] == std::pair{ 7, 0 }));

        RecordPropertyEdits(edits, 3u, 0u, false, false, 0, 0, record);
        RecordPropertyEdits(edits, 0u, 3u, false, false, 0, 0, record);
        RecordPropertyEdits(edits, 0u, 3u, true, false, 0, 1, record);
        CHECK(changes.size() == 4u);
    }

    TEST_CASE("Compound property edits restore their original value as one action", "[editor][undo]")
    {
        using Value = std::array<float, 3>;
        PropertyEditState<Value> edits;
        UndoManager history(4u);
        Value value{ 0.1f, 0.2f, 0.3f };
        const Value original = value;
        unsigned notifications = 0u;
        const auto record = [&](const Value& oldValue, const Value& newValue)
        {
            UndoEntry<Value> entry;
            entry._oldVal = oldValue;
            entry._newVal = newValue;
            entry._dataSetter = [&](const Value& restored) { value = restored; };
            entry._onChangedCbk = [&](std::string_view) { ++notifications; };
            history.registerUndoEntry(entry);
        };
        RecordPropertyEdits(edits, 1u, 0u, false, false, value, value, record);
        value[0] = 0.5f;
        const Value intermediate = value;
        value[1] = 0.7f;
        RecordPropertyEdits(edits, 0u, 1u, true, false, intermediate, value, record);
        const Value edited = value;
        CHECK(history.UndoStackSize() == 1u);
        REQUIRE(history.Undo());
        CHECK(value == original);
        REQUIRE(history.Redo());
        CHECK(value == edited);
        CHECK(notifications == 2u);
    }

    TEST_CASE("Fill mode undo and redo preserve later render state changes", "[editor][undo][materials]")
    {
        Material material{ ResourceDescriptor<Material>{ "fill-mode-undo" } };
        RenderStagePass selected{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        selected._variant = RenderStagePass::VariantType::VARIANT_1;
        const RenderStagePass edited = selected;
        RenderStateBlock state = material.getOrCreateRenderStateBlock( edited );
        REQUIRE( state._cullMode == CullMode::BACK );
        REQUIRE( state._fillMode == FillMode::SOLID );

        UndoManager history( 2u );
        UndoEntry<I32> entry;
        entry._oldVal = to_I32( state._fillMode );
        entry._newVal = to_I32( FillMode::WIREFRAME );
        entry._dataSetter = RenderStateUndoSetter( &material, selected, &RenderStateBlock::_fillMode );
        state._fillMode = FillMode::WIREFRAME;
        material.setRenderStateBlock( state, edited._stage, edited._passType, edited._variant );
        history.registerUndoEntry( entry );

        selected._variant = RenderStagePass::VariantType::VARIANT_0;
        material.properties().doubleSided( true );
        material.updateCullState();
        REQUIRE( material.getOrCreateRenderStateBlock( edited )._cullMode == CullMode::NONE );
        REQUIRE( history.Undo() );
        state._fillMode = FillMode::SOLID;
        state._cullMode = CullMode::NONE;
        CHECK( material.getOrCreateRenderStateBlock( edited ) == state );

        state._depthWriteEnabled = !state._depthWriteEnabled;
        material.setRenderStateBlock( state, edited._stage, edited._passType, edited._variant );
        REQUIRE( history.Redo() );
        state._fillMode = FillMode::WIREFRAME;
        CHECK( material.getOrCreateRenderStateBlock( edited ) == state );
        CHECK( material.getOrCreateRenderStateBlock( selected )._fillMode == FillMode::SOLID );
    }

    TEST_CASE("Undo and redo retain capacity and discard superseded history", "[editor][undo]")
    {
        UndoManager history(2u);
        int value = 0;
        unsigned notifications = 0u;
        const auto edit = [&](const int next)
        {
            UndoEntry<int> entry;
            entry._name = "Value";
            entry._oldVal = value;
            entry._newVal = next;
            entry._dataSetter = [&](const int& restored) { value = restored; };
            entry._onChangedCbk = [&](const std::string_view name)
            {
                CHECK(name == "Value");
                ++notifications;
            };
            value = next;
            history.registerUndoEntry(entry);
        };

        edit(1);
        edit(2);
        CHECK(history.UndoStackSize() == 2u);
        REQUIRE(history.Undo());
        CHECK(value == 1);
        REQUIRE(history.Redo());
        CHECK(value == 2);
        CHECK(notifications == 2u);
        REQUIRE(history.Undo());
        edit(3);
        CHECK(history.RedoStackSize() == 0u);
        CHECK_FALSE(history.Redo());
        REQUIRE(history.Undo());
        CHECK(value == 1);
        REQUIRE(history.Undo());
        CHECK(value == 0);
        CHECK_FALSE(history.Undo());

        UndoManager disabled(0u);
        UndoEntry<int> entry;
        disabled.registerUndoEntry(entry);
        CHECK(disabled.UndoStackSize() == 0u);
    }

    TEST_CASE("Removing a component discards its undo and redo entries", "[editor][undo]")
    {
        UndoManager history(4u);
        int first = 0;
        int second = 0;
        const auto edit = [&](const I64 owner, int& value)
        {
            UndoEntry<int> entry;
            entry._ownerGUID = owner;
            entry._oldVal = value;
            entry._newVal = value + 1;
            entry._dataSetter = [&value](const int& restored) { value = restored; };
            ++value;
            history.registerUndoEntry(entry);
        };

        edit(1, first);
        edit(2, second);
        REQUIRE(history.Undo());
        CHECK(second == 0);
        CHECK(history.UndoStackSize() == 1u);
        CHECK(history.RedoStackSize() == 1u);

        history.removeEntriesForOwner(2);
        CHECK(history.RedoStackSize() == 0u);
        REQUIRE(history.Undo());
        CHECK(first == 0);
        history.removeEntriesForOwner(1);
        CHECK(history.RedoStackSize() == 0u);
        CHECK_FALSE(history.Undo());
        CHECK_FALSE(history.Redo());
    }

    TEST_CASE("Scene-owned undo entries are discarded on owner clear", "[editor][undo]")
    {
        // Mirrors Editor::onChangeScene: drop scene-GUID entries before SceneState dies.
        UndoManager history(4u);
        int fog = 0;
        int kept = 0;
        const auto edit = [&](const I64 owner, int& value)
        {
            UndoEntry<int> entry;
            entry._ownerGUID = owner;
            entry._oldVal = value;
            entry._newVal = value + 1;
            entry._dataSetter = [&value](const int& restored) { value = restored; };
            ++value;
            history.registerUndoEntry(entry);
        };

        constexpr I64 sceneGUID = 42;
        constexpr I64 otherGUID = 7;
        edit(sceneGUID, fog);
        edit(otherGUID, kept);
        CHECK(history.UndoStackSize() == 2u);
        history.removeEntriesForOwner(sceneGUID);
        CHECK(history.UndoStackSize() == 1u);
        REQUIRE(history.Undo());
        CHECK(kept == 0);
        CHECK(fog == 1);
        CHECK_FALSE(history.Undo());
    }

    TEST_CASE("Component-owned material undo entries are discarded on owner clear", "[editor][undo]")
    {
        // Mirrors Editor::onRemoveComponent / clearUndoForOwner for PropertyWindow
        // material temp fields: Metallic and similar entries stamp the
        // EditorComponent GUID so component removal and material re-instantiate
        // clear them before the material instance is destroyed.
        UndoManager history(4u);
        F32 metallic = 0.25f;
        F32 kept = 0.5f;
        const auto edit = [&](const I64 owner, F32& value, const char* name)
        {
            UndoEntry<F32> entry;
            entry._ownerGUID = owner;
            entry._name = name;
            entry._oldVal = value;
            entry._newVal = value + 0.1f;
            entry._dataSetter = [&value](const F32& restored) { value = restored; };
            value = entry._newVal;
            history.registerUndoEntry(entry);
        };

        constexpr I64 componentGUID = 99;
        constexpr I64 otherGUID = 7;
        edit(componentGUID, metallic, "Metallic");
        edit(otherGUID, kept, "Kept");
        CHECK(history.UndoStackSize() == 2u);
        CHECK(metallic == Catch::Approx(0.35f));
        CHECK(kept == Catch::Approx(0.6f));
        history.removeEntriesForOwner(componentGUID);
        CHECK(history.UndoStackSize() == 1u);
        REQUIRE(history.Undo());
        CHECK(kept == Catch::Approx(0.5f));
        CHECK(metallic == Catch::Approx(0.35f));
        CHECK_FALSE(history.Undo());
    }

    TEST_CASE("Spotlight angle undo and redo preserve cone ordering", "[editor][undo][lighting]")
    {
        SpotConeAngles angles;
        UndoManager history(2u);
        bool shadowsDirty = false;
        UndoEntry<float> entry;
        entry._name = "Cutoff Angle";
        entry._oldVal = angles._inner;
        entry._newVal = 60.f;
        entry._dataSetter = [&](const float& value) { angles._inner = value; };
        entry._onChangedCbk = [&](const std::string_view)
        {
            angles.setInnerClamped(angles._inner);
            shadowsDirty = true;
        };
        angles._inner = entry._newVal;
        entry._onChangedCbk(entry._name.c_str());
        history.registerUndoEntry(entry);
        CHECK(angles._inner == 35.f);
        CHECK(angles._outer == 35.f);

        shadowsDirty = false;
        REQUIRE(history.Undo());
        CHECK(angles._inner == 15.f);
        CHECK(angles._outer == 35.f);
        CHECK(shadowsDirty);
        shadowsDirty = false;
        REQUIRE(history.Redo());
        CHECK(angles._inner == 35.f);
        CHECK(angles._outer == 35.f);
        CHECK(shadowsDirty);
    }

    // Mirrors colourInput3/4: capture colour on activate, register on deactivate (including unchanged frames).
    template<typename Colour>
    void ExerciseColourEditLifecycle(const Colour& original, const Colour& typed, const Colour& draggedEnd)
    {
        PropertyEditState<Colour> edits;
        UndoManager history(4u);
        Colour value = original;
        const auto record = [&](const Colour& oldValue, const Colour& newValue)
        {
            if (COMPARE(oldValue, newValue))
            {
                return;
            }
            UndoEntry<Colour> entry;
            entry._oldVal = oldValue;
            entry._newVal = newValue;
            entry._dataSetter = [&](const Colour& restored) { value = restored; };
            history.registerUndoEntry(entry);
        };

        // Typed commit: activate, change once, deactivate after edit (final frame may not change again).
        RecordPropertyEdits(edits, 11u, 0u, false, false, value, value, record);
        value = typed;
        RecordPropertyEdits(edits, 0u, 11u, true, false, typed, value, record);
        REQUIRE(history.UndoStackSize() == 1u);
        REQUIRE(history.Undo());
        CHECK(COMPARE(value, original));
        REQUIRE(history.Redo());
        CHECK(COMPARE(value, typed));

        // Dragged edit: activate, several intermediate values, deactivate with unchanged final frame.
        RecordPropertyEdits(edits, 22u, 0u, false, false, value, value, record);
        value = original;
        RecordPropertyEdits(edits, 0u, 0u, false, false, typed, value, record);
        value = draggedEnd;
        RecordPropertyEdits(edits, 0u, 22u, true, false, draggedEnd, value, record);
        REQUIRE(history.UndoStackSize() == 2u);
        REQUIRE(history.Undo());
        CHECK(COMPARE(value, typed));
        REQUIRE(history.Redo());
        CHECK(COMPARE(value, draggedEnd));
    }

    TEST_CASE("Colour input RGB and RGBA typed and dragged edits undo and redo", "[editor][undo]")
    {
        ExerciseColourEditLifecycle<FColour3>(FColour3{ 0.2f, 0.4f, 0.6f },
                                              FColour3{ 0.5f, 0.1f, 0.9f },
                                              FColour3{ 0.8f, 0.7f, 0.1f });
        ExerciseColourEditLifecycle<FColour4>(FColour4{ 0.2f, 0.4f, 0.6f, 1.f },
                                              FColour4{ 0.5f, 0.1f, 0.9f, 0.5f },
                                              FColour4{ 0.8f, 0.7f, 0.1f, 0.25f });
    }

    TEST_CASE("Camera undo and redo ignore a replacement with the same name", "[editor][undo][camera]")
    {
        constexpr const char* name = "property-window-camera-reuse";
        Camera* camera = Camera::CreateCamera( name, Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };
        const CameraEditTarget target{ _ID( name ), camera->getGUID() };
        const auto setter = target.setter<F32>( []( Camera& live, const F32 value )
        {
            live.minRadius( value );
        } );

        static_assert( sizeof( setter ) == sizeof( CameraEditTarget ) );
        UndoManager history( 2u );
        UndoEntry<F32> entry;
        entry._ownerGUID = target._guid;
        entry._oldVal = camera->minRadius();
        entry._newVal = 2.f;
        entry._dataSetter = [setter]( const F32& value ) { setter( &value, nullptr ); };
        entry._dataSetter( entry._newVal );
        history.registerUndoEntry( entry );
        REQUIRE( camera->minRadius() == entry._newVal );
        REQUIRE( history.Undo() );
        CHECK( camera->minRadius() == entry._oldVal );
        REQUIRE( history.Redo() );
        CHECK( camera->minRadius() == entry._newVal );

        REQUIRE( Camera::DestroyCamera( camera ) );
        REQUIRE( history.Undo() );
        camera = Camera::CreateCamera( name, Camera::Mode::FREE_FLY );
        REQUIRE( camera->getGUID() != target._guid );
        camera->minRadius( 3.f );
        REQUIRE( history.Redo() );
        CHECK( camera->minRadius() == 3.f );
        REQUIRE( history.Undo() );
        CHECK( camera->minRadius() == 3.f );
    }

    TEST_CASE("Emissive strength preserves tiny and ordinary tints", "[editor][undo][materials]")
    {
        const FColour3 red = WithEmissiveStrength( FColour3{ 2e-38f, 0.f, 0.f }, 10.f );
        CHECK( red.r == 10.f );
        CHECK( red.g == 0.f );
        CHECK( red.b == 0.f );

        const FColour3 brightest = WithEmissiveStrength( FColour3{ 27.f, 0.f, 0.f }, F32_MAX );
        CHECK( brightest.r == F32_MAX );

        const FColour3 tint{ 1.f, 2.f, 4.f };
        CHECK( COMPARE( WithEmissiveStrength( tint, 8.f ), FColour3( 2.f, 4.f, 8.f ) ) );
        const FColour3 floor = WithEmissiveStrength( tint, 0.f );
        CHECK( floor.r == 2.5e-5f );
        CHECK( floor.g == 5e-5f );
        CHECK( floor.b == 1e-4f );
        CHECK( COMPARE( WithEmissiveStrength( FColour3{}, -1.f ), FColour3{} ) );
    }

    TEST_CASE("Emissive strength undo restores full colour including black", "[editor][undo]")
    {
        UndoManager history(2u);
        PropertyEditState<FColour3> edits;
        const FColour3 black{};
        FColour3 emissive = black;
        // DrawVec marks InputScalar +/- presses as wasReset (immediateStepCommit) when the text
        // field never activates; PropertyWindow passes that into RecordPropertyEdits.
        const FColour3 before = emissive;
        emissive = WithEmissiveStrength( before, 0.1f );
        const FColour3 after = emissive;
        CHECK_FALSE(COMPARE(after, black));

        RecordPropertyEdits(edits, 0u, 0u, false, true, before, after,
                            [&](const FColour3& oldColour, const FColour3& newColour)
                            {
                                if (COMPARE(oldColour, newColour))
                                {
                                    return;
                                }
                                UndoEntry<FColour3> entry;
                                entry._oldVal = oldColour;
                                entry._newVal = newColour;
                                entry._dataSetter = [&](const FColour3& colour) { emissive = colour; };
                                history.registerUndoEntry(entry);
                            });

        REQUIRE(history.UndoStackSize() == 1u);
        REQUIRE(history.Undo());
        CHECK(COMPARE(emissive, black));
        REQUIRE(history.Redo());
        CHECK(COMPARE(emissive, after));
    }
}
