// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/LightingVolume.h"

#include "Core/Headers/Configuration.h"
#include "Core/Math/Headers/TransformInterface.h"
#include "ECS/Components/Headers/EditorComponent.h"

namespace Divide
{
    namespace
    {
        template<typename T>
        bool Assign( T& target, const T& value ) noexcept
        {
            if ( target == value )
            {
                return false;
            }
            target = value;
            return true;
        }

        bool AssignClamped( F32& target, const F32 value, const F32 min, const F32 max ) noexcept
        {
            return std::isfinite( value ) && Assign( target, CLAMPED( value, min, max ) );
        }

        template<typename T>
        using Getter = T ( LightingVolumeSettings::* )() const noexcept;

        template<typename T>
        using Setter = bool ( LightingVolumeSettings::* )( T ) noexcept;

        template<typename Value, typename GetterType, typename SetterType>
        EditorComponentField MakeField( LightingVolumeSettings& settings,
                                        const LightingVolumeSettings::Changed& onChanged,
                                        const GetterType getter,
                                        const SetterType setter )
        {
            EditorComponentField field = {};
            field._dataGetter = [&settings, getter]( void* dataOut, [[maybe_unused]] void* user_data )
            {
                *static_cast<Value*>( dataOut ) = ( settings.*getter )();
            };
            field._dataSetter = [&settings, setter, onChanged]( const void* data, [[maybe_unused]] void* user_data )
            {
                if ( ( settings.*setter )( *static_cast<const Value*>( data ) ) )
                {
                    onChanged();
                }
            };
            return field;
        }
    }

    OBB LightingVolumeBox( const float3& size, const TransformValues& world ) noexcept
    {
        const float3 scale{ std::abs( world._scale.x ), std::abs( world._scale.y ), std::abs( world._scale.z ) };
        const quatf& turn = world._orientation;
        return OBB( world._translation, size * 0.5f * scale, { turn * WORLD_X_AXIS, turn * WORLD_Y_AXIS, turn * WORLD_Z_AXIS } );
    }

    bool LightingVolumeSettings::size( const float3& value ) noexcept
    {
        using namespace Config::LightingVolumes;

        float3 clamped{};
        for ( U8 i = 0u; i < 3u; ++i )
        {
            if ( !std::isfinite( value[i] ) || value[i] <= 0.f )
            {
                return false;
            }
            clamped[i] = CLAMPED( value[i], MIN_SIZE, MAX_SIZE );
        }
        return Assign( _size, clamped );
    }

    bool LightingVolumeSettings::edgeFade( const F32 value ) noexcept
    {
        return AssignClamped( _edgeFade, value, 0.f, Config::LightingVolumes::MAX_EDGE_FADE );
    }

    bool LightingVolumeSettings::probeSpacing( const F32 value ) noexcept
    {
        return AssignClamped( _probeSpacing, value, Config::LightingVolumes::MIN_PROBE_SPACING, Config::LightingVolumes::MAX_PROBE_SPACING );
    }

    bool LightingVolumeSettings::minimumLight( const F32 value ) noexcept
    {
        return AssignClamped( _minimumLight, value, 0.f, 1.f );
    }

    bool LightingVolumeSettings::globalIllumination( const bool state ) noexcept
    {
        return Assign( _globalIllumination, state );
    }

    bool LightingVolumeSettings::reflections( const bool state ) noexcept
    {
        return Assign( _reflections, state );
    }

    void LightingVolumeSettings::RegisterFields( EditorComponent& editorComponent, LightingVolumeSettings& settings, const Changed& onChanged )
    {
        using namespace Config::LightingVolumes;

        const auto addSlider = [&]( const char* name, const char* tooltip, const Getter<F32> getter, const Setter<F32> setter, const float2 range )
        {
            EditorComponentField field = MakeField<F32>( settings, onChanged, getter, setter );
            field._name = name;
            field._tooltip = tooltip;
            field._type = EditorComponentFieldType::SLIDER_TYPE;
            field._basicType = PushConstantType::FLOAT;
            field._range = range;
            editorComponent.registerField( MOV( field ) );
        };

        const auto addSwitch = [&]( const char* name, const char* tooltip, const Getter<bool> getter, const Setter<bool> setter )
        {
            EditorComponentField field = MakeField<bool>( settings, onChanged, getter, setter );
            field._name = name;
            field._tooltip = tooltip;
            field._type = EditorComponentFieldType::PUSH_TYPE; // SWITCH_TYPE fields are not saved
            field._basicType = PushConstantType::BOOL;
            editorComponent.registerField( MOV( field ) );
        };

        EditorComponentField sizeField = MakeField<float3>( settings,
                                                            onChanged,
                                                            static_cast<Getter<const float3&>>( &LightingVolumeSettings::size ),
                                                            static_cast<Setter<const float3&>>( &LightingVolumeSettings::size ) );
        sizeField._name = "Size";
        sizeField._tooltip = "Width, height and depth of the box in metres, before the node's scale";
        sizeField._type = EditorComponentFieldType::PUSH_TYPE;
        sizeField._basicType = PushConstantType::VEC3;
        sizeField._range = { MIN_SIZE, MAX_SIZE };
        editorComponent.registerField( MOV( sizeField ) );

        addSlider( "Edge Fade",
                   "Distance outside the box over which its bounce light fades to the outdoor light, in metres",
                   &LightingVolumeSettings::edgeFade, &LightingVolumeSettings::edgeFade, { 0.f, MAX_EDGE_FADE } );
        addSwitch( "Global Illumination",
                   "Light the box with bounce light from its walls, sky openings and lamps",
                   &LightingVolumeSettings::globalIllumination, &LightingVolumeSettings::globalIllumination );
        addSlider( "Probe Spacing",
                   "Distance between light probes in metres. Closer probes show smaller rooms and openings, but take more memory and longer to fill",
                   &LightingVolumeSettings::probeSpacing, &LightingVolumeSettings::probeSpacing, { MIN_PROBE_SPACING, MAX_PROBE_SPACING } );
        addSlider( "Minimum Light",
                   "Lifts the darkest places in the box. 0 keeps the calculated light",
                   &LightingVolumeSettings::minimumLight, &LightingVolumeSettings::minimumLight, { 0.f, 1.f } );
        addSwitch( "Reflections",
                   "Reflect the inside of the box instead of the sky",
                   &LightingVolumeSettings::reflections, &LightingVolumeSettings::reflections );
    }

    LightingVolumeLayout LightingVolumeLayout::Create( const float3& size, const F32 spacing, const F32 edgeFade ) noexcept
    {
        using namespace Config::LightingVolumes;

        // A broken node scale must not reach the loop, which would never end
        constexpr F32 MAX_EXTENT = 1'000'000.f; // Metres
        const auto bounded = []( const F32 value, const F32 min ) { return std::isfinite( value ) ? CLAMPED( value, min, MAX_EXTENT ) : MAX_EXTENT; };
        const float3 extent{ bounded( size.x, 0.f ), bounded( size.y, 0.f ), bounded( size.z, 0.f ) };
        const F32 fade = bounded( edgeFade, 0.f );

        LightingVolumeLayout layout{ ._spacing = bounded( spacing, MIN_PROBE_SPACING ) };
        while ( true )
        {
            // The light also needs probes on both sides of the places where it fades out
            const F32 margin = fade / layout._spacing + 0.5f;
            F32 count = 1.f;
            float3 cells{};
            for ( U8 i = 0u; i < 3u; ++i )
            {
                cells[i] = std::ceil( std::ceil( extent[i] * 0.5f / layout._spacing + margin ) * 0.5f ) * 4.f;
                count *= cells[i];
            }
            if ( count <= to_F32( MAX_PROBES_PER_VOLUME ) )
            {
                layout._cells = { to_I32( cells.x ), to_I32( cells.y ), to_I32( cells.z ) };
                return layout;
            }
            layout._spacing *= std::max( 1.02f, std::cbrt( count / to_F32( MAX_PROBES_PER_VOLUME ) ) * 0.98f );
        }
    }

    GIQuality ActiveGIQuality( const Configuration& config )
    {
        static const GIQuality s_quality = static_cast<GIQuality>( std::min( config.rendering.globalIllumination.quality, to_base( GIQuality::HIGH ) ) );
        return s_quality;
    }

    F32 CaptureLobeWeight( const U32 width ) noexcept
    {
        F32 sum = 0.f;
        for ( U32 i = 0u; i < width * width; ++i )
        {
            const F32 u = ( to_F32( i % width ) + 0.5f ) * 2.f / to_F32( width ) - 1.f;
            const F32 v = ( to_F32( i / width ) + 0.5f ) * 2.f / to_F32( width ) - 1.f;
            const F32 inverse = 1.f / ( 1.f + u * u + v * v );
            // One whole face along the axis and the near halves of the four faces around it
            sum += inverse * inverse * ( 1.f + std::abs( u ) + std::abs( v ) );
        }
        return sum;
    }
} // namespace Divide
