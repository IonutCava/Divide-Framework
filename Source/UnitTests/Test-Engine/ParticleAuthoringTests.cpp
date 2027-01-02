// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Dynamics/Entities/Particles/Headers/ParticleEmitterSettings.h"
#include "UnitTests/Test-Engine/XMLTestHelpers.h"

namespace Divide
{
TEST_CASE("Particle authoring accepts empty XML and round-trips versioned settings", "[particles][authoring]")
{
    ParticleEmitterSettings settings;
    REQUIRE(LoadParticleEmitterSettings({}, settings));

    for (const U32 shape : {0u, 1u})
    {
        for (const U32 velocity : {0u, 1u, 2u})
        {
            for (const U32 collision : {0u, 1u})
            {
                settings._capacity = 8192u;
                settings._enabled = false;
                settings._seed = 187u;
                settings._rate = 0.f;
                settings._burstCount = 128u;
                settings._burstPeriodUS = 3000000u;
                settings._burstDelayUS = 150000u;
                settings._shape = shape;
                settings._position = {1.f, 2.f, 3.f};
                settings._halfExtent = {2.f, 0.5f, 3.f};
                settings._radius = {3.f, 5.f};
                settings._velocityMode = velocity;
                settings._velocityMin = {-2.f, 1.f, 0.f};
                settings._velocityMax = {4.f, 5.f, 6.f};
                settings._speed = {2.f, 8.f};
                settings._lifetime = {1.f, 5.f};
                settings._size = {0.25f, 0.75f};
                settings._colourStart = {1.f, 0.5f, 0.25f, 0.75f};
                settings._colourEnd = {0.25f, 0.5f, 1.f, 0.f};
                settings._gravityScale = -0.5f;
                settings._acceleration = {2.f, -3.f, 4.f};
                settings._collision = collision;
                settings._floorHeight = 3.5f;
                settings._restitution = 0.25f;
                settings._softDistance = 1.5f;
                settings._spawnSpacing = {0.5f, 0.f, 0.25f};
                settings._velocityShutter = 0.022f;
                settings._nearFade = {1.f, 4.f};
                settings._skyMask = true;
                settings._emissionGain = 6.f;
                settings._localLightGain = 1.75f;
                settings._flameHeight = 1.5f;
                settings._texture = "particle.dds";
                XML::Document saved;
                SaveParticleEmitterSettings(settings, saved.root());
                ParticleEmitterSettings reopened;
                REQUIRE(LoadParticleEmitterSettings(saved.root(), reopened));
                XML::Document resaved;
                SaveParticleEmitterSettings(reopened, resaved.root());
                CHECK(saved.toString(XML::Indent::TAB) == resaved.toString(XML::Indent::TAB));
                CHECK_FALSE(reopened._enabled);
                CHECK(reopened._shape == shape);
                CHECK(reopened._velocityMode == velocity);
                CHECK(reopened._collision == collision);
                CHECK(reopened == settings);
            }
        }
    }
}

TEST_CASE("Particle XML covers every supported authoring field", "[particles][authoring]")
{
    constexpr const char* fields[] =
    {
        "capacity", "enabled", "seed", "rate", "burstCount", "burstPeriodUS", "burstDelayUS", "shape", "position",
        "halfExtent", "radius", "velocityMode", "velocityMin", "velocityMax", "speed", "lifetime", "size",
        "colourStart", "colourEnd", "gravityScale", "acceleration", "collision", "floorHeight", "restitution", "softDistance",
        "spawnSpacing", "velocityShutter", "nearFade", "skyMask", "emissionGain", "localLightGain", "flameHeight", "texture"
    };
    XML::Document saved;
    SaveParticleEmitterSettings({}, saved.root());
    const XML::Node particles = saved.root().child("particles");
    CHECK(particles.tryAttribute<U32>("version") == 1u);
    const auto countChildren = [](const XML::Node& parent, const std::string_view name)
    {
        size_t count = 0u;
        for ([[maybe_unused]] const XML::Node child : name.empty() ? parent.children() : parent.children(name))
        {
            ++count;
        }
        return count;
    };
    CHECK(countChildren(particles, {}) == std::size(fields) + 1u);
    for (const char* field : fields)
    {
        INFO(field);
        CHECK(countChildren(particles, field) == 1u);
    }
    const XML::Node operations = particles.child("operations");
    REQUIRE(countChildren(operations, {}) == 7u);
    CHECK(operations.firstChild().text() == "shape");
    XML::Node lastOperation;
    for (const XML::Node operation : operations.children())
    {
        lastOperation = operation;
    }
    CHECK(lastOperation.text() == "colourOverLifetime");
}

TEST_CASE("Particle authored capacity round-trips at the maximum and rejects above it", "[particles][authoring]")
{
    ParticleEmitterSettings settings;
    settings._capacity = Config::Particles::MAX_AUTHORED_CAPACITY;
    REQUIRE(ValidateParticleEmitterSettings(settings));
    XML::Document saved;
    SaveParticleEmitterSettings(settings, saved.root());
    ParticleEmitterSettings reopened;
    REQUIRE(LoadParticleEmitterSettings(saved.root(), reopened));
    CHECK(reopened._capacity == Config::Particles::MAX_AUTHORED_CAPACITY);

    settings._capacity = Config::Particles::MAX_AUTHORED_CAPACITY + 1u;
    CHECK_FALSE(ValidateParticleEmitterSettings(settings));
    XML::Document oversize;
    UnitTests::PutXML(oversize.root(), "particles.capacity", Config::Particles::MAX_AUTHORED_CAPACITY + 1u);
    ParticleEmitterSettings previous;
    previous._seed = 7u;
    CHECK_FALSE(LoadParticleEmitterSettings(oversize.root(), previous));
    CHECK(previous._seed == 7u);
    CHECK(previous._capacity == 1024u);
}

TEST_CASE("Particle XML rejects malformed settings without changing the descriptor", "[particles][authoring]")
{
    ParticleEmitterSettings previous;
    previous._seed = 19u;
    const auto checkRejected = [&previous](const char* path, const char* value)
    {
        XML::Document tree;
        UnitTests::PutXML(tree.root(), path, value);
        CHECK_FALSE(LoadParticleEmitterSettings(tree.root(), previous));
        CHECK(previous._seed == 19u);
        CHECK(previous._capacity == 1024u);
    };
    checkRejected("particles@version", "2");
    checkRejected("particles@version", "bad");
    checkRejected("particles.capacity", "0");
    {
        ParticleEmitterSettings tooLong;
        tooLong._texture = std::string(256u, 'x').c_str();
        CHECK_FALSE(ValidateParticleEmitterSettings(tooLong));
    }
    checkRejected("particles.capacity", "32769");
    checkRejected("particles.capacity", "potato");
    checkRejected("particles.enabled", "perhaps");
    checkRejected("particles.rate", "-0.1");
    checkRejected("particles.rate", "nan");
    checkRejected("particles.shape", "2");
    checkRejected("particles.velocityMode", "3");
    checkRejected("particles.collision", "2");
    checkRejected("particles.position@x", "broken");
    checkRejected("particles.halfExtent@z", "-1");
    checkRejected("particles.lifetime@x", "0");
    checkRejected("particles.size@x", "1");
    checkRejected("particles.colourStart@a", "2");
    checkRejected("particles.restitution", "1.1");
    checkRejected("particles.softDistance", "-0.1");
    checkRejected("particles.softDistance", "inf");
    checkRejected("particles.softDistance", "100.5");
    checkRejected("particles.spawnSpacing@y", "-0.1");
    checkRejected("particles.velocityShutter", "-0.01");
    checkRejected("particles.velocityShutter", "0.2");
    checkRejected("particles.nearFade@x", "-1");
    checkRejected("particles.nearFade@x", "1");
    checkRejected("particles.skyMask", "perhaps");
    checkRejected("particles.emissionGain", "-1");
    checkRejected("particles.emissionGain", "inf");
    checkRejected("particles.localLightGain", "129");
    checkRejected("particles.localLightGain", "nan");
    checkRejected("particles.flameHeight", "-1");
    checkRejected("particles.flameHeight", "101");
    checkRejected("particles.texture", std::string(256u, 'x').c_str());
    checkRejected("particles.operations.operation", "velocity");

    XML::Document ordered;
    SaveParticleEmitterSettings({}, ordered.root());
    ordered.root().child("particles").child("operations").firstChild().setText("unknownGenerator");
    CHECK_FALSE(LoadParticleEmitterSettings(ordered.root(), previous));
}

namespace
{
    // Stands in for the resource cache: claiming is atomic, every hit takes a reference, and releases
    // (from deleted nodes and from probes that hit a live name) only take effect at the next frame start.
    struct ParticleNameRegistry
    {
        struct Entry
        {
            std::string _name;
            U32 _refCount{ 0u };
        };

        vector<Entry> _live;
        vector<std::string> _pendingReleases;

        [[nodiscard]] Entry* find(const std::string_view name)
        {
            const auto it = eastl::find_if(_live.begin(), _live.end(), [name](const Entry& entry) { return entry._name == name; });
            return it == _live.end() ? nullptr : &*it;
        }

        [[nodiscard]] bool tryReserve(const std::string_view name)
        {
            if (Entry* entry = find(name); entry != nullptr)
            {
                ++entry->_refCount;
                _pendingReleases.emplace_back(name);
                return false;
            }
            _live.push_back({ std::string(name), 1u });
            return true;
        }

        void frameStart()
        {
            for (const std::string& name : _pendingReleases)
            {
                Entry* entry = find(name);
                REQUIRE(entry != nullptr);
                REQUIRE(entry->_refCount > 0u);
                if (--entry->_refCount == 0u)
                {
                    _live.erase(_live.begin() + (entry - _live.data()));
                }
            }
            _pendingReleases.clear();
        }

        [[nodiscard]] U32 refCount(const std::string_view name)
        {
            const Entry* entry = find(name);
            return entry == nullptr ? 0u : entry->_refCount;
        }

        [[nodiscard]] std::string add(const std::string_view nodeName, const std::initializer_list<std::string_view> ancestorsNearestFirst, const U64 xmlLoadPath = 0u)
        {
            const vector<std::string_view> ancestors(ancestorsNearestFirst);
            const U64 identity = ParticleEmitterIdentityHash(nodeName, { ancestors.data(), ancestors.size() }, xmlLoadPath);
            const Str<256> name = ReserveParticleEmitterName(nodeName, identity, [this](const std::string_view candidate) { return tryReserve(candidate); });
            REQUIRE_FALSE(name.empty());
            return name.c_str();
        }

        void remove(const std::string& name)
        {
            _pendingReleases.emplace_back(name);
        }

        [[nodiscard]] bool allUnique() const
        {
            for (size_t i = 0u; i < _live.size(); ++i)
            {
                for (size_t j = i + 1u; j < _live.size(); ++j)
                {
                    if (_live[i]._name == _live[j]._name)
                    {
                        return false;
                    }
                }
            }
            return true;
        }
    };
}

TEST_CASE("Particle emitter names stay unique after delete-then-add", "[particles]")
{
    ParticleNameRegistry registry;
    const std::string first = registry.add("New_Child_Node_7", {"P", "Root"});
    const std::string second = registry.add("New_Child_Node_7", {"P", "Root"});
    CHECK(first != second);

    registry.remove(first);
    const std::string sameFrame = registry.add("New_Child_Node_7", {"P", "Root"});
    CHECK(sameFrame != first);
    CHECK(sameFrame != second);
    CHECK(registry.allUnique());

    registry.frameStart();
    CHECK(registry.refCount(first) == 0u);
    CHECK(registry.refCount(second) == 1u);
    CHECK(registry.refCount(sameFrame) == 1u);

    const std::string nextFrame = registry.add("New_Child_Node_7", {"P", "Root"});
    CHECK(nextFrame == first);
    registry.frameStart();
    CHECK(registry.refCount(second) == 1u);
    CHECK(registry.refCount(sameFrame) == 1u);
    CHECK(registry.refCount(nextFrame) == 1u);
    CHECK(registry.allUnique());
}

TEST_CASE("Particle emitter names stay unique after reparent-then-add", "[particles]")
{
    ParticleNameRegistry registry;
    // The resource keeps its name when its node moves from A to B.
    const std::string moved = registry.add("Fx", {"A", "Root"});
    const std::string created = registry.add("Fx", {"A", "Root"});
    CHECK(moved != created);
    CHECK(registry.allUnique());
}

TEST_CASE("Particle emitter names stay unique under same-named parents", "[particles]")
{
    SECTION("Editor creation probes for a free name")
    {
        ParticleNameRegistry registry;
        const std::string left = registry.add("Fx", {"Group", "Root"});
        const std::string right = registry.add("Fx", {"Group", "Root"});
        CHECK(left != right);
        CHECK(registry.allUnique());
        registry.frameStart();
        CHECK(registry.refCount(left) == 1u);
        CHECK(registry.refCount(right) == 1u);
    }
    SECTION("XML loading does not depend on the parallel load order")
    {
        constexpr U64 leftPath = 0x1111u;
        constexpr U64 rightPath = 0x2222u;
        ParticleNameRegistry forward;
        const std::string forwardLeft = forward.add("Fx", {"Group", "Root"}, leftPath);
        const std::string forwardRight = forward.add("Fx", {"Group", "Root"}, rightPath);
        ParticleNameRegistry reverse;
        const std::string reverseRight = reverse.add("Fx", {"Group", "Root"}, rightPath);
        const std::string reverseLeft = reverse.add("Fx", {"Group", "Root"}, leftPath);
        CHECK(forwardLeft != forwardRight);
        CHECK(forwardLeft == reverseLeft);
        CHECK(forwardRight == reverseRight);
    }
}

TEST_CASE("Particle emitter naming fails cleanly when no name is free", "[particles]")
{
    U32 attempts = 0u;
    const Str<256> name = ReserveParticleEmitterName("Fx", 1u, [&attempts](const std::string_view)
    {
        ++attempts;
        return false;
    });
    CHECK(name.empty());
    CHECK(attempts == Config::Particles::MAX_EMITTER_NAME_PROBES);
}
}
