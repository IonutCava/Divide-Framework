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

#include <vector>

namespace Divide
{
    TEST_CASE( "Numeric property ranges apply only to committed edits and resets", "[editor][undo]" )
    {
        PropertyEditState<F32> edits;
        const auto record = []( F32, F32 )
        {
            FAIL( "Focus alone must not register undo" );
        };
        for ( const F32 original : { 0.f, 150.f, 601.f } )
        {
            F32       value   = original;
            const F32 minimum = original > 600.f ? 0.f : 0.01f;
            const F32 maximum = original > 600.f ? 600.f : 100.f;
            RecordPropertyEdits( edits,        //state
                                 1u,           //activatedItem
                                 0u,           //deactivatedItem
                                 false,        //deactivatedAfterEdit
                                 false,        //reset
                                 original,     //previous
                                 value,        //current
                                 record );     //record
            ClampPropertyEdit<1>( value, minimum, maximum, false, false );
            CHECK( value == original );
            RecordPropertyEdits( edits,        //state
                                 0u,           //activatedItem
                                 1u,           //deactivatedItem
                                 false,        //deactivatedAfterEdit
                                 false,        //reset
                                 original,     //previous
                                 value,        //current
                                 record );     //record
            ClampPropertyEdit<1>( value, minimum, maximum, true, false );
            CHECK( value == ( original == 0.f ? minimum : maximum ) );
        }

        float2 values{ -1.f, 2.f };
        ClampPropertyEdit<2>( values, 0.f, 1.f, false, false );
        CHECK( values.x == -1.f );
        CHECK( values.y == 2.f );
        ClampPropertyEdit<2>( values, 0.f, 1.f, false, true );
        CHECK( values.x == 0.f );
        CHECK( values.y == 1.f );
    }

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

    TEST_CASE("A blocked undo entry stays on the stack until it can run", "[editor][undo]")
    {
        UndoManager history(4u);
        I32 value = 2;
        string reason = "busy";
        UndoEntry<I32> entry = {};
        entry._oldVal = 1;
        entry._newVal = 2;
        entry._dataSetter = [&value](const I32& newValue) { value = newValue; };
        entry._blockedReason = [&reason]() { return reason; };
        history.registerUndoEntry(entry);

        CHECK(history.undoBlockedReason() == "busy");
        CHECK_FALSE(history.Undo());
        CHECK(value == 2);
        CHECK(history.UndoStackSize() == 1u);
        CHECK(history.RedoStackSize() == 0u);

        reason.clear();
        CHECK(history.undoBlockedReason().empty());
        REQUIRE(history.Undo());
        CHECK(value == 1);

        reason = "busy";
        CHECK(history.undoBlockedReason().empty());
        CHECK(history.redoBlockedReason() == "busy");
        CHECK_FALSE(history.Redo());
        CHECK(value == 1);
        CHECK(history.RedoStackSize() == 1u);

        reason.clear();
        REQUIRE(history.Redo());
        CHECK(value == 2);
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
        state._cullMode = CullMode::BACK;
        state._fillMode = FillMode::SOLID;
        material.setRenderStateBlock( state, edited._stage, edited._passType, edited._variant );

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

    TEST_CASE( "An undo entry that can't be applied keeps its place in the history", "[editor][undo]" )
    {
        I32  value    = 2;
        bool writable = false;

        UndoEntry<I32> entry;
        entry._oldVal     = 1;
        entry._newVal     = 2;
        entry._dataSetter = [&value]( const I32& newValue ) { value = newValue; };
        entry._canApply   = [&writable]() { return writable; };

        UndoManager history( 2u );
        history.registerUndoEntry( entry );
        CHECK_FALSE( history.Undo() );
        CHECK( value == 2 );
        writable = true;
        REQUIRE( history.Undo() );
        CHECK( value == 1 );

        writable = false;
        CHECK_FALSE( history.Redo() );
        CHECK( value == 1 );
        writable = true;
        REQUIRE( history.Redo() );
        CHECK( value == 2 );
    }

    TEST_CASE( "Undo and redo of a render state also restore whether it was set by hand", "[editor][undo][materials]" )
    {
        const RenderStagePass pass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        Material material{ ResourceDescriptor<Material>{ "render-state-undo" } };
        UndoManager history( 2u );
        const auto edit = [&material, &history, pass]( const CullMode mode )
        {
            RenderStateBlock state = material.getOrCreateRenderStateBlock( pass );
            UndoEntry<I32> entry;
            entry._oldVal     = to_I32( state._cullMode );
            entry._newVal     = to_I32( mode );
            entry._dataSetter = RenderStateUndoSetter( &material, pass, &RenderStateBlock::_cullMode );
            state._cullMode   = mode;
            material.setRenderStateBlock( state, pass._stage, pass._passType, pass._variant );
            history.registerUndoEntry( entry );
        };
        const auto cullMode = [&material, pass]( const bool doubleSided )
        {
            material.properties().doubleSided( doubleSided );
            material.clearRenderStates();
            return material.getOrCreateRenderStateBlock( pass )._cullMode;
        };

        // Making the material double-sided changes the computed value from BACK to NONE. Undo does not know about it.
        REQUIRE( cullMode( false ) == CullMode::BACK );
        edit( CullMode::NONE );

        SECTION( "An earlier edit stays" )
        {
            REQUIRE( cullMode( true ) == CullMode::NONE );
            edit( CullMode::FRONT );
            REQUIRE( history.Undo() );
            CHECK( cullMode( false ) == CullMode::NONE );
        }
        SECTION( "An earlier edit comes back when a later one had removed it" )
        {
            edit( CullMode::BACK );
            REQUIRE( material.editedRenderStateFields( pass ) == 0u );
            REQUIRE( cullMode( true ) == CullMode::NONE );
            REQUIRE( history.Undo() );
            CHECK( cullMode( false ) == CullMode::NONE );
            REQUIRE( history.Redo() );
            CHECK( material.editedRenderStateFields( pass ) == 0u );
        }
        SECTION( "Without an earlier edit nothing stays" )
        {
            REQUIRE( cullMode( true ) == CullMode::NONE );
            REQUIRE( history.Undo() );
            CHECK( material.editedRenderStateFields( pass ) == 0u );
            CHECK( cullMode( true ) == CullMode::NONE );
            CHECK( cullMode( false ) == CullMode::BACK );
        }
        SECTION( "Redo brings the edit back" )
        {
            REQUIRE( history.Undo() );
            REQUIRE( cullMode( true ) == CullMode::NONE );
            REQUIRE( history.Redo() );
            CHECK( cullMode( false ) == CullMode::NONE );
        }
    }

    TEST_CASE( "Undo of a render state that a depth-first cutout hides restores the saved value", "[editor][undo][materials]" )
    {
        const RenderStagePass depthPass{ RenderStage::DISPLAY, RenderPassType::PRE_PASS };
        const auto zBiasAfterReload = [depthPass]( const Material& material )
        {
            XML::Document tree;
            const XML::Node savedMaterial = tree.root().appendChild( "Material" );
            material.saveToXML( savedMaterial );
            Material loaded{ ResourceDescriptor<Material>{ "hidden-render-state-load" } };
            loaded.loadFromXML( savedMaterial );
            loaded.properties().alphaTested( false );
            const U32 updateResult = loaded.update( 0u );
            DIVIDE_UNUSED( updateResult );
            loaded.clearRenderStates();
            return loaded.getOrCreateRenderStateBlock( depthPass )._zBias;
        };

        Material material{ ResourceDescriptor<Material>{ "hidden-render-state-undo" } };
        material.properties().alphaTested( true );
        material.properties().baseColour( FColour4( 1.f, 1.f, 1.f, 0.5f ) );
        const U32 updateResult = material.update( 0u );
        DIVIDE_UNUSED( updateResult );
        REQUIRE( material.hasAlphaTestedDepthPass( depthPass._stage ) );

        UndoManager history( 2u );
        const auto edit = [&material, &history, depthPass]( const F32 newValue )
        {
            RenderStateBlock state = material.getOrCreateRenderStateBlock( depthPass );
            const F32 oldValue     = state._zBias;
            UndoEntry<F32> entry;
            entry._oldVal     = oldValue;
            entry._newVal     = newValue;
            entry._dataSetter = RenderStateUndoSetter( &material, depthPass, &RenderStateBlock::_zBias );
            state._zBias = newValue;
            material.setRenderStateBlock( state, depthPass._stage, depthPass._passType, depthPass._variant );
            REQUIRE( COMPARE( material.getOrCreateRenderStateBlock( depthPass )._zBias, 0.f ) );

            history.registerUndoEntry( entry );
        };

        edit( 1.f );
        CHECK( COMPARE( zBiasAfterReload( material ), 1.f ) );

        SECTION( "Without an earlier edit nothing stays" )
        {
            REQUIRE( history.Undo() );
            CHECK( material.editedRenderStateFields( depthPass ) == 0u );
            CHECK( COMPARE( zBiasAfterReload( material ), 0.f ) );
            REQUIRE( history.Redo() );
            CHECK( COMPARE( zBiasAfterReload( material ), 1.f ) );
        }
        SECTION( "An earlier hidden edit comes back" )
        {
            edit( 2.f );
            CHECK( COMPARE( zBiasAfterReload( material ), 2.f ) );
            REQUIRE( history.Undo() );
            CHECK( COMPARE( zBiasAfterReload( material ), 1.f ) );
            REQUIRE( history.Undo() );
            CHECK( COMPARE( zBiasAfterReload( material ), 0.f ) );
            REQUIRE( history.Redo() );
            REQUIRE( history.Redo() );
            CHECK( COMPARE( zBiasAfterReload( material ), 2.f ) );
        }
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

    TEST_CASE("A group is undone as one and outlives its removed members", "[editor][undo]")
    {
        UndoManager history(4u);
        std::array<int, 3> values{ 10, 20, 30 };
        UndoGroup group;
        group._name = "All";
        for (size_t i = 0u; i < values.size(); ++i)
        {
            UndoEntry<int> entry;
            entry._ownerGUID = to_I64(i);
            entry._oldVal = values[i];
            entry._newVal = 7;
            entry._dataSetter = [&value = values[i]](const int& restored) { value = restored; };
            group._entries.push_back(std::make_shared<UndoEntry<int>>(entry));
            values[i] = 7;
        }
        history.registerUndoGroup(group);
        history.registerUndoGroup({});
        CHECK(history.UndoStackSize() == 1u);

        REQUIRE(history.Undo());
        CHECK(history.lasActionName() == "All");
        CHECK(values == std::array{ 10, 20, 30 });
        REQUIRE(history.Redo());
        CHECK(values == std::array{ 7, 7, 7 });

        history.removeEntriesForOwner(1);
        REQUIRE(history.Undo());
        CHECK(values == std::array{ 10, 7, 30 });

        history.removeEntriesForOwner(0);
        CHECK(history.RedoStackSize() == 1u);
        history.removeEntriesForOwner(2);
        CHECK(history.RedoStackSize() == 0u);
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

    TEST_CASE( "A camera field shows what its edit did and can be undone", "[editor][undo][camera]" )
    {
        constexpr const char* CAMERA_NAME = "property-window-camera-field";
        static constexpr F32  NEW_RADIUS  = 2.f;

        Camera* camera = Camera::CreateCamera( CAMERA_NAME, Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };
        const CameraEditTarget target{ _ID( CAMERA_NAME ), camera->getGUID() };
        const F32 original = camera->minRadius();
        REQUIRE( original != NEW_RADIUS );

        F32 shown = original;
        EditorComponentField field{};
        field._data = &shown;
        SECTION( "The field takes the new value" )
        {
            BindCameraField<F32>( field, target, []( Camera& live, const F32 value )
            {
                live.minRadius( value );
            } );
            field.set( NEW_RADIUS );
        }
        SECTION( "The field takes what the writer made of it" )
        {
            BindCameraField<F32>( field, target, []( Camera& live, const F32 value )
            {
                live.minRadius( std::min( value, NEW_RADIUS ) );
                return live.minRadius();
            } );
            field.set( NEW_RADIUS * 2.f );
        }
        CHECK( camera->minRadius() == NEW_RADIUS );
        CHECK( field.get<F32>() == NEW_RADIUS );

        // Undo runs when the field is long gone
        const auto undoSetter = field._undoDataSetterFactory( &original, &NEW_RADIUS );
        field = {};
        undoSetter( &original );
        CHECK( camera->minRadius() == original );
        CHECK( shown == NEW_RADIUS );
    }

    TEST_CASE( "Undo restores a camera plane outside the limits of its field", "[editor][undo][camera]" )
    {
        constexpr const char* CAMERA_NAME         = "property-window-camera-lens";
        constexpr F32         ORIGINAL_NEAR_PLANE = 0.01f;
        constexpr F32         TYPED_NEAR_PLANE    = 0.05f;

        Camera* camera = Camera::CreateCamera( CAMERA_NAME, Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };
        camera->setProjection( 1.f, Angle::DEGREES_F{ 60.f }, float2{ ORIGINAL_NEAR_PLANE, 80.f } );

        F32 shown = ORIGINAL_NEAR_PLANE;
        EditorComponentField field{};
        field._data = &shown;
        const CameraEditTarget target{ _ID( CAMERA_NAME ), camera->getGUID() };
        BindCameraLensField<CameraLensField::NEAR_PLANE>( field, target );
        const auto setter = field._undoDataSetterFactory( &ORIGINAL_NEAR_PLANE, &TYPED_NEAR_PLANE );

        field.set( TYPED_NEAR_PLANE );
        CHECK( camera->snapshot()._zPlanes.min == Camera::s_minNearZ );
        CHECK( shown == Camera::s_minNearZ );
        setter( &ORIGINAL_NEAR_PLANE );
        CHECK( camera->snapshot()._zPlanes.min == ORIGINAL_NEAR_PLANE );
        setter( &TYPED_NEAR_PLANE );
        CHECK( camera->snapshot()._zPlanes.min == Camera::s_minNearZ );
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
        const FColour3 black = WithEmissiveStrength( tint, 0.f );
        CHECK( std::max( { black.r, black.g, black.b } ) == 0.f );
        CHECK( COMPARE( WithEmissiveStrength( FColour3{}, -1.f ), FColour3{} ) );
        CHECK_FALSE( COMPARE( WithEmissiveStrength( FColour3{}, 0.1f ), FColour3{} ) );
    }
}
