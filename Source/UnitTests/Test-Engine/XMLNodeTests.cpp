// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/AllocationTrackerTestAccess.h"

#include "Platform/File/Headers/FileManagement.h"
#include "UnitTests/Test-Platform/TemporaryDirectory.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    namespace
    {
        const std::filesystem::path FixtureDirectory = std::filesystem::path{ __FILE__ }.parent_path() / "XMLGoldenFixtures";

        struct ConsoleErrorCapture
        {
            ConsoleErrorCapture()
                : _out( std::cout.rdbuf() )
                , _err( std::cerr.rdbuf() )
                , _previousPrintToConsole( Console::IsFlagSet( Console::Flags::PRINT_TO_STD_CONSOLE ) )
            {
#if defined(IS_WINDOWS_BUILD)
                constexpr const char* nullDevice = "NUL";
#else
                constexpr const char* nullDevice = "/dev/null";
#endif
                Console::Start( ResourcePath{}, nullDevice, nullDevice, false );
                std::cout.rdbuf( _out );
                std::cerr.rdbuf( _err );
                Console::ToggleFlag( Console::Flags::PRINT_TO_STD_CONSOLE, false );
                _id = Console::BindConsoleOutput( [this]( const Console::OutputEntry& entry )
                {
                    if ( entry._type == Console::EntryType::ERR )
                    {
                        _errors.emplace_back( entry._text.c_str() );
                    }
                } );
            }

            ~ConsoleErrorCapture()
            {
                auto ret = Console::UnbindConsoleOutput( _id );
                DIVIDE_UNUSED( ret );
                Console::Flush();
                Console::Stop();
                std::cout.rdbuf( _out );
                std::cerr.rdbuf( _err );
                Console::ToggleFlag( Console::Flags::PRINT_TO_STD_CONSOLE, _previousPrintToConsole );
            }

            vector<string> _errors;
            size_t _id{ SIZE_MAX };
            std::streambuf* _out{ nullptr };
            std::streambuf* _err{ nullptr };
            bool _previousPrintToConsole{ false };
        };

        [[nodiscard]] string FixtureFileName( const char* shape )
        {
            return string{ shape } + ".xml";
        }

        [[nodiscard]] string ReadFixture( const char* shape )
        {
            string contents;
            REQUIRE( readFile( ResourcePath{ FixtureDirectory.string() }, FixtureFileName( shape ), FileType::BINARY, contents ) == FileError::NONE );
            return contents;
        }

        [[nodiscard]] string SaveAndReload( const XML::Document& document, const XML::Whitespace whitespace )
        {
            const string saved = document.toString( XML::Indent::TAB );
            XML::Document reloaded{};
            REQUIRE( reloaded.parse( saved, whitespace, "reloaded" ) );
            return reloaded.toString( XML::Indent::TAB );
        }
    } // namespace

    TEST_CASE( "XML value parsing follows the recorded Boost rules without the locale", "[xml][xml_node]" )
    {
        bool flag = false;
        CHECK( ( XML::ParseValue( "1", flag ) && flag ) );
        CHECK( ( XML::ParseValue( "0", flag ) && !flag ) );
        CHECK( ( XML::ParseValue( "true", flag ) && flag ) );
        CHECK( ( XML::ParseValue( " false ", flag ) && !flag ) );
        for ( const char* rejected : { "TRUE", "True", "yes", "2", "-1", "" } )
        {
            INFO( "bool text [" << rejected << "]" );
            CHECK_FALSE( XML::ParseValue( rejected, flag ) );
        }

        I32 signedValue = 0;
        CHECK( ( XML::ParseValue( " 42 ", signedValue ) && signedValue == 42 ) );
        CHECK( ( XML::ParseValue( "+42", signedValue ) && signedValue == 42 ) );
        CHECK( ( XML::ParseValue( "-7", signedValue ) && signedValue == -7 ) );
        for ( const char* rejected : { "42abc", "4.5", "", "+-1", "0x10", "2147483648" } )
        {
            INFO( "integer text [" << rejected << "]" );
            CHECK_FALSE( XML::ParseValue( rejected, signedValue ) );
        }

        U32 unsignedValue = 9u;
        CHECK_FALSE( XML::ParseValue( "-1", unsignedValue ) );
        CHECK( unsignedValue == 9u );
        U8 smallValue = 0u;
        CHECK_FALSE( XML::ParseValue( "256", smallValue ) );
        size_t sizeValue = 0u;
        CHECK( ( XML::ParseValue( "123", sizeValue ) && sizeValue == 123u ) );

        F32 floatValue = 0.f;
        CHECK( ( XML::ParseValue( " 0.5 ", floatValue ) && floatValue == 0.5f ) );
        CHECK( ( XML::ParseValue( "+0.5", floatValue ) && floatValue == 0.5f ) );
        CHECK( ( XML::ParseValue( ".5", floatValue ) && floatValue == 0.5f ) );
        CHECK( ( XML::ParseValue( "5.", floatValue ) && floatValue == 5.f ) );
        CHECK( ( XML::ParseValue( "1e3", floatValue ) && floatValue == 1000.f ) );
        CHECK( ( XML::ParseValue( "1e-40", floatValue ) && floatValue > 0.f ) );
        for ( const char* rejected : { "inf", "nan", "1,5", "0x10", "1e40", "1e-50", "", "-", "++5", "+ 5", "- 5", "--5", "-+5" } )
        {
            INFO( "float text [" << rejected << "]" );
            CHECK_FALSE( XML::ParseValue( rejected, floatValue ) );
        }

        D64 doubleValue = 0.0;
        CHECK( ( XML::ParseValue( "0.10000000000000001", doubleValue ) && doubleValue == 0.1 ) );
    }

    TEST_CASE( "XML value formatting keeps the digits Boost writes", "[xml][xml_node]" )
    {
        const auto format = []( const auto value )
        {
            XML::FormattedValue buffer{};
            const size_t length = XML::FormatValue( value, buffer );
            return string{ buffer.data(), length };
        };

        CHECK( format( true ) == "true" );
        CHECK( format( false ) == "false" );
        CHECK( format( I32{ -42 } ) == "-42" );
        CHECK( format( U64{ 18446744073709551615ull } ) == "18446744073709551615" );

        CHECK( format( 0.04f ) == "0.0399999991" );
        CHECK( format( 1.f / 3.f ) == "0.333333343" );
        CHECK( format( 1e-7f ) == "1.00000001e-07" );
        CHECK( format( 785.f ) == "785" );
        CHECK( format( 123456789.f ) == "123456792" );
        CHECK( format( -2.5f ) == "-2.5" );
        CHECK( format( 0.f ) == "0" );
        CHECK( format( 3.4028235e38f ) == "3.40282347e+38" );

        CHECK( format( 0.04 ) == "0.040000000000000001" );
        CHECK( format( 1.0 / 3.0 ) == "0.33333333333333331" );
        CHECK( format( 1e-7 ) == "9.9999999999999995e-08" );
        CHECK( format( 785.0 ) == "785" );

        for ( const F32 value : { 0.04f, 1.f / 3.f, 1e-7f, 785.f, 3.4028235e38f, -1234.5678f } )
        {
            F32 parsed = 0.f;
            REQUIRE( XML::ParseValue( format( value ), parsed ) );
            CHECK( parsed == value );
        }
    }

    TEST_CASE( "XML nodes read elements, attributes and typed values", "[xml][xml_node]" )
    {
        XML::Document document{};
        REQUIRE( document.parse( "<?xml version=\"1.0\"?>"
                                 "<scene name=\"War\" version=\"3\" scale=\"0.5\">"
                                 "<node name=\"a\"/><!-- between --><node name=\"b\"/><other/><node name=\"c\"/>"
                                 "<count>12</count><bad>twelve</bad><enabled>true</enabled>"
                                 "</scene>",
                                 XML::Whitespace::TRIM, "inline" ) );

        const XML::Node scene = document.root().child( "scene" );
        REQUIRE( scene.valid() );
        CHECK( scene.name() == "scene" );
        CHECK( scene.attribute( "name" ) == std::optional<std::string_view>{ "War" } );
        CHECK_FALSE( scene.attribute( "missing" ).has_value() );
        CHECK( scene.attribute( "version", 0 ) == 3 );
        CHECK( scene.attribute( "scale", 1.f ) == 0.5f );
        CHECK( scene.attribute( "name", 7 ) == 7 );
        CHECK_FALSE( scene.tryAttribute<I32>( "name" ).has_value() );

        CHECK( scene.child( "count" ).value( 0 ) == 12 );
        CHECK( scene.child( "bad" ).value( 5 ) == 5 );
        CHECK_FALSE( scene.child( "bad" ).tryValue<I32>().has_value() );
        CHECK( scene.child( "enabled" ).value( false ) );
        CHECK( scene.child( "missing" ).value( 9 ) == 9 );
        CHECK_FALSE( scene.child( "missing" ).child( "deeper" ).valid() );

        vector<string> names;
        for ( const XML::Node node : scene.children( "node" ) )
        {
            const std::string_view name = *node.attribute( "name" );
            names.emplace_back( name.data(), name.size() );
        }
        CHECK( names == vector<string>{ "a", "b", "c" } );

        size_t elementCount = 0u;
        for ( const XML::Node node : scene.children() )
        {
            CHECK_FALSE( node.name().empty() );
            ++elementCount;
        }
        CHECK( elementCount == 7u );
    }

    TEST_CASE( "XML nodes read and write tagged scalars through their value", "[xml][xml_node]" )
    {
        XML::Document document{};
        const XML::Node camera = document.root().appendChild( "camera" );
        REQUIRE( camera.setAttribute( "yaw", Angle::DEGREES_F{ 45.5f } ) );
        REQUIRE( camera.appendChild( "fov" ).setValue( Angle::DEGREES_F{ 60.f } ) );

        CHECK( camera.attribute( "yaw" ) == std::optional<std::string_view>{ "45.5" } );
        CHECK( camera.attribute( "yaw", Angle::DEGREES_F{ 0.f } ).value == 45.5f );
        CHECK( camera.attribute( "pitch", Angle::DEGREES_F{ 10.f } ).value == 10.f );
        CHECK( camera.child( "fov" ).value( Angle::DEGREES_F{ 0.f } ).value == 60.f );
        CHECK( camera.child( "missing" ).value( Angle::DEGREES_F{ 30.f } ).value == 30.f );
    }

    TEST_CASE( "XML nodes find the first child and copy subtrees", "[xml][xml_node]" )
    {
        XML::Document source{};
        REQUIRE( source.parse( "<!-- note --><settings a=\"1\"><grass density=\"2\">tall</grass></settings>", XML::Whitespace::TRIM, "source" ) );
        const XML::Node settings = source.root().firstChild();
        REQUIRE( settings.valid() );
        CHECK( settings.name() == "settings" );
        CHECK_FALSE( settings.child( "grass" ).firstChild().valid() );
        CHECK( settings.child( "grass" ).textOr( "short" ) == "tall" );
        CHECK( settings.child( "missing" ).textOr( "short" ) == "short" );

        XML::Document target{};
        const XML::Node copy = target.root().appendCopy( settings );
        REQUIRE( copy.valid() );
        CHECK( copy.attribute( "a", 0 ) == 1 );
        CHECK( copy.child( "grass" ).attribute( "density", 0 ) == 2 );
        REQUIRE( settings.setAttribute( "a", 5 ) );
        CHECK( copy.attribute( "a", 0 ) == 1 );
        CHECK_FALSE( XML::Node{}.appendCopy( settings ).valid() );
    }

    TEST_CASE( "XML whitespace modes match the Boost read modes", "[xml][xml_node]" )
    {
        constexpr std::string_view text = "<root a=\"  p   q  \" b=\"x\ty\nz\"><t>  x   y\n\tz  </t><w>   </w><n>one</n></root>";

        XML::Document trimmed{};
        REQUIRE( trimmed.parse( text, XML::Whitespace::TRIM, "trim" ) );
        const XML::Node trimmedRoot = trimmed.root().child( "root" );
        CHECK( trimmedRoot.child( "t" ).text() == "x y z" );
        CHECK( trimmedRoot.child( "w" ).text().empty() );
        CHECK( trimmedRoot.child( "n" ).text() == "one" );
        CHECK( trimmedRoot.attribute( "a" ) == std::optional<std::string_view>{ "  p   q  " } );
        CHECK( trimmedRoot.attribute( "b" ) == std::optional<std::string_view>{ "x\ty\nz" } );

        XML::Document kept{};
        REQUIRE( kept.parse( text, XML::Whitespace::KEEP, "keep" ) );
        const XML::Node keptRoot = kept.root().child( "root" );
        CHECK( keptRoot.child( "t" ).text() == "  x   y\n\tz  " );
        CHECK( keptRoot.child( "w" ).text() == "   " );
        CHECK( keptRoot.attribute( "a" ) == std::optional<std::string_view>{ "  p   q  " } );
        CHECK( keptRoot.attribute( "b" ) == std::optional<std::string_view>{ "x\ty\nz" } );
    }

    TEST_CASE( "XML case-insensitive documents match names in any case", "[xml][xml_node]" )
    {
        constexpr std::string_view text = "<config><runtime assetLoaderThreads=\"4\"><assetLoaderThreads>3</assetLoaderThreads></runtime></config>";

        XML::Document insensitive{ XML::KeyCase::INSENSITIVE };
        REQUIRE( insensitive.parse( text, XML::Whitespace::TRIM, "insensitive" ) );
        const XML::Node runtime = insensitive.root().child( "CONFIG" ).child( "Runtime" );
        CHECK( runtime.child( "AssetLoaderThreads" ).value( 0 ) == 3 );
        CHECK( runtime.attribute( "ASSETLOADERTHREADS", 0 ) == 4 );
        REQUIRE( runtime.setAttribute( "AssetLoaderThreads", 8 ) );
        CHECK( runtime.attribute( "assetLoaderThreads", 0 ) == 8 );
        CHECK( runtime.ensureChild( "ASSETLOADERTHREADS" ) == runtime.child( "assetLoaderThreads" ) );

        XML::Document utf8{ XML::KeyCase::INSENSITIVE };
        REQUIRE( utf8.parse( "<r><\xC3\xA9tat>1</\xC3\xA9tat><\xC3\x89tat>2</\xC3\x89tat></r>", XML::Whitespace::TRIM, "utf8" ) );
        CHECK_FALSE( utf8.root().child( "R" ).child( "abcd" ).valid() );
        CHECK( utf8.root().child( "R" ).child( "\xC3\x89TAT" ).value( 0 ) == 2 );

        XML::Document sensitive{};
        REQUIRE( sensitive.parse( text, XML::Whitespace::TRIM, "sensitive" ) );
        CHECK_FALSE( sensitive.root().child( "config" ).child( "runtime" ).child( "AssetLoaderThreads" ).valid() );
        CHECK( sensitive.root().child( "config" ).child( "runtime" ).child( "assetLoaderThreads" ).value( 0 ) == 3 );
    }

    TEST_CASE( "XML nodes list the attributes and children a reader does not know", "[xml][xml_node]" )
    {
        constexpr std::string_view text = "<rule field=\"slope\" fullTO=\"3\" weight=\"1\"><!-- note --><density/><Size/><extra/></rule>";
        constexpr std::array<std::string_view, 3u> attributes{ "field", "fullTo", "weight" };
        constexpr std::array<std::string_view, 2u> children{ "density", "size" };

        XML::Document sensitive{};
        REQUIRE( sensitive.parse( text, XML::Whitespace::TRIM, "sensitive" ) );
        const XML::Node rule = sensitive.root().child( "rule" );
        const vector<std::string_view> unknownAttributes = rule.unknownAttributes( attributes );
        REQUIRE( unknownAttributes.size() == 1u );
        CHECK( unknownAttributes[0] == "fullTO" );
        const vector<XML::Node> unknownChildren = rule.unknownChildren( children );
        REQUIRE( unknownChildren.size() == 2u );
        CHECK( unknownChildren[0].name() == "Size" );
        CHECK( unknownChildren[1].name() == "extra" );
        CHECK( rule.unknownAttributes( {} ).size() == 3u );

        XML::Document insensitive{ XML::KeyCase::INSENSITIVE };
        REQUIRE( insensitive.parse( text, XML::Whitespace::TRIM, "insensitive" ) );
        const XML::Node looseRule = insensitive.root().child( "rule" );
        CHECK( looseRule.unknownAttributes( attributes ).empty() );
        const vector<XML::Node> looseChildren = looseRule.unknownChildren( children );
        REQUIRE( looseChildren.size() == 1u );
        CHECK( looseChildren[0].name() == "extra" );

        CHECK( XML::Node{}.unknownAttributes( attributes ).empty() );
        CHECK( XML::Node{}.unknownChildren( children ).empty() );
    }

    TEST_CASE( "XML writes build trees that read back with the same data", "[xml][xml_node]" )
    {
        XML::Document document{};
        const XML::Node root = document.root().appendChild( "config" );
        REQUIRE( root.valid() );
        REQUIRE( root.setAttribute( "first", "1" ) );
        REQUIRE( root.setAttribute( "second", 2.5f ) );
        REQUIRE( root.setAttribute( "first", "one" ) );
        REQUIRE( root.appendComment( " settings " ) );
        REQUIRE( root.ensureChild( "window" ).ensureChild( "width" ).setValue( U32{ 1920u } ) );
        REQUIRE( root.ensureChild( "window" ).ensureChild( "fullscreen" ).setValue( true ) );
        REQUIRE( root.appendChild( "path" ).setText( "a < b & \"c\" 'd'" ) );
        const XML::Node removed = root.appendChild( "removed" );
        REQUIRE( root.removeChild( removed ) );

        const string saved = document.toString( XML::Indent::FOUR_SPACES );
        CHECK( saved.find( "first=\"one\" second=\"2.5\"" ) != string::npos );
        CHECK( saved.find( "<!-- settings -->" ) != string::npos );
        CHECK( saved.find( "a &lt; b &amp; \"c\" 'd'" ) != string::npos );
        CHECK( saved.find( "removed" ) == string::npos );
        CHECK( saved.find( "\n    <window>" ) != string::npos );

        XML::Document reloaded{};
        REQUIRE( reloaded.parse( saved, XML::Whitespace::TRIM, "saved" ) );
        const XML::Node config = reloaded.root().child( "config" );
        CHECK( config.attribute( "first" ) == std::optional<std::string_view>{ "one" } );
        CHECK( config.attribute( "second", 0.f ) == 2.5f );
        CHECK( config.child( "window" ).child( "width" ).value( 0u ) == 1920u );
        CHECK( config.child( "window" ).child( "fullscreen" ).value( false ) );
        CHECK( config.child( "path" ).text() == "a < b & \"c\" 'd'" );
        CHECK( reloaded.toString( XML::Indent::FOUR_SPACES ) == saved );

        const XML::Node invalid{};
        CHECK_FALSE( invalid.appendChild( "x" ).valid() );
        CHECK_FALSE( invalid.setText( "x" ) );
        CHECK_FALSE( document.root().setText( "not an element" ) );
    }

    TEST_CASE( "XML documents keep their nodes valid when moved", "[xml][xml_node]" )
    {
        XML::Document source{ XML::KeyCase::INSENSITIVE };
        REQUIRE( source.parse( "<a><b>5</b></a>", XML::Whitespace::TRIM, "move" ) );
        const XML::Node b = source.root().child( "a" ).child( "b" );

        XML::Document target{ std::move( source ) };
        CHECK( target.keyCase() == XML::KeyCase::INSENSITIVE );
        CHECK( b.value( 0 ) == 5 );
        CHECK( target.root().child( "A" ).child( "B" ) == b );

        source.clear();
        CHECK( source.root().valid() );
        CHECK_FALSE( source.root().child( "a" ).valid() );
    }

    TEST_CASE( "XML parse failures leave the document unchanged and log the position once", "[xml][xml_node]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        XML::Document document{};
        REQUIRE( document.parse( "<kept><value>1</value></kept>", XML::Whitespace::TRIM, "valid" ) );
        const string before = document.toString( XML::Indent::TAB );

        vector<string> errors;
        {
            ConsoleErrorCapture capture{};
            CHECK_FALSE( document.parse( "<a>\n  <b></c>\n</a>", XML::Whitespace::TRIM, "inline-malformed" ) );
            CHECK_FALSE( document.load( ResourcePath{ ( FixtureDirectory / "malformed-truncated.xml" ).string() }, XML::Whitespace::TRIM ) );
            CHECK_FALSE( document.load( ResourcePath{ ( FixtureDirectory / "missing-file.xml" ).string() }, XML::Whitespace::TRIM ) );
            Console::Flush();
            errors = capture._errors;
        }

        CHECK( document.toString( XML::Indent::TAB ) == before );
        CHECK( document.root().child( "kept" ).child( "value" ).value( 0 ) == 1 );

        REQUIRE( errors.size() == 3u );
        CHECK( errors[0].find( "inline-malformed" ) != string::npos );
        CHECK( errors[0].find( "line 2 column" ) != string::npos );
        CHECK( errors[1].find( "malformed-truncated.xml" ) != string::npos );
        CHECK( errors[1].find( "line " ) != string::npos );
        CHECK( errors[2].find( "not a regular file" ) != string::npos );

        for ( const char* shape : { "malformed-mismatched-tag", "malformed-unterminated-comment", "malformed-unquoted-attribute" } )
        {
            INFO( "malformed fixture " << shape );
            XML::Document fixture{};
            CHECK_FALSE( fixture.parse( ReadFixture( shape ), XML::Whitespace::TRIM, shape ) );
            CHECK( fixture.root().children().begin() == fixture.root().children().end() );
        }
    }

    TEST_CASE( "XML golden fixtures round-trip with the same data", "[xml][xml_node][golden]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        for ( const char* shape : { "scene-root", "node-graph", "terrain-descriptor", "material", "key-bindings", "config", "comment", "entities" } )
        {
            for ( const XML::Whitespace whitespace : { XML::Whitespace::TRIM, XML::Whitespace::KEEP } )
            {
                INFO( "golden fixture " << shape << ( whitespace == XML::Whitespace::TRIM ? " trimmed" : " kept" ) );
                XML::Document document{};
                REQUIRE( document.load( ResourcePath{ ( FixtureDirectory / FixtureFileName( shape ).c_str() ).string() }, whitespace ) );
                CHECK( document.root().children().begin() != document.root().children().end() );

                const string firstSave = document.toString( XML::Indent::TAB );
                CHECK( firstSave.starts_with( "<?xml version=\"1.0\"" ) );
                const string secondSave = SaveAndReload( document, whitespace );
                CHECK( firstSave == secondSave );
            }
        }

        XML::Document comments{};
        REQUIRE( comments.parse( ReadFixture( "comment" ), XML::Whitespace::TRIM, "comment" ) );
        CHECK( comments.toString( XML::Indent::TAB ).find( "<!--" ) != string::npos );

        XML::Document entities{};
        REQUIRE( entities.parse( ReadFixture( "entities" ), XML::Whitespace::TRIM, "entities" ) );
        const XML::Node node = entities.root().child( "entities" ).child( "node" );
        CHECK( node.attribute( "name" ) == std::optional<std::string_view>{ "Rock & Moss" } );
        CHECK( node.child( "note" ).text() == "a < b > c \"quoted\" 'single' A" );
    }

    TEST_CASE( "XML files keep names outside the system code page", "[xml][xml_node]" )
    {
        const TemporaryDirectory directory{ "divide-xml-names" };
        const ResourcePath file{ directory._path.fileSystemPath() / u8"\u753b\u50cf.xml" };

        XML::Document document;
        REQUIRE( document.parse( "<Icon>\xE7\x94\xBB\xE5\x83\x8F.png</Icon>", XML::Whitespace::KEEP, "names" ) );
        REQUIRE( document.save( file, XML::Indent::FOUR_SPACES ) );

        XML::Document loaded;
        string error;
        REQUIRE( loaded.load( file, XML::Whitespace::KEEP, &error ) );
        CHECK( loaded.root().child( "Icon" ).text() == "\xE7\x94\xBB\xE5\x83\x8F.png" );

        const ResourcePath malformed{ directory._path.fileSystemPath() / u8"\u753b.xml" };
        WriteBinary( directory._path, "malformed.xml", "<Icon>" );
        REQUIRE( movePath( directory._path / "malformed.xml", malformed ) == FileError::NONE );
        CHECK_FALSE( loaded.load( malformed, XML::Whitespace::KEEP, &error ) );
        CHECK_FALSE( error.empty() );
    }

    TEST_CASE( "XML files save and load through the file system", "[xml][xml_node]" )
    {
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path file = getTemporaryDirectory().fileSystemPath() / Util::StringFormat( "divide-xml-node-{}.xml", suffix ).c_str();
        SCOPE_EXIT
        {
            const FileError removeError = deleteFile( ResourcePath{ file } );
            DIVIDE_UNUSED( removeError );
        };

        XML::Document document{};
        REQUIRE( document.root().appendChild( "settings" ).ensureChild( "volume" ).setValue( 0.75f ) );
        REQUIRE( document.save( ResourcePath{ file.string() }, XML::Indent::TAB ) );

        XML::Document loaded{};
        REQUIRE( loaded.load( ResourcePath{ file.string() }, XML::Whitespace::TRIM ) );
        CHECK( loaded.root().child( "settings" ).child( "volume" ).value( 0.f ) == 0.75f );
        CHECK( loaded.toString( XML::Indent::TAB ) == document.toString( XML::Indent::TAB ) );
    }

#if DVD_ALLOCATION_TRACKING
    TEST_CASE( "XML parsing records its allocations under the pugixml origin", "[xml][xml_node][mid_frame_alloc]" )
    {
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        const string text = ReadFixture( "scene-root" );
        XML::Document document{};

        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        const bool parsed = document.parse( text, XML::Whitespace::TRIM, "tracked" );
        Attorney::AllocationTrackerTest::SuspendMidFrameTracking();
        {
            Attorney::AllocationTrackerTest::ScopedPresentationResume present{};
        }
        const Memory::FrameAllocationSnapshot snapshot = Attorney::AllocationTrackerTest::EndMidFrameTracking( true, 1u );

        CHECK( parsed );
        const Memory::AllocationBucket& bucket = snapshot._external[to_base( Memory::ExternalAllocationOrigin::PUGIXML )];
        CHECK( bucket._count > 0u );
        CHECK( bucket._bytes >= text.size() );
        CHECK( std::string_view{ Memory::ExternalAllocationOriginName( Memory::ExternalAllocationOrigin::PUGIXML ) } == "pugixml" );
    }
#endif //DVD_ALLOCATION_TRACKING
}
