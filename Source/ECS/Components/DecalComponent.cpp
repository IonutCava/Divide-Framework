// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/DecalComponent.h"

#include "Graphs/Headers/SceneGraphNode.h"

namespace Divide
{
    DVD_INSTANTIATE_SGN_COMPONENT_NODE_OPS(DecalComponent);

    bool DecalSettings::definitionName(const std::string_view name)
    {
        if (std::string_view{ _definitionName } == name)
        {
            return false;
        }
        _definitionName = Str<64>{ name };
        return true;
    }

    bool DecalSettings::size(const float3& value) noexcept
    {
        float3 clamped{};
        for (U8 i = 0u; i < 3u; ++i)
        {
            if (!std::isfinite(value[i]) || value[i] <= 0.f)
            {
                return false;
            }
            clamped[i] = CLAMPED(value[i], Config::Decals::MIN_AUTHORED_SIZE, Config::Decals::MAX_AUTHORED_SIZE);
        }
        if (clamped == _size)
        {
            return false;
        }
        _size = clamped;
        return true;
    }

    bool DecalSettings::tint(const FColour3& value) noexcept
    {
        if (!std::isfinite(value.r) || !std::isfinite(value.g) || !std::isfinite(value.b))
        {
            return false;
        }
        const FColour3 clamped{ CLAMPED_01(value.r), CLAMPED_01(value.g), CLAMPED_01(value.b) };
        if (clamped == _tint)
        {
            return false;
        }
        _tint = clamped;
        return true;
    }

    bool DecalSettings::opacity(const F32 value) noexcept
    {
        if (!std::isfinite(value) || CLAMPED_01(value) == _opacity)
        {
            return false;
        }
        _opacity = CLAMPED_01(value);
        return true;
    }

    bool DecalSettings::variant(const U16 value) noexcept
    {
        if (value == _variant)
        {
            return false;
        }
        _variant = value;
        return true;
    }

    void DecalComponent::RegisterFields(EditorComponent& editorComponent, DecalSettings& settings, const SettingsChanged& onChanged)
    {
        EditorComponentField definitionField = {};
        definitionField._name = "Definition";
        definitionField._tooltip = "Decal definition file in assets/decals, without its extension";
        definitionField._type = EditorComponentFieldType::TEXT_TYPE;
        definitionField._dataGetter = [&settings](void* dataOut, [[maybe_unused]] void* user_data)
        {
            *static_cast<Str<256>*>(dataOut) = Str<256>{ std::string_view{ settings.definitionName() } };
        };
        definitionField._dataSetter = [&settings, onChanged](const void* data, [[maybe_unused]] void* user_data)
        {
            if (settings.definitionName(*static_cast<const Str<256>*>(data)))
            {
                onChanged(true);
            }
        };
        editorComponent.registerField(MOV(definitionField));

        EditorComponentField sizeField = {};
        sizeField._name = "Size";
        sizeField._tooltip = "Box width, height and projection depth in metres, before the node's scale";
        sizeField._type = EditorComponentFieldType::PUSH_TYPE;
        sizeField._basicType = PushConstantType::VEC3;
        sizeField._range = { Config::Decals::MIN_AUTHORED_SIZE, Config::Decals::MAX_AUTHORED_SIZE };
        sizeField._dataGetter = [&settings](void* dataOut, [[maybe_unused]] void* user_data) noexcept
        {
            *static_cast<float3*>(dataOut) = settings.size();
        };
        sizeField._dataSetter = [&settings, onChanged](const void* data, [[maybe_unused]] void* user_data)
        {
            if (settings.size(*static_cast<const float3*>(data)))
            {
                onChanged(false);
            }
        };
        editorComponent.registerField(MOV(sizeField));

        EditorComponentField tintField = {};
        tintField._name = "Tint";
        tintField._tooltip = "Multiplies the definition's albedo";
        tintField._type = EditorComponentFieldType::PUSH_TYPE;
        tintField._basicType = PushConstantType::FCOLOUR3;
        tintField._dataGetter = [&settings](void* dataOut, [[maybe_unused]] void* user_data) noexcept
        {
            *static_cast<FColour3*>(dataOut) = settings.tint();
        };
        tintField._dataSetter = [&settings, onChanged](const void* data, [[maybe_unused]] void* user_data)
        {
            if (settings.tint(*static_cast<const FColour3*>(data)))
            {
                onChanged(false);
            }
        };
        editorComponent.registerField(MOV(tintField));

        EditorComponentField opacityField = {};
        opacityField._name = "Opacity";
        opacityField._type = EditorComponentFieldType::SLIDER_TYPE;
        opacityField._basicType = PushConstantType::FLOAT;
        opacityField._range = { 0.f, 1.f };
        opacityField._dataGetter = [&settings](void* dataOut, [[maybe_unused]] void* user_data) noexcept
        {
            *static_cast<F32*>(dataOut) = settings.opacity();
        };
        opacityField._dataSetter = [&settings, onChanged](const void* data, [[maybe_unused]] void* user_data)
        {
            if (settings.opacity(*static_cast<const F32*>(data)))
            {
                onChanged(false);
            }
        };
        editorComponent.registerField(MOV(opacityField));

        EditorComponentField variantField = {};
        variantField._name = "Variant";
        variantField._tooltip = "Cell of the definition's texture sheet, left to right from the top row";
        variantField._type = EditorComponentFieldType::PUSH_TYPE;
        variantField._basicType = PushConstantType::UINT;
        variantField._basicTypeSize = PushConstantSize::WORD;
        variantField._range = { 0.f, to_F32(U16_MAX) };
        variantField._dataGetter = [&settings](void* dataOut, [[maybe_unused]] void* user_data) noexcept
        {
            *static_cast<U16*>(dataOut) = settings.variant();
        };
        variantField._dataSetter = [&settings, onChanged](const void* data, [[maybe_unused]] void* user_data)
        {
            if (settings.variant(*static_cast<const U16*>(data)))
            {
                onChanged(false);
            }
        };
        editorComponent.registerField(MOV(variantField));
    }

    DecalComponent::DecalComponent(SceneGraphNode* parentSGN, PlatformContext& context)
        : Parent(parentSGN, context)
    {
        EditorComponentField enabledField = {};
        enabledField._name = "Enabled";
        enabledField._tooltip = "Controls whether this decal is active and rendered";
        enabledField._type = EditorComponentFieldType::SWITCH_TYPE;
        enabledField._basicType = PushConstantType::BOOL;
        enabledField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data)
        {
            *static_cast<bool*>(dataOut) = enabled();
        };
        enabledField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data)
        {
            enabled(*static_cast<const bool*>(data));
        };
        editorComponent().registerField(MOV(enabledField));

        RegisterFields(editorComponent(), _settings, [this](const bool definitionChanged) noexcept
        {
            onSettingsChanged(definitionChanged);
        });
    }

    DecalComponent::~DecalComponent() = default;

    void DecalComponent::onSettingsChanged(const bool definitionChanged) noexcept
    {
        if (definitionChanged)
        {
            _definition = Decals::INVALID_DEFINITION;
            _reportedMissingDefinition = false;
        }
        markDirty();
    }

    void DecalComponent::definitionName(const std::string_view name)
    {
        if (_settings.definitionName(name))
        {
            onSettingsChanged(true);
        }
    }

    void DecalComponent::size(const float3& value) noexcept
    {
        if (_settings.size(value))
        {
            onSettingsChanged(false);
        }
    }

    void DecalComponent::tint(const FColour3& value) noexcept
    {
        if (_settings.tint(value))
        {
            onSettingsChanged(false);
        }
    }

    void DecalComponent::opacity(const F32 value) noexcept
    {
        if (_settings.opacity(value))
        {
            onSettingsChanged(false);
        }
    }

    void DecalComponent::variant(const U16 value) noexcept
    {
        if (_settings.variant(value))
        {
            onSettingsChanged(false);
        }
    }

    bool DecalComponent::enabled() const
    {
        return Parent::enabled();
    }

    void DecalComponent::enabled(const bool state)
    {
        Parent::enabled(state);
        markDirty();
    }

    void DecalComponent::OnData(const ECS::CustomEvent& data)
    {
        Parent::OnData(data);

        switch (data._type)
        {
            case ECS::CustomEvent::Type::TransformUpdated:
                markDirty();
                break;
            case ECS::CustomEvent::Type::EntityFlagChanged:
                if (static_cast<SceneGraphNode::Flags>(data._flag) == SceneGraphNode::Flags::ACTIVE)
                {
                    markDirty();
                }
                break;
            default:
                break;
        }
    }
} // namespace Divide
