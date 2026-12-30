// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Environment/Terrain/Headers/GroundMaterial.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/ImageTools.h"

namespace Divide
{
    namespace
    {
        constexpr U16 SOURCE_SIDE = 16u;

        /// A folder with source images, and two folders for the material
        class MaterialFixture
        {
        public:
            MaterialFixture()
                : _path( getTemporaryDirectory() / Util::StringFormat( "divide-ground-{}", std::chrono::steady_clock::now().time_since_epoch().count() ) )
                , _folders{ { { ._path = _path / "large", ._side = 32u }, { ._path = _path / "small", ._side = 8u } } }
            {
                platformInitRunListener::PlatformInit();
                REQUIRE( createDirectory( _path ) == FileError::NONE );
                _settings._colourFile = writeColour( "colour.png", SOURCE_SIDE, SOURCE_SIDE, { 200u, 100u, 50u, 255u } );
            }

            ~MaterialFixture()
            {
                const FileError removed = removeDirectory( _path );
                DIVIDE_UNUSED( removed );
            }

            [[nodiscard]] string writeColour( const std::string_view name, const U16 width, const U16 height, const std::array<U8, 4>& colour ) const
            {
                vector<U8> pixels( to_size( width ) * height * 4u );
                for ( size_t i = 0u; i < pixels.size(); ++i )
                {
                    pixels[i] = colour[i % 4u];
                }
                return write( name, ImageTools::EncodeRGBA8PNG( pixels, width, height ) );
            }

            [[nodiscard]] string writeGrey( const std::string_view name, const vector<U16>& pixels ) const
            {
                return write( name, ImageTools::EncodeGrey16PNG( pixels, SOURCE_SIDE, SOURCE_SIDE ) );
            }

            [[nodiscard]] bool create()
            {
                return WriteGroundMaterial( _settings, _folders, _error );
            }

            [[nodiscard]] vector<U8> read( const size_t folder, const std::string_view name ) const
            {
                vector<U8> pixels;
                U16        width  = 0u;
                U16        height = 0u;
                REQUIRE( ImageTools::LoadRGBA8( _folders[folder]._path, name, pixels, width, height ) );
                CHECK( width == _folders[folder]._side );
                CHECK( height == _folders[folder]._side );
                return pixels;
            }

            const ResourcePath                        _path;
            const std::array<GroundMaterialFolder, 2> _folders;
            GroundMaterialSettings                    _settings;
            string                                    _error;

        private:
            [[nodiscard]] string write( const std::string_view name, const vector<Byte>& content ) const
            {
                const std::array<std::span<const Byte>, 1u> parts{ { std::span{ content.data(), content.size() } } };
                REQUIRE( writeFileReplacing( _path, name, parts ) == FileError::NONE );
                return ( _path / name ).string();
            }
        };

        [[nodiscard]] bool IsNear( const U8 value, const I32 expected, const I32 tolerance = 2 ) noexcept
        {
            return std::abs( to_I32( value ) - expected ) <= tolerance;
        }
    }

    TEST_CASE_METHOD( MaterialFixture, "A ground material needs only a colour image", "[terrain][image]" )
    {
        _settings._roughness = 0.4f;
        REQUIRE( create() );

        for ( size_t folder = 0u; folder < _folders.size(); ++folder )
        {
            const vector<U8> colour = read( folder, "Albedo_roughness.png" );
            const vector<U8> normal = read( folder, "Normal.jpg" );
            const vector<U8> height = read( folder, "Displacement.png" );
            for ( size_t i = 0u; i < colour.size(); i += 4u )
            {
                REQUIRE( ( IsNear( colour[i], 200, 1 ) && IsNear( colour[i + 1u], 100, 1 ) && IsNear( colour[i + 2u], 50, 1 ) ) );
                REQUIRE( colour[i + 3u] == 102u );
                REQUIRE( ( IsNear( normal[i], 128 ) && IsNear( normal[i + 1u], 128 ) && IsNear( normal[i + 2u], 255 ) ) );
                REQUIRE( IsNear( height[i], 128, 1 ) );
            }
        }
    }

    TEST_CASE_METHOD( MaterialFixture, "Every image reaches the texture that uses it", "[terrain][image]" )
    {
        vector<U16> ramp( to_size( SOURCE_SIDE ) * SOURCE_SIDE );
        for ( size_t i = 0u; i < ramp.size(); ++i )
        {
            ramp[i] = to_U16( i / SOURCE_SIDE < SOURCE_SIDE / 2u ? 10000u : 14000u );
        }
        _settings._roughnessFile = writeGrey( "roughness.png", vector<U16>( ramp.size(), to_U16( 64u * 257u ) ) );
        _settings._heightFile    = writeGrey( "height.png", ramp );
        _settings._normalFile    = writeColour( "normal.png", SOURCE_SIDE, SOURCE_SIDE, { 128u, 192u, 192u, 255u } );

        SECTION( "The normal has unit length and points as drawn" )
        {
            REQUIRE( create() );
            const vector<U8> normal = read( 0u, "Normal.jpg" );
            CHECK( IsNear( normal[0], 128 ) );
            CHECK( IsNear( normal[1], 218 ) );
            CHECK( IsNear( normal[2], 218 ) );
        }

        SECTION( "Green that points down is turned around" )
        {
            _settings._isGreenDown = true;
            REQUIRE( create() );
            const vector<U8> normal = read( 0u, "Normal.jpg" );
            CHECK( IsNear( normal[1], 37 ) );
            CHECK( IsNear( normal[2], 218 ) );
        }

        SECTION( "Roughness goes to alpha" )
        {
            REQUIRE( create() );
            CHECK( read( 0u, "Albedo_roughness.png" )[3] == 64u );
            CHECK( read( 1u, "Albedo_roughness.png" )[3] == 64u );
        }

        SECTION( "Heights keep their differences around the middle" )
        {
            REQUIRE( create() );
            const vector<U8> height = read( 0u, "Displacement.png" );
            const size_t     low    = to_size( 8u ) * 32u * 4u;
            const size_t     high   = to_size( 24u ) * 32u * 4u;
            CHECK( IsNear( height[low], 120, 1 ) );
            CHECK( IsNear( height[high], 135, 1 ) );
        }
    }

    TEST_CASE( "A resized ground image still repeats without a seam", "[terrain][image]" )
    {
        constexpr U16 side = 16u;
        vector<U16> pixels( to_size( side ) * side, U16_ZERO );
        for ( size_t row = 0u; row < side; ++row )
        {
            pixels[row * side] = U16_MAX;
        }

        const vector<U16> resized = ImageTools::ResizeTileGrey16( pixels, side, side / 2u );
        CHECK( resized.front() > 0u );
        CHECK( resized[side / 2u - 1u] > 0u );
        CHECK( resized[side / 4u] == 0u );
    }

    TEST_CASE_METHOD( MaterialFixture, "A terrain layer keeps its usual image next to one with another extension", "[terrain][image]" )
    {
        REQUIRE( create() );
        const auto heightImage = [this]() { return GroundImage( _path, "small", "Displacement", "jpg" ); };
        CHECK( heightImage() == ResourcePath{ "small" } / "Displacement.png" );
        CHECK( GroundImage( _path, "small", "Albedo_roughness", "png" ) == ResourcePath{ "small" } / "Albedo_roughness.png" );
        CHECK( GroundImage( _path, "missing", "Normal", "jpg" ) == ResourcePath{ "std_default" } / "Normal.jpg" );

        REQUIRE( copyFile( _folders[1]._path, "Normal.jpg", _folders[1]._path, "Displacement.jpg", false ) == FileError::NONE );
        CHECK( heightImage() == ResourcePath{ "small" } / "Displacement.jpg" );
    }

    TEST_CASE_METHOD( MaterialFixture, "Only ground materials with a colour image are listed", "[terrain][image]" )
    {
        const ResourcePath materials  = _path / "materials";
        const ResourcePath unfinished = materials / "unfinished";
        const ResourcePath jpgOnly    = materials / "jpg";
        REQUIRE( createDirectory( materials ) == FileError::NONE );
        REQUIRE( createDirectory( unfinished ) == FileError::NONE );
        REQUIRE( createDirectory( jpgOnly ) == FileError::NONE );
        REQUIRE( WriteGroundMaterial( _settings, std::array<GroundMaterialFolder, 1>{ { { ._path = materials / "finished", ._side = 8u } } }, _error ) );
        REQUIRE( copyFile( materials / "finished", "Normal.jpg", unfinished, "Normal.jpg", false ) == FileError::NONE );
        REQUIRE( copyFile( materials / "finished", "Normal.jpg", jpgOnly, "Albedo_roughness.jpg", false ) == FileError::NONE );

        CHECK( GroundMaterialNames( materials ) == vector<string>{ "finished", "jpg" } );
    }

    TEST_CASE( "A ground material can't have the name of a channel without one", "[terrain]" )
    {
        platformInitRunListener::PlatformInit();
        CHECK( GroundMaterialNameProblem( "none" ) != nullptr );
        CHECK( GroundMaterialNameProblem( "None 2" ) == nullptr );
    }

    TEST_CASE_METHOD( MaterialFixture, "A ground material that can't be made leaves nothing behind", "[terrain][image]" )
    {
        SECTION( "No colour" )
        {
            _settings._colourFile.clear();
        }
        SECTION( "Not square" )
        {
            _settings._normalFile = writeColour( "normal.png", 16u, 8u, { 128u, 128u, 255u, 255u } );
        }
        SECTION( "Not an image" )
        {
            _settings._heightFile = ( _path / "missing.png" ).string();
        }
        SECTION( "One of its folders can't be created" )
        {
            CHECK_FALSE( WriteGroundMaterial( _settings, std::array<GroundMaterialFolder, 2>{ _folders[0], { ._path = _path / "missing" / "material", ._side = 8u } }, _error ) );
            CHECK_FALSE( _error.empty() );
            CHECK_FALSE( pathExists( _folders[0]._path ) );
            return;
        }
        SECTION( "One of its folders is taken" )
        {
            REQUIRE( createDirectory( _folders[1]._path ) == FileError::NONE );
            CHECK_FALSE( create() );
            CHECK_FALSE( _error.empty() );
            CHECK_FALSE( pathExists( _folders[0]._path ) );
            CHECK( pathExists( _folders[1]._path ) );
            return;
        }

        CHECK_FALSE( create() );
        CHECK_FALSE( _error.empty() );
        CHECK_FALSE( pathExists( _folders[0]._path ) );
        CHECK_FALSE( pathExists( _folders[1]._path ) );
    }
}
