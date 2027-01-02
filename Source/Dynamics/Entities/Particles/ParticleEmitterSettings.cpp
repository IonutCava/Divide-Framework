// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleEmitter.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Material/Headers/Material.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ConcreteGenerators/Headers/ParticleBoxGenerator.h"
#include "ConcreteGenerators/Headers/ParticleRoundGenerator.h"
#include "ConcreteGenerators/Headers/ParticleColourGenerator.h"
#include "ConcreteGenerators/Headers/ParticleTimeGenerator.h"
#include "ConcreteGenerators/Headers/ParticleVelocityGenerator.h"
#include "ConcreteGenerators/Headers/ParticleSphereVelocityGenerator.h"
#include "ConcreteGenerators/Headers/ParticleVelocityFromPositionGenerator.h"
#include "ConcreteUpdaters/Headers/ParticleBasicTimeUpdater.h"
#include "ConcreteUpdaters/Headers/ParticleEulerUpdater.h"
#include "ConcreteUpdaters/Headers/ParticleFloorUpdater.h"
#include "ConcreteUpdaters/Headers/ParticleBasicColourUpdater.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
namespace
{
    constexpr const char* g_particleOperations[] =
    {
        "shape", "colour", "velocity", "lifetime", "age", "integrate", "floor", "colourOverLifetime"
    };

    template<typename Visitor>
    void VisitParticleFields(ParticleEmitterSettings& s, Visitor&& visit)
    {
        visit("capacity", "Capacity", s._capacity);
        visit("enabled", "Enabled", s._enabled);
        visit("seed", "Seed", s._seed);
        visit("rate", "Emission rate", s._rate);
        visit("burstCount", "Burst count", s._burstCount);
        visit("burstPeriodUS", "Burst period (us)", s._burstPeriodUS);
        visit("burstDelayUS", "Burst delay (us)", s._burstDelayUS);
        visit("shape", "Shape (box / round)", s._shape);
        visit("position", "Spawn offset", s._position);
        visit("halfExtent", "Box half extent", s._halfExtent);
        visit("radius", "Round radii", s._radius);
        visit("velocityMode", "Velocity mode (0 / 1 / 2)", s._velocityMode);
        visit("velocityMin", "Minimum velocity", s._velocityMin);
        visit("velocityMax", "Maximum velocity", s._velocityMax);
        visit("speed", "Speed range", s._speed);
        visit("lifetime", "Lifetime (s)", s._lifetime);
        visit("size", "Size range", s._size);
        visit("colourStart", "Start colour", s._colourStart);
        visit("colourEnd", "End colour", s._colourEnd);
        visit("gravityScale", "Gravity multiplier", s._gravityScale);
        visit("acceleration", "Extra acceleration", s._acceleration);
        visit("collision", "Collision (off / plane)", s._collision);
        visit("floorHeight", "Floor height", s._floorHeight);
        visit("restitution", "Restitution", s._restitution);
        visit("softDistance", "Soft fade distance (0 = off)", s._softDistance);
        visit("spawnSpacing", LOCALE_TEXT( "EDITOR_PARTICLE_SPAWN_SPACING" ), s._spawnSpacing);
        visit("velocityShutter", LOCALE_TEXT( "EDITOR_PARTICLE_VELOCITY_SHUTTER" ), s._velocityShutter);
        visit("nearFade", LOCALE_TEXT( "EDITOR_PARTICLE_NEAR_FADE" ), s._nearFade);
        visit("skyMask", LOCALE_TEXT( "EDITOR_PARTICLE_SKY_MASK" ), s._skyMask);
        visit("emissionGain", LOCALE_TEXT( "EDITOR_PARTICLE_EMISSION_GAIN" ), s._emissionGain);
        visit("localLightGain", LOCALE_TEXT( "EDITOR_PARTICLE_LOCAL_LIGHT_GAIN" ), s._localLightGain);
        visit("flameHeight", LOCALE_TEXT( "EDITOR_PARTICLE_FLAME_HEIGHT" ), s._flameHeight);
        visit("texture", "Texture", s._texture);
    }

    template<typename T>
    constexpr bool IsParticleVector = std::is_same_v<T, float2> || std::is_same_v<T, float3> || std::is_same_v<T, FColour4>;

    template<typename T>
    constexpr U32 ParticleVectorSize = std::is_same_v<T, float2> ? 2u : std::is_same_v<T, float3> ? 3u : 4u;

    template<typename T>
    const char* ParticleVectorAxis(const U32 index)
    {
        if constexpr (std::is_same_v<T, FColour4>)
        {
            constexpr const char* axes[] = {"r", "g", "b", "a"};
            return axes[index];
        }
        else
        {
            constexpr const char* axes[] = {"x", "y", "z"};
            return axes[index];
        }
    }
}

U64 ParticleEmitterIdentityHash(const std::string_view nodeName, const std::span<const std::string_view> ancestorNames, const U64 xmlLoadPath) noexcept
{
    U64 hash = _ID(nodeName);
    for (const std::string_view ancestor : ancestorNames)
    {
        hash = _ID(ancestor, hash);
    }
    return xmlLoadPath == 0u ? hash : (hash ^ xmlLoadPath) * prime_64_const;
}

Str<256> ReserveParticleEmitterName(const std::string_view nodeName, const U64 identityHash, const DELEGATE<bool, std::string_view>& tryReserve)
{
    for (U32 suffix = 0u; suffix < Config::Particles::MAX_EMITTER_NAME_PROBES; ++suffix)
    {
        const auto candidate = suffix == 0u ? Util::StringFormat("{}_particle_{:016x}", nodeName, identityHash)
                                            : Util::StringFormat("{}_particle_{:016x}_{}", nodeName, identityHash, suffix);
        if (tryReserve(candidate.c_str()))
        {
            return candidate.c_str();
        }
    }
    return {};
}

bool ValidateParticleEmitterSettings(const ParticleEmitterSettings& settings) noexcept
{
    bool finite = true;
    ParticleEmitterSettings copy = settings;
    VisitParticleFields(copy, [&finite](const char*, const char*, const auto& value)
    {
        using T = std::remove_cvref_t<decltype(value)>;
        if constexpr (std::is_same_v<T, F32>)
        {
            finite &= std::isfinite(value);
        }
        else if constexpr (IsParticleVector<T>)
        {
            for (U32 i = 0u; i < ParticleVectorSize<T>; ++i)
            {
                finite &= std::isfinite(value[i]);
            }
        }
    });
    const auto validRange = [](const float2& range, const bool positive)
    {
        return range.x >= (positive ? EPSILON_F32 : 0.f) && range.y >= range.x;
    };
    const auto validColour = [](const FColour4& colour)
    {
        return colour.r >= 0.f && colour.r <= 1.f && colour.g >= 0.f && colour.g <= 1.f &&
               colour.b >= 0.f && colour.b <= 1.f && colour.a >= 0.f && colour.a <= 1.f;
    };
    return finite && settings._texture.size() < 256u &&
           settings._capacity > 0u && settings._capacity <= Config::Particles::MAX_AUTHORED_CAPACITY &&
           settings._rate >= 0.f && settings._rate <= Config::Particles::MAX_AUTHORED_RATE && settings._shape <= 1u &&
           settings._velocityMode <= 2u && settings._collision <= 1u &&
           settings._halfExtent.x >= 0.f && settings._halfExtent.y >= 0.f && settings._halfExtent.z >= 0.f &&
           settings._spawnSpacing.x >= 0.f && settings._spawnSpacing.y >= 0.f && settings._spawnSpacing.z >= 0.f &&
           settings._radius.x >= 0.f && settings._radius.y >= 0.f &&
           settings._velocityMin.x <= settings._velocityMax.x && settings._velocityMin.y <= settings._velocityMax.y &&
           settings._velocityMin.z <= settings._velocityMax.z && validRange(settings._speed, false) &&
           validRange(settings._lifetime, true) && validRange(settings._size, true) &&
           validColour(settings._colourStart) && validColour(settings._colourEnd) &&
           settings._restitution >= 0.f && settings._restitution <= 1.f &&
           settings._velocityShutter >= 0.f && settings._velocityShutter <= Config::Particles::MAX_VELOCITY_SHUTTER &&
           settings._emissionGain >= 0.f && settings._emissionGain <= Config::Particles::MAX_GAIN &&
           settings._localLightGain >= 0.f && settings._localLightGain <= Config::Particles::MAX_GAIN &&
           settings._flameHeight >= 0.f && settings._flameHeight <= Config::Particles::MAX_FLAME_HEIGHT &&
           validRange(settings._nearFade, false) &&
           settings._softDistance >= 0.f && settings._softDistance <= Config::Particles::MAX_SOFT_DISTANCE;
}

bool LoadParticleEmitterSettings(const XML::Node& tree, ParticleEmitterSettings& settings)
{
    const XML::Node particles = tree.child("particles");
    if (particles.attribute("version").has_value() && particles.tryAttribute<U32>("version") != 1u)
    {
        return false;
    }

    ParticleEmitterSettings candidate{};
    bool valid = true;
    VisitParticleFields(candidate, [&particles, &valid](const char* key, const char*, auto& value)
    {
        using T = std::remove_cvref_t<decltype(value)>;
        const XML::Node field = particles.child(key);
        if constexpr (IsParticleVector<T>)
        {
            for (U32 i = 0u; i < ParticleVectorSize<T>; ++i)
            {
                const char* axis = ParticleVectorAxis<T>(i);
                if (field.attribute(axis).has_value())
                {
                    const std::optional<F32> component = field.tryAttribute<F32>(axis);
                    valid = valid && component.has_value();
                    value[i] = component.value_or(value[i]);
                }
            }
        }
        else if constexpr (std::is_same_v<T, Str<256>>)
        {
            const std::string_view texture = field.text();
            if (texture.size() >= 256u)
            {
                valid = false;
                return;
            }
            value = texture;
        }
        else if (field.valid())
        {
            const std::optional<T> parsed = field.tryValue<T>();
            valid = valid && parsed.has_value();
            value = parsed.value_or(value);
        }
    });
    if (!valid)
    {
        return false;
    }

    if (const XML::Node operations = particles.child("operations"))
    {
        U32 index = 0u;
        for (const XML::Node entry : operations.children())
        {
            if (candidate._collision == 0u && index == 6u)
            {
                ++index;
            }
            if (entry.name() != "operation" || index >= std::size(g_particleOperations) ||
                entry.text() != g_particleOperations[index++])
            {
                return false;
            }
        }
        if (index != std::size(g_particleOperations))
        {
            return false;
        }
    }

    if (!ValidateParticleEmitterSettings(candidate))
    {
        return false;
    }
    settings = candidate;
    return true;
}

void SaveParticleEmitterSettings(const ParticleEmitterSettings& settings, const XML::Node& tree)
{
    for (XML::Node previous = tree.child("particles"); previous.valid(); previous = tree.child("particles"))
    {
        tree.removeChild(previous);
    }

    const XML::Node particles = tree.appendChild("particles");
    particles.setAttribute("version", 1u);
    ParticleEmitterSettings copy = settings;
    VisitParticleFields(copy, [&particles](const char* key, const char*, const auto& value)
    {
        using T = std::remove_cvref_t<decltype(value)>;
        const XML::Node field = particles.appendChild(key);
        if constexpr (IsParticleVector<T>)
        {
            for (U32 i = 0u; i < ParticleVectorSize<T>; ++i)
            {
                field.setAttribute(ParticleVectorAxis<T>(i), value[i]);
            }
        }
        else if constexpr (std::is_same_v<T, Str<256>>)
        {
            field.setText(value.c_str());
        }
        else
        {
            field.setValue(value);
        }
    });
    const XML::Node operations = particles.appendChild("operations");
    for (U32 i = 0u; i < std::size(g_particleOperations); ++i)
    {
        if (i != 6u || settings._collision != 0u)
        {
            operations.appendChild("operation").setText(g_particleOperations[i]);
        }
    }
}

bool ParticleEmitter::applySettings(const ParticleEmitterSettings& settings)
{
    if (!ValidateParticleEmitterSettings(settings))
    {
        Console::errorfn(LOCALE_STR( "ERROR_PARTICLE_INVALID_PARTICLE_SETTINGS_KEEPING_PREVIOUS_SETTIN" ), resourceName());
        return false;
    }
    _settings = settings;
    _settingsDirty = true;
    return true;
}

void ParticleEmitter::onParticleEditorChange(std::string_view)
{
    if (!applySettings(_settings))
    {
        _settings = _appliedSettings;
    }
}

void ParticleEmitter::saveToXML(const XML::Node& tree) const
{
    SaveParticleEmitterSettings(_settings, tree);
}

void ParticleEmitter::loadFromXML(const XML::Node& tree)
{
    ParticleEmitterSettings settings;
    if (!LoadParticleEmitterSettings(tree, settings) || !applySettings(settings))
    {
        Console::errorfn(LOCALE_STR( "ERROR_PARTICLE_INVALID_PARTICLE_XML_KEEPING_PREVIOUS_SETTINGS" ), resourceName());
    }
}

void ParticleEmitter::registerParticleEditorFields(PlatformContext& context)
{
    registerEditorComponent(context);
    VisitParticleFields(_settings, [this](const char*, const char* label, auto& value)
    {
        using T = std::remove_cvref_t<decltype(value)>;
        {
            EditorComponentField field{};
            field._name = label;
            field._data = &value;
            field._type = EditorComponentFieldType::PUSH_TYPE;
            field._serialise = false;
            field._dataSetter = [this, data = &value](const void* newValue, void*)
            {
                const T previous = *data;
                *data = *static_cast<const T*>(newValue);
                if (!ValidateParticleEmitterSettings(_settings))
                {
                    *data = previous;
                }
            };
            if constexpr (std::is_same_v<T, bool>) field._basicType = PushConstantType::BOOL;
            else if constexpr (std::is_same_v<T, U32>) field._basicType = PushConstantType::UINT;
            else if constexpr (std::is_same_v<T, U64>)
            {
                field._basicType = PushConstantType::UINT;
                field._basicTypeSize = PushConstantSize::QWORD;
            }
            else if constexpr (std::is_same_v<T, F32>) field._basicType = PushConstantType::FLOAT;
            else if constexpr (std::is_same_v<T, float2>) field._basicType = PushConstantType::VEC2;
            else if constexpr (std::is_same_v<T, float3>) field._basicType = PushConstantType::VEC3;
            else if constexpr (std::is_same_v<T, FColour4>) field._basicType = PushConstantType::FCOLOUR4;
            else if constexpr (std::is_same_v<T, Str<256>>) field._type = EditorComponentFieldType::TEXT_TYPE;
            _editorComponent->registerField(MOV(field));
        }
    });
    _editorComponent->onChangedCbk([this](const std::string_view field) { onParticleEditorChange(field); });
}

bool ParticleEmitter::applyPendingSettings(SceneGraphNode* node)
{
    if (!_settingsDirty || _editorComponent == nullptr)
    {
        return true;
    }
    const ParticleEmitterSettings candidate = _settings;
    if (_settingsInitialized && candidate == _appliedSettings)
    {
        _settingsDirty = false;
        return true;
    }
    if (_settingsInitialized && candidate._capacity == _appliedSettings._capacity &&
        candidate._texture == _appliedSettings._texture)
    {
        ParticleEmitterSettings previous = _appliedSettings;
        previous._enabled = candidate._enabled;
        previous._rate = candidate._rate;
        previous._gravityScale = candidate._gravityScale;
        previous._acceleration = candidate._acceleration;
        previous._floorHeight = candidate._floorHeight;
        previous._restitution = candidate._restitution;
        previous._softDistance = candidate._softDistance;
        previous._velocityShutter = candidate._velocityShutter;
        previous._nearFade = candidate._nearFade;
        previous._skyMask = candidate._skyMask;
        previous._emissionGain = candidate._emissionGain;
        previous._localLightGain = candidate._localLightGain;
        previous._flameHeight = candidate._flameHeight;
        if (previous == candidate)
        {
            _sources.front()->updateEmitRate(candidate._rate);
            auto* euler = static_cast<ParticleEulerUpdater*>(_updaters[1u].get());
            euler->_gravityMultiplier = candidate._gravityScale;
            euler->_globalAcceleration = candidate._acceleration;
            if (candidate._collision != 0u)
            {
                auto* floor = static_cast<ParticleFloorUpdater*>(_updaters[2u].get());
                floor->_floorY = candidate._floorHeight;
                floor->_bounceFactor = candidate._restitution;
            }
            enableEmitter(candidate._enabled);
            _appliedSettings = candidate;
            _settingsDirty = false;
            return true;
        }
    }
    constexpr U32 channels = to_U32(ParticleDataProperties::PROPERTIES_POS) | to_U32(ParticleDataProperties::PROPERTIES_VEL) |
                             to_U32(ParticleDataProperties::PROPERTIES_ACC) | to_U32(ParticleDataProperties::PROPERTIES_COLOR) |
                             to_U32(ParticleDataProperties::PROPERTIES_COLOR_TRANS);
    auto data = std::make_shared<ParticleData>(candidate._capacity, channels);
    data->_textureFileName = candidate._texture.c_str();
    auto source = std::make_shared<ParticleSource>(candidate._rate);
    source->setSeed(candidate._seed);
    source->setBurst(candidate._burstCount, candidate._burstPeriodUS, candidate._burstDelayUS);
    source->setParticleSize(candidate._size.x, candidate._size.y);
    if (candidate._shape == 0u)
    {
        auto shape = std::make_shared<ParticleBoxGenerator>();
        shape->pos(candidate._position);
        shape->halfExtent(candidate._halfExtent);
        shape->spacing(candidate._spawnSpacing);
        source->addGenerator(shape);
    }
    else
    {
        auto shape = std::make_shared<ParticleRoundGenerator>();
        shape->_center = candidate._position;
        shape->_radX = candidate._radius.x;
        shape->_radY = candidate._radius.y;
        source->addGenerator(shape);
    }
    auto colour = std::make_shared<ParticleColourGenerator>();
    colour->_minStartCol = colour->_maxStartCol = candidate._colourStart;
    colour->_minEndCol = colour->_maxEndCol = candidate._colourEnd;
    source->addGenerator(colour);
    if (candidate._velocityMode == 0u)
    {
        auto velocity = std::make_shared<ParticleVelocityGenerator>();
        velocity->_minStartVel = candidate._velocityMin;
        velocity->_maxStartVel = candidate._velocityMax;
        source->addGenerator(velocity);
    }
    else if (candidate._velocityMode == 1u)
    {
        auto velocity = std::make_shared<ParticleSphereVelocityGenerator>();
        velocity->_minVel = candidate._speed.x;
        velocity->_maxVel = candidate._speed.y;
        source->addGenerator(velocity);
    }
    else
    {
        auto velocity = std::make_shared<ParticleVelocityFromPositionGenerator>();
        velocity->_offset = candidate._position;
        velocity->_minScale = candidate._speed.x;
        velocity->_maxScale = candidate._speed.y;
        source->addGenerator(velocity);
    }
    auto time = std::make_shared<ParticleTimeGenerator>();
    time->_minTime = candidate._lifetime.x;
    time->_maxTime = candidate._lifetime.y;
    source->addGenerator(time);
    vector<std::shared_ptr<ParticleUpdater>> updaters;
    updaters.push_back(std::make_shared<ParticleBasicTimeUpdater>());
    auto euler = std::make_shared<ParticleEulerUpdater>();
    euler->_gravityMultiplier = candidate._gravityScale;
    euler->_globalAcceleration = candidate._acceleration;
    updaters.push_back(euler);
    if (candidate._collision != 0u)
    {
        auto floor = std::make_shared<ParticleFloorUpdater>();
        floor->_floorY = candidate._floorHeight;
        floor->_bounceFactor = candidate._restitution;
        updaters.push_back(floor);
    }
    updaters.push_back(std::make_shared<ParticleBasicColourUpdater>());
    if (!source->attach())
    {
        _settings = _appliedSettings;
        _settingsDirty = false;
        return false;
    }
    if (!initData(data))
    {
        source->detach();
        _settings = _appliedSettings;
        _settingsDirty = false;
        return false;
    }
    const bool textureChanged = !_settingsInitialized || candidate._texture != _appliedSettings._texture;
    releaseSources();
    _sources = { MOV(source) };
    _updaters = MOV(updaters);
    enableEmitter(candidate._enabled);
    _appliedSettings = candidate;
    _settingsInitialized = true;
    _settingsDirty = false;
    if (node != nullptr)
    {
        if (RenderingComponent* renderable = node->get<RenderingComponent>())
        {
            const Handle<Material> instance = renderable->getMaterialInstance();
            if (instance == INVALID_HANDLE<Material>)
            {
                renderable->instantiateMaterial(getMaterialTemplate());
            }
            else if (textureChanged)
            {
                ApplyParticleTexture(*Get(instance), data->_textureFileName);
            }
            rebuildDrawCommands(true);
        }
    }
    return true;
}
}
