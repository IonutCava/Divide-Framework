// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/Light.h"

#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Lighting/Headers/LightPool.h"

#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Components/Headers/SpotLightComponent.h"
#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Shapes/Predefined/Headers/Sphere3D.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Managers/Headers/ProjectManager.h"

namespace Divide
{


    namespace TypeUtil
    {
        const char* LightTypeToString( const LightType lightType ) noexcept
        {
            return Names::lightType[to_base( lightType )];
        }

        LightType StringToLightType( const string& name )
        {
            for ( U8 i = 0; i < to_U8( LightType::COUNT ); ++i )
            {
                if ( strcmp( name.c_str(), Names::lightType[i] ) == 0 )
                {
                    return static_cast<LightType>(i);
                }
            }

            return LightType::COUNT;
        }
    }

    Light::Light( SceneGraphNode* sgn, const F32 range, const LightType type, LightPool& parentPool )
        : IEventListener( sgn->sceneGraph()->GetECSEngine() ),
        _castsShadows( false ),
        _range( range ),
        _sgn( sgn ),
        _parentPool( parentPool ),
        _type( type )
    {
        _shadowDetails.x = to_F32( type );
        _shadowDetails.z = 0.005f;
        _shadowDetails.w = 1.0f;

        _shadowViews.resize( type == LightType::DIRECTIONAL ? Config::MAX_LOCAL_PLAYER_COUNT : 1u );
        for ( ShadowView& view : _shadowViews )
        {
            for ( U8 i = 0u; i < 6u; ++i )
            {
                view._properties._lightVP[i].identity();
                view._properties._lightPosition[i].w = F32_MAX;
            }
        }
        shadowView( 0u );

        DIVIDE_EXPECTED_CALL( _parentPool.addLight( *this ) );
        setDiffuseColour( DefaultColours::WHITE.rgb );

        const ECS::CustomEvent evt = {
            ._type = ECS::CustomEvent::Type::TransformUpdated,
            ._sourceCmp = sgn->get<TransformComponent>(),
            ._flag = to_U32( TransformType::ALL )
        };

        updateCache( evt );


        _enabled = true;
    }

    Light::~Light()
    {
        UnregisterAllEventCallbacks();
        DIVIDE_EXPECTED_CALL( _parentPool.removeLight( *this ) );
    }

    void Light::range( const F32 value ) noexcept
    {
        if ( !COMPARE( _range, value ) )
        {
            _range = value;
            invalidateShadows();
        }
    }

    void Light::RegisterVolumetricFields( EditorComponent& comp, bool& enabled, F32& intensity )
    {
        EditorComponentField volumetricField = {};
        volumetricField._name = "Volumetric Scattering";
        volumetricField._tooltip = "Shadowed light shafts. Requires 'Is Shadow Caster' and the Volumetric Scattering PostFX filter.";
        volumetricField._data = &enabled;
        volumetricField._type = EditorComponentFieldType::PUSH_TYPE;
        volumetricField._readOnly = false;
        volumetricField._basicType = PushConstantType::BOOL;

        comp.registerField(MOV(volumetricField));

        EditorComponentField volumetricIntensityField = {};
        volumetricIntensityField._name = "Volumetric Intensity";
        volumetricIntensityField._data = &intensity;
        volumetricIntensityField._range = { 0.f, 10.f };
        volumetricIntensityField._type = EditorComponentFieldType::PUSH_TYPE;
        volumetricIntensityField._readOnly = false;
        volumetricIntensityField._basicType = PushConstantType::FLOAT;

        comp.registerField(MOV(volumetricIntensityField));
    }

    void Light::registerFields( EditorComponent& comp )
    {
        EditorComponentField rangeField = {};
        rangeField._name = "Range";
        rangeField._data = &_range;
        rangeField._dataSetter = [this]( const void* value, [[maybe_unused]] void* userData ) noexcept
        {
            range( *static_cast<const F32*>( value ) );
        };
        rangeField._type = EditorComponentFieldType::PUSH_TYPE;
        rangeField._readOnly = false;
        rangeField._range = { EPSILON_F32, 10000.f };
        rangeField._basicType = PushConstantType::FLOAT;
        comp.registerField( MOV( rangeField ) );

        EditorComponentField intensityField = {};
        intensityField._name = "Intensity";
        intensityField._data = &_intensity;
        intensityField._type = EditorComponentFieldType::PUSH_TYPE;
        intensityField._readOnly = false;
        intensityField._range = { EPSILON_F32, 25.f };
        intensityField._basicType = PushConstantType::FLOAT;
        comp.registerField( MOV( intensityField ) );

        EditorComponentField colourField = {};
        colourField._name = "Colour";
        colourField._dataGetter = [this]( void* dataOut, [[maybe_unused]] void* user_data) noexcept
        {
            static_cast<FColour3*>(dataOut)->set( getDiffuseColour() );
        };
        colourField._dataSetter = [this]( const void* data, [[maybe_unused]] void* user_data) noexcept
        {
            setDiffuseColour( *static_cast<const FColour3*>(data) );
        };
        colourField._type = EditorComponentFieldType::PUSH_TYPE;
        colourField._readOnly = false;
        colourField._basicType = PushConstantType::FCOLOUR3;
        comp.registerField( MOV( colourField ) );

        EditorComponentField castsShadowsField = {};
        castsShadowsField._name = "Is Shadow Caster";
        castsShadowsField._data = &_castsShadows;
        castsShadowsField._type = EditorComponentFieldType::PUSH_TYPE;
        castsShadowsField._readOnly = false;
        castsShadowsField._basicType = PushConstantType::BOOL;
        comp.registerField( MOV( castsShadowsField ) );

        if ( _type != LightType::DIRECTIONAL )
        {
            EditorComponentField radiusField = {};
            radiusField._name = "Shadow Source Radius";
            radiusField._data = &_shadowSourceRadius;
            radiusField._type = EditorComponentFieldType::PUSH_TYPE;
            radiusField._readOnly = false;
            radiusField._range = { 0.f, 100.f };
            radiusField._basicType = PushConstantType::FLOAT;
            comp.registerField( MOV( radiusField ) );
        }

        EditorComponentField shadowBiasField = {};
        shadowBiasField._name = "Shadow Bias";
        shadowBiasField._data = &_shadowDetails.z;
        shadowBiasField._type = EditorComponentFieldType::SLIDER_TYPE;
        shadowBiasField._readOnly = false;
        shadowBiasField._format = "%.5f";
        shadowBiasField._range = { EPSILON_F32, 1.0f };
        shadowBiasField._basicType = PushConstantType::FLOAT;
        comp.registerField( MOV( shadowBiasField ) );

        EditorComponentField shadowStrengthField = {};
        shadowStrengthField._name = "Shadow Strength";
        shadowStrengthField._data = &_shadowDetails.w;
        shadowStrengthField._type = EditorComponentFieldType::SLIDER_TYPE;
        shadowStrengthField._readOnly = false;
        shadowStrengthField._range = { EPSILON_F32, 10.0f };
        shadowStrengthField._basicType = PushConstantType::FLOAT;
        comp.registerField( MOV( shadowStrengthField ) );

        EditorComponentField lightTagField = {};
        lightTagField._name = "Light Tag Value";
        lightTagField._data = &_tag;
        lightTagField._type = EditorComponentFieldType::PUSH_TYPE;
        lightTagField._readOnly = false;
        lightTagField._hexadecimal = true;
        lightTagField._hidden = getLightType() == LightType::DIRECTIONAL; // "Use as sun" sets it
        lightTagField._basicType = PushConstantType::UINT;

        comp.registerField( MOV( lightTagField ) );
    }

    void Light::updateCache( const ECS::CustomEvent& event )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        const TransformComponent* tComp = static_cast<TransformComponent*>(event._sourceCmp);
        DIVIDE_ASSERT( tComp != nullptr );

        bool transformChanged = false;
        // A parent rotation or scale can move an offset light without a translation event.
        if ( _type != LightType::DIRECTIONAL &&
             ( ( event._flag & to_U32( TransformType::TRANSLATION ) ) || _positionCache != tComp->getWorldPosition() ) )
        {
            _positionCache = tComp->getWorldPosition();
            transformChanged = true;
        }

        if ( _type != LightType::POINT && ( event._flag & to_U32( TransformType::ROTATION ) ) )
        {
            _directionCache = tComp->getWorldDirection();
            transformChanged = true;
        }

        if ( transformChanged )
        {
            invalidateShadows();
        }
    }

    void Light::updateBoundingVolume( const Camera* playerCamera )
    {
        switch ( getLightType() )
        {
            case LightType::DIRECTIONAL:
                _boundingVolume.setCenter( playerCamera->snapshot()._eye );
                _boundingVolume.setRadius( range() );
                break;
            case LightType::POINT:
                _boundingVolume.setCenter( positionCache() );
                _boundingVolume.setRadius( range() );
                break;
            case LightType::SPOT:
            {
                const auto* spot = static_cast<SpotLightComponent*>(this);
                const F32 slantHeight = spot->coneSlantHeight();
                const F32 cosOuter = std::cos( Angle::to_RADIANS( spot->outerConeCutoffAngle() ) );
                const SpotBoundingSphere sphere = SpotConeBoundingSphere( slantHeight, cosOuter );
                float3 direction = directionCache();
                if ( direction.lengthSquared() < SQUARED( EPSILON_F32 ) )
                {
                    _boundingVolume.setCenter( positionCache() );
                    _boundingVolume.setRadius( slantHeight );
                }
                else
                {
                    direction.normalize();
                    _boundingVolume.setCenter( positionCache() + direction * sphere._offset );
                    _boundingVolume.setRadius( sphere._radius );
                }
                break;
            };

            default: break;
        }
    }

    void Light::setDiffuseColour( const UColour3& newDiffuseColour ) noexcept
    {
        _colour.rgb = newDiffuseColour;
    }

} //namespace Divide
