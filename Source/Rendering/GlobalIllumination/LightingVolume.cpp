// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/LightingVolume.h"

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

    bool LightingVolumeSettings::reflections( const bool state ) noexcept
    {
        return Assign( _reflections, state );
    }

    void LightingVolumeSettings::RegisterFields( EditorComponent& editorComponent, LightingVolumeSettings& settings, const Changed& onChanged )
    {
        using namespace Config::LightingVolumes;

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

        addSwitch( "Reflections",
                   "Reflect the inside of the box instead of the sky",
                   &LightingVolumeSettings::reflections, &LightingVolumeSettings::reflections );
    }
} // namespace Divide
