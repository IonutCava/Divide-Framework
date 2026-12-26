// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Components/Headers/TransformEdit.h"
#include "UnitTests/Test-Engine/TransformTestHelpers.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    namespace
    {
        constexpr F32 FILE_X = 1.f;
        constexpr F32 EDITED_X = 5.f;

        [[nodiscard]] U64 FileIDAt( const F32 x )
        {
            return TransformEdit::FileID( float3{ x, 0.f, 0.f }, vec3<Angle::DEGREES_F>{}, VECTOR3_UNIT );
        }

        /// One node between the start and the end of a session, placed by its scene file
        struct Session
        {
            explicit Session( const F32 fileX )
            {
                _values._translation.x = fileX;
                _edit.onFileRead( FileIDAt( fileX ) );
            }

            Session( const F32 fileX, ByteBuffer state )
                : Session( fileX )
            {
                _loadResult = _edit.load( state, _values );
            }

            void editTo( const F32 x )
            {
                _values._translation.x = x;
                _edit.onEdited( _values, to_U32( TransformType::ALL ) );
            }

            /// Collects the node for the scene file, placed at x there
            void startFileWrite( const F32 x )
            {
                TransformValues values{};
                values._translation.x = x;
                _edit.onFileWriteStart( FileIDAt( x ), values );
            }

            /// Moves the node like physics does
            void moveTo( const F32 x ) { _values._translation.x = x; }

            [[nodiscard]] ByteBuffer save() const
            {
                ByteBuffer state;
                _edit.save( state );
                return state;
            }

            [[nodiscard]] F32 x() const { return _values._translation.x; }

            TransformValues           _values{};
            TransformEdit             _edit{};
            TransformEdit::LoadResult _loadResult = TransformEdit::LoadResult::NONE;
        };
    }

    TEST_CASE( "A transform edit survives every later save of the scene state", "[transform_edit]" )
    {
        Session first{ FILE_X };
        first.editTo( EDITED_X );
        DIVIDE_UNUSED( first.save() );

        const Session second{ FILE_X, first.save() };
        CHECK( second._loadResult == TransformEdit::LoadResult::RESTORED );
        CHECK( second.x() == EDITED_X );

        // No new edit in the second session
        DIVIDE_UNUSED( second.save() );
        const Session third{ FILE_X, second.save() };
        CHECK( third._loadResult == TransformEdit::LoadResult::RESTORED );
        CHECK( third.x() == EDITED_X );
    }

    TEST_CASE( "The scene state restores every part of an edited transform", "[transform_edit]" )
    {
        Session first{ FILE_X };
        first._values._translation = float3{ 1.f, 2.f, 3.f };
        first._values._scale = float3{ 4.f, 5.f, 6.f };
        first._values._orientation.set( 0.f, 0.6f, 0.f, 0.8f );
        first._edit.onEdited( first._values, to_U32( TransformType::ALL ) );

        const Session second{ FILE_X, first.save() };
        CHECK( second._values == first._values );
    }

    TEST_CASE( "Movement that is not an edit stays out of the scene state", "[transform_edit]" )
    {
        Session first{ FILE_X };
        first.moveTo( EDITED_X );

        const Session second{ FILE_X, first.save() };
        CHECK( second._loadResult == TransformEdit::LoadResult::NONE );
        CHECK( second.x() == FILE_X );
    }

    TEST_CASE( "The scene state keeps an edit as it was made, wherever the node moves later", "[transform_edit]" )
    {
        constexpr F32 MOVED_X = 9.f;

        Session first{ FILE_X };
        first.editTo( EDITED_X );
        first.moveTo( MOVED_X );

        Session second{ FILE_X, first.save() };
        CHECK( second.x() == EDITED_X );
        second.moveTo( MOVED_X );
        CHECK( Session{ FILE_X, second.save() }.x() == EDITED_X );

        // An edit of the scale leaves the position alone, wherever the node is by now
        second._values._scale = float3{ 2.f };
        second._edit.onEdited( second._values, to_U32( TransformType::SCALE ) );
        const Session third{ FILE_X, second.save() };
        CHECK( third.x() == EDITED_X );
        CHECK( third._values._scale == float3{ 2.f } );
    }

    TEST_CASE( "Writing the scene file ends a transform edit", "[transform_edit]" )
    {
        Session first{ FILE_X };
        first.editTo( EDITED_X );
        const ByteBuffer stateBeforeWrite = first.save();
        first.startFileWrite( EDITED_X );

        SECTION( "The file has the edit" )
        {
            first._edit.onFileWriteEnd( first._edit.pendingFileID() );
            CHECK_FALSE( first._edit.edited() );
            CHECK( Session{ EDITED_X, first.save() }.x() == EDITED_X );

            // The session ended before it saved its state again
            CHECK( Session{ EDITED_X, stateBeforeWrite }.x() == EDITED_X );
        }

        SECTION( "The file has the node's default instead" )
        {
            first.startFileWrite( FILE_X );
            first._edit.onFileWriteEnd( first._edit.pendingFileID() );
            CHECK( Session{ FILE_X, first.save() }.x() == EDITED_X );
        }

        SECTION( "The write failed" )
        {
            first._edit.onFileWriteEnd( 0u );
            CHECK( Session{ FILE_X, first.save() }.x() == EDITED_X );
        }

        SECTION( "The node was edited again during the write" )
        {
            constexpr F32 LATER_X = 9.f;
            first.editTo( LATER_X );
            first._edit.onFileWriteEnd( first._edit.pendingFileID() );
            CHECK( Session{ EDITED_X, first.save() }.x() == LATER_X );
        }

        SECTION( "The node was edited again after the write" )
        {
            constexpr F32 LATER_X = 9.f;
            first._edit.onFileWriteEnd( first._edit.pendingFileID() );
            first.editTo( LATER_X );
            CHECK( Session{ EDITED_X, first.save() }.x() == LATER_X );
        }

        SECTION( "A later write without this node changes nothing" )
        {
            first._edit.onFileWriteEnd( 0u );
            first._edit.onFileWriteEnd( first._edit.pendingFileID() );
            CHECK( Session{ FILE_X, first.save() }.x() == EDITED_X );
        }
    }

    TEST_CASE( "A node keeps its transform edit when another node's values replace it in a shared file", "[transform_edit]" )
    {
        constexpr F32 OTHER_X = 9.f;

        Session first{ FILE_X };
        first.editTo( EDITED_X );
        first.startFileWrite( EDITED_X );
        first._edit.onFileWriteEnd( FileIDAt( OTHER_X ) );
        CHECK( first._edit.edited() );

        const Session second{ OTHER_X, first.save() };
        CHECK( second._loadResult == TransformEdit::LoadResult::RESTORED );
        CHECK( second.x() == EDITED_X );
    }

    TEST_CASE( "A transform edit survives a session that could not read the scene file", "[transform_edit]" )
    {
        Session first{ FILE_X };
        first.editTo( EDITED_X );

        // The node's file did not load, so nothing called onFileRead
        TransformEdit unread{};
        TransformValues values{};
        ByteBuffer state = first.save();
        CHECK( unread.load( state, values ) == TransformEdit::LoadResult::RESTORED );
        CHECK( values._translation.x == EDITED_X );
        ByteBuffer laterState;
        unread.save( laterState );

        SECTION( "The file is readable again" )
        {
            const Session later{ FILE_X, laterState };
            CHECK( later._loadResult == TransformEdit::LoadResult::RESTORED );
            CHECK( later.x() == EDITED_X );
        }

        SECTION( "The file has another transform by then" )
        {
            constexpr F32 NEW_FILE_X = 7.f;
            const Session later{ NEW_FILE_X, laterState };
            CHECK( later._loadResult == TransformEdit::LoadResult::OUTDATED );
            CHECK( later.x() == NEW_FILE_X );
        }
    }

    TEST_CASE( "A changed scene file wins over an older transform edit", "[transform_edit]" )
    {
        constexpr F32 NEW_FILE_X = 7.f;

        Session first{ FILE_X };
        first.editTo( EDITED_X );

        const Session second{ NEW_FILE_X, first.save() };
        CHECK( second._loadResult == TransformEdit::LoadResult::OUTDATED );
        CHECK( second.x() == NEW_FILE_X );
        CHECK_FALSE( second._edit.edited() );
    }

    TEST_CASE( "Reading a node from the scene file again drops its transform edit", "[transform_edit]" )
    {
        Session session{ FILE_X };
        session.editTo( EDITED_X );
        session._edit.onFileRead( FileIDAt( FILE_X ) );
        CHECK_FALSE( session._edit.edited() );
    }

    TEST_CASE( "A node without a transform in the scene file keeps its edit", "[transform_edit]" )
    {
        TransformValues values{};
        values._translation.x = EDITED_X;
        TransformEdit saved{};
        saved.onEdited( values, to_U32( TransformType::ALL ) );
        ByteBuffer state;
        saved.save( state );

        TransformEdit loaded{};
        TransformValues loadedValues{};
        CHECK( loaded.load( state, loadedValues ) == TransformEdit::LoadResult::RESTORED );
        CHECK( loadedValues._translation.x == EDITED_X );
    }

    TEST_CASE( "A transform component recognises the scene file that it wrote", "[transform_edit][transform][serialisation]" )
    {
        using Attorney::TransformComponentTestAccess;

        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };

        // Values without an exact short decimal form
        TransformValues fileValues{};
        fileValues._translation = float3{ 1.f / 3.f, -1234.567f, 1e-7f };
        fileValues._scale = float3{ 0.1f, 0.7f, 3.3f };
        fileValues._orientation.fromEuler( Angle::to_RADIANS( vec3<Angle::DEGREES_F>{ 12.3f, 45.6f, -78.9f } ) );
        TransformValues editedValues = fileValues;
        editedValues._translation.x = EDITED_X;

        const UnitTests::TransformOnlyNode saved{ context };
        TransformComponentTestAccess::Edit( saved.transform(), fileValues );
        TransformComponentTestAccess::ResolvePendingValues( saved.transform() );
        XML::Document written;
        saved.transform().saveToXML( written.root() );
        TransformComponentTestAccess::EndFileWrite( saved.transform(), true );
        TransformComponentTestAccess::Edit( saved.transform(), editedValues );
        ByteBuffer state;
        REQUIRE( saved.transform().saveCache( state ) );

        XML::Document file;
        REQUIRE( file.parse( written.toString( XML::Indent::TAB ), XML::Whitespace::KEEP, "node" ) );
        const UnitTests::TransformOnlyNode loaded{ context };
        loaded.transform().loadFromXML( file.root() );

        SECTION( "The edit after the write returns" )
        {
            REQUIRE( loaded.transform().loadCache( state ) );
            CHECK( TransformComponentTestAccess::PendingLocalValues( loaded.transform() )._translation.x == EDITED_X );
        }

        SECTION( "The edit does not replace a transform that someone changed in the file" )
        {
            const XML::Node position = file.root().child( "TRANSFORM" ).child( "Transform" ).child( "position" );
            REQUIRE( position.valid() );
            REQUIRE( position.setAttribute( "y", 8.f ) );
            loaded.transform().loadFromXML( file.root() );
            REQUIRE( loaded.transform().loadCache( state ) );
            const TransformValues values = TransformComponentTestAccess::PendingLocalValues( loaded.transform() );
            CHECK( values._translation.x == fileValues._translation.x );
            CHECK( values._translation.y == 8.f );
        }
    }

    TEST_CASE( "The scene file gets a transform edit that no update has resolved yet", "[transform_edit][transform][serialisation]" )
    {
        using Attorney::TransformComponentTestAccess;

        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };

        TransformValues editedValues{};
        editedValues._translation = float3{ EDITED_X, 2.f, 3.f };
        editedValues._scale = float3{ 2.f, 3.f, 4.f };
        editedValues._orientation.set( 0.f, 0.6f, 0.f, 0.8f );

        const UnitTests::TransformOnlyNode saved{ context };
        TransformComponentTestAccess::Edit( saved.transform(), editedValues );
        XML::Document file;
        saved.transform().saveToXML( file.root() );

        const UnitTests::TransformOnlyNode loaded{ context };
        loaded.transform().loadFromXML( file.root() );
        const TransformValues values = TransformComponentTestAccess::PendingLocalValues( loaded.transform() );
        CHECK( values._translation == editedValues._translation );
        CHECK( values._scale == editedValues._scale );
        CHECK( values._orientation.compare( editedValues._orientation, 0.01f ) );
    }

    TEST_CASE( "Any part of a transform changes its scene file ID", "[transform_edit]" )
    {
        const float3 position{ 1.f, 2.f, 3.f };
        const vec3<Angle::DEGREES_F> orientation{ 10.f, 20.f, 30.f };
        const U64 id = TransformEdit::FileID( position, orientation, VECTOR3_UNIT );

        CHECK( id == TransformEdit::FileID( position, orientation, VECTOR3_UNIT ) );
        CHECK( id != TransformEdit::FileID( float3{ 1.f, 2.f, 3.5f }, orientation, VECTOR3_UNIT ) );
        CHECK( id != TransformEdit::FileID( position, vec3<Angle::DEGREES_F>{ 10.f, 20.f, 31.f }, VECTOR3_UNIT ) );
        CHECK( id != TransformEdit::FileID( position, orientation, float3{ 1.f, 1.f, 2.f } ) );
    }
} //namespace Divide
