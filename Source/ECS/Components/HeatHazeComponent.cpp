// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/HeatHazeComponent.h"

#include "Graphs/Headers/SceneGraphNode.h"

namespace Divide
{
    DVD_INSTANTIATE_SGN_COMPONENT_NODE_OPS(HeatHazeComponent);

    namespace
    {
        void SetClamped( F32& target, const F32 value, const F32 min, const F32 max ) noexcept
        {
            if ( std::isfinite( value ) )
            {
                target = CLAMPED( value, min, max );
            }
        }

        using FloatGetter = F32 (HeatHazeSettings::*)() const noexcept;
        using FloatSetter = void (HeatHazeSettings::*)( F32 ) noexcept;

        struct FloatField
        {
            const char* _name{ nullptr };
            const char* _tooltip{ nullptr };
            FloatGetter _get{ nullptr };
            FloatSetter _set{ nullptr };
            float2      _range{ 0.f, 1.f };
        };

        void RegisterFloat( EditorComponent& editorComponent, HeatHazeSettings& settings, const FloatField& description )
        {
            EditorComponentField field = {};
            field._name      = description._name;
            field._tooltip   = description._tooltip;
            field._type      = EditorComponentFieldType::SLIDER_TYPE;
            field._basicType = PushConstantType::FLOAT;
            field._range     = description._range;
            field._format    = "%.3f";
            field._dataGetter = [&settings, get = description._get]( void* dataOut, [[maybe_unused]] void* user_data ) noexcept
            {
                *static_cast<F32*>( dataOut ) = (settings.*get)();
            };
            field._dataSetter = [&settings, set = description._set]( const void* data, [[maybe_unused]] void* user_data ) noexcept
            {
                (settings.*set)( *static_cast<const F32*>( data ) );
            };
            editorComponent.registerField( MOV( field ) );
        }
    }

    void HeatHazeSettings::size( const float3& value ) noexcept
    {
        for ( U8 i = 0u; i < 3u; ++i )
        {
            SetClamped( _size[i], value[i], Config::HeatHaze::MIN_SIZE, Config::HeatHaze::MAX_SIZE );
        }
    }

    void HeatHazeSettings::strength( const F32 value ) noexcept
    {
        SetClamped( _strength, value, 0.f, Config::HeatHaze::MAX_STRENGTH );
    }

    void HeatHazeSettings::speed( const F32 value ) noexcept
    {
        SetClamped( _speed, value, 0.f, Config::HeatHaze::MAX_SPEED );
    }

    void HeatHazeSettings::rippleSize( const F32 value ) noexcept
    {
        SetClamped( _rippleSize, value, Config::HeatHaze::MIN_RIPPLE_SIZE, Config::HeatHaze::MAX_RIPPLE_SIZE );
    }

    void HeatHazeSettings::edgeSoftness( const F32 value ) noexcept
    {
        SetClamped( _edgeSoftness, value, Config::HeatHaze::MIN_EDGE_SOFTNESS, 1.f );
    }

    void HeatHazeSettings::shape( const HeatHaze::Shape value ) noexcept
    {
        if ( value < HeatHaze::Shape::COUNT )
        {
            _shape = value;
        }
    }

    void HeatHazeComponent::RegisterFields( EditorComponent& editorComponent, HeatHazeSettings& settings )
    {
        EditorComponentField shapeField = {};
        shapeField._name      = "Shape";
        shapeField._type      = EditorComponentFieldType::DROPDOWN_TYPE;
        shapeField._basicType = PushConstantType::UINT;
        shapeField._range     = { 0.f, to_F32( to_base( HeatHaze::Shape::COUNT ) ) };
        shapeField._dataGetter = [&settings]( void* dataOut, [[maybe_unused]] void* user_data ) noexcept
        {
            *static_cast<U32*>( dataOut ) = to_U32( settings.shape() );
        };
        shapeField._dataSetter = [&settings]( const void* data, [[maybe_unused]] void* user_data ) noexcept
        {
            const U32 index = *static_cast<const U32*>( data );
            settings.shape( index < to_U32( HeatHaze::Shape::COUNT ) ? static_cast<HeatHaze::Shape>( index ) : HeatHaze::Shape::COUNT );
        };
        shapeField._displayNameGetter = []( const U32 index, [[maybe_unused]] void* user_data ) noexcept
        {
            return HeatHaze::Names::shape[std::min( index, to_U32( HeatHaze::Shape::COUNT ) )];
        };
        editorComponent.registerField( MOV( shapeField ) );

        EditorComponentField sizeField = {};
        sizeField._name      = "Size";
        sizeField._tooltip   = "Width, height and depth in metres, before the node's scale";
        sizeField._type      = EditorComponentFieldType::PUSH_TYPE;
        sizeField._basicType = PushConstantType::VEC3;
        sizeField._range     = { Config::HeatHaze::MIN_SIZE, Config::HeatHaze::MAX_SIZE };
        sizeField._dataGetter = [&settings]( void* dataOut, [[maybe_unused]] void* user_data ) noexcept
        {
            *static_cast<float3*>( dataOut ) = settings.size();
        };
        sizeField._dataSetter = [&settings]( const void* data, [[maybe_unused]] void* user_data ) noexcept
        {
            settings.size( *static_cast<const float3*>( data ) );
        };
        editorComponent.registerField( MOV( sizeField ) );

        for ( const FloatField& field : {
                  FloatField{ "Strength", "Largest sideways shift of the background in metres, as seen at the volume",
                              &HeatHazeSettings::strength, &HeatHazeSettings::strength, { 0.f, Config::HeatHaze::MAX_STRENGTH } },
                  FloatField{ "Speed", "How fast the shimmer rises along the node's up axis, in metres per second",
                              &HeatHazeSettings::speed, &HeatHazeSettings::speed, { 0.f, Config::HeatHaze::MAX_SPEED } },
                  FloatField{ "Ripple Size", "Width of one ripple in metres",
                              &HeatHazeSettings::rippleSize, &HeatHazeSettings::rippleSize, { Config::HeatHaze::MIN_RIPPLE_SIZE, Config::HeatHaze::MAX_RIPPLE_SIZE } },
                  FloatField{ "Edge Softness", "Part of the way from the surface to the centre over which the haze fades in",
                              &HeatHazeSettings::edgeSoftness, &HeatHazeSettings::edgeSoftness, { Config::HeatHaze::MIN_EDGE_SOFTNESS, 1.f } } } )
        {
            RegisterFloat( editorComponent, settings, field );
        }
    }

    HeatHazeComponent::HeatHazeComponent( SceneGraphNode* parentSGN, PlatformContext& context )
        : Parent( parentSGN, context )
    {
        const auto registerSwitch = [this]( const char* name, const char* tooltip, const bool serialise, auto getter, auto setter )
        {
            EditorComponentField field = {};
            field._name       = name;
            field._tooltip    = tooltip;
            field._type       = EditorComponentFieldType::SWITCH_TYPE;
            field._basicType  = PushConstantType::BOOL;
            field._serialise  = serialise;
            field._dataGetter = [getter]( void* dataOut, [[maybe_unused]] void* user_data ) { *static_cast<bool*>( dataOut ) = getter(); };
            field._dataSetter = [setter]( const void* data, [[maybe_unused]] void* user_data ) { setter( *static_cast<const bool*>( data ) ); };
            editorComponent().registerField( MOV( field ) );
        };
        registerSwitch( "Enabled", "Draws this volume", true, [this]() { return enabled(); }, [this]( const bool state ) { enabled( state ); } );
        registerSwitch( "Show Bounds", "Outlines the volume in the scene", false, [this]() { return showBounds(); }, [this]( const bool state ) { showBounds( state ); } );

        RegisterFields( editorComponent(), _settings );
    }

} // namespace Divide
