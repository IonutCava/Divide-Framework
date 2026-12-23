// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/CharacterControllerComponent.h"

#include "Graphs/Headers/SceneGraphNode.h"

namespace Divide
{
    namespace
    {
        void RegisterFloatField(EditorComponent& editor, const char* name, const char* tooltip, F32* data, const F32 minValue, const F32 maxValue)
        {
            EditorComponentField field = {};
            field._name = name;
            field._tooltip = tooltip;
            field._data = data;
            field._range = { minValue, maxValue };
            field._type = EditorComponentFieldType::PUSH_TYPE;
            field._basicType = PushConstantType::FLOAT;
            field._readOnly = false;
            editor.registerField(MOV(field));
        }
    }

    DVD_INSTANTIATE_SGN_COMPONENT_NODE_OPS(CharacterControllerComponent);

    CharacterControllerComponent::CharacterControllerComponent(SceneGraphNode* parentSGN, PlatformContext& context)
        : Parent(parentSGN, context)
    {
        using namespace Config::Physics;

        EditorComponentField shapeField = {};
        shapeField._name = "Shape";
        shapeField._type = EditorComponentFieldType::DROPDOWN_TYPE;
        shapeField._basicType = PushConstantType::UINT;
        shapeField._range = { 0u, to_U32(CharacterShape::COUNT) };
        shapeField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data)
        {
            *static_cast<U32*>(dataOut) = to_U32(_settings._shape);
        };
        shapeField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data)
        {
            const U32 value = *static_cast<const U32*>(data);
            if (value < to_U32(CharacterShape::COUNT))
            {
                _settings._shape = static_cast<CharacterShape>(value);
            }
        };
        shapeField._displayNameGetter = [](const U32 index, [[maybe_unused]] void* user_data) noexcept
        {
            return CharacterShapeName(static_cast<CharacterShape>(index));
        };
        editorComponent().registerField(MOV(shapeField));

        RegisterFloatField(editorComponent(), "Radius", "Capsule and cylinder radius, box half width (m)", &_settings._radius, MIN_CHARACTER_RADIUS, MAX_CHARACTER_RADIUS);
        RegisterFloatField(editorComponent(), "Height", "Feet to top (m); a capsule is at least twice its radius", &_settings._height, MIN_CHARACTER_HEIGHT, MAX_CHARACTER_HEIGHT);
        RegisterFloatField(editorComponent(), "Max slope", "Steepest ground the character stands and walks on (degrees)", &_settings._maxSlopeDegrees, 0.f, MAX_CHARACTER_MAX_SLOPE_DEGREES);
        RegisterFloatField(editorComponent(), "Step height", "Highest step walked up without jumping (m); 0 turns stair walking off", &_settings._stepHeight, 0.f, MAX_CHARACTER_STEP_HEIGHT);
        RegisterFloatField(editorComponent(), "Floor stick distance", "How far the character snaps down to stay on descending ground (m); 0 turns it off", &_settings._floorStickDistance, 0.f, MAX_CHARACTER_FLOOR_STICK_DISTANCE);

        EditorComponentField slideField = {};
        slideField._name = "Slide on steep";
        slideField._tooltip = "Whether gravity slides the character down ground steeper than Max slope";
        slideField._data = &_settings._slideOnSteep;
        slideField._type = EditorComponentFieldType::PUSH_TYPE;
        slideField._basicType = PushConstantType::BOOL;
        slideField._readOnly = false;
        editorComponent().registerField(MOV(slideField));

        RegisterFloatField(editorComponent(), "Gravity scale", "Multiplier on the scene gravity", &_settings._gravityScale, 0.f, MAX_CHARACTER_GRAVITY_SCALE);
        RegisterFloatField(editorComponent(), "Mass", "Weight pressed onto the body the character stands on (kg)", &_settings._mass, MIN_CHARACTER_MASS, MAX_CHARACTER_MASS);
        RegisterFloatField(editorComponent(), "Push strength", "Largest force used to push dynamic bodies (N)", &_settings._pushStrength, 0.f, MAX_CHARACTER_PUSH_STRENGTH);

        EditorComponentField groundStateField = {};
        groundStateField._name = "Ground state";
        groundStateField._type = EditorComponentFieldType::DROPDOWN_TYPE;
        groundStateField._basicType = PushConstantType::UINT;
        groundStateField._range = { 0u, to_U32(CharacterGroundState::COUNT) };
        groundStateField._readOnly = true;
        groundStateField._serialise = false;
        groundStateField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data)
        {
            *static_cast<U32*>(dataOut) = to_U32(_groundState);
        };
        groundStateField._displayNameGetter = [](const U32 index, [[maybe_unused]] void* user_data) noexcept
        {
            return CharacterGroundStateName(static_cast<CharacterGroundState>(index));
        };
        editorComponent().registerField(MOV(groundStateField));
    }

    CharacterControllerComponent::~CharacterControllerComponent()
    {
    }

    void CharacterControllerComponent::velocity(const float3& value) noexcept
    {
        if (std::isfinite(value.x))
        {
            _velocity.x = value.x;
        }
        if (std::isfinite(value.y))
        {
            _velocity.y = value.y;
        }
        if (std::isfinite(value.z))
        {
            _velocity.z = value.z;
        }
    }

    bool CharacterControllerComponent::step(const U64 simulatedStepUS)
    {
        if (_character == nullptr || _stepMode != CharacterStepMode::ON_DEMAND || simulatedStepUS == 0u)
        {
            return false;
        }

        _character->step(simulatedStepUS);
        return true;
    }

    bool CharacterControllerComponent::applySettings()
    {
        if (_character == nullptr)
        {
            return false;
        }

        _character->syncSettings();
        return !_shapeChangeRejected;
    }

    bool CharacterControllerComponent::saveState(PhysicsCharacterState& stateOut) const
    {
        if (_character == nullptr)
        {
            return false;
        }

        _character->saveState(stateOut);
        return true;
    }

    bool CharacterControllerComponent::restoreState(const PhysicsCharacterState& state)
    {
        return _character != nullptr && _character->restoreState(state);
    }

    bool CharacterControllerComponent::ignoredNodes(const std::span<const I64> nodeGUIDs) noexcept
    {
        if (nodeGUIDs.size() > _ignoredNodes.size())
        {
            return false;
        }

        std::copy(nodeGUIDs.begin(), nodeGUIDs.end(), _ignoredNodes.begin());
        _ignoredNodeCount = to_U8(nodeGUIDs.size());
        return true;
    }
}
