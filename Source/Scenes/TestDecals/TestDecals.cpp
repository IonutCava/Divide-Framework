// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TestDecals.h"

#include "Core/Headers/Console.h"

#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"

#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Decals/Headers/DecalPool.h"

#include "ECS/Components/Headers/TransformComponent.h"

namespace Divide
{

namespace
{
    const float3 g_cameraEye{ 38.0f, 9.0f, 14.0f };
    const float3 g_cameraTarget{ 38.0f, 1.5f, 36.0f };

    constexpr const char* g_wallNodes[] = { "Box_1", "Box_2" };
    constexpr const char* g_movingBoxNode = "Box_3";
    constexpr const char* g_offscreenSphereNode = "Sphere_1";

    constexpr U8 g_wallColumns = 5u;
    constexpr U8 g_wallRows = 2u;
    constexpr F32 g_wallDecalSize = 1.6f;

    const float3 g_floorGridCentre{ 38.0f, 0.0f, 26.0f };
    constexpr U8 g_floorColumns = 6u;
    constexpr U8 g_floorRows = 4u;
    constexpr F32 g_floorSpacing = 1.5f;
    constexpr F32 g_floorDecalSize = 1.2f;

    // More than Config::Decals::MAX_DECALS_PER_CLUSTER on one spot, so the heatmap shows the overflow colour there
    const float3 g_overlapStackCentre{ 31.0f, 0.0f, 24.0f };
    constexpr U8 g_overlapStackCount = 40u;
    constexpr F32 g_overlapStackSize = 2.0f;

    constexpr F32 g_decalDepth = 0.6f;
    constexpr F32 g_movingBoxAmplitude = 4.0f;
    constexpr D64 g_movingBoxPeriodS = 6.0;

    /// The decal's +Z is the receiver's outward normal and +Y its up direction
    [[nodiscard]] Decals::Placement PlaceOnSurface(const U16 definition, const float3& centre, const float3& normal, const float3& up, const float2 size, const float3& tint)
    {
        Decals::Placement placement{};
        placement._definition = definition;
        placement._position = centre;
        placement._axisZ = Normalized(normal);
        placement._axisX = Normalized(Cross(up, placement._axisZ));
        placement._axisY = Cross(placement._axisZ, placement._axisX);
        placement._size.set(size.x, size.y, g_decalDepth);
        placement._tint = tint;
        return placement;
    }

    [[nodiscard]] Decals::Placement PlaceOnFloor(const U16 definition, const float3& centre, const F32 size, const float3& tint, const F32 yawRadians = 0.0f)
    {
        const float3 up(-std::sin(yawRadians), 0.0f, -std::cos(yawRadians));
        return PlaceOnSurface(definition, centre, WORLD_Y_AXIS, up, float2(size), tint);
    }

    /// Placeholder look over one of the built-in layers of the decal texture arrays
    [[nodiscard]] Decals::Definition PlaceholderDefinition(const Decals::PlaceholderLayer layer, const bool withSurface, const U8 sortPriority)
    {
        Decals::Definition definition{};
        definition._colourLayer = to_base(layer);
        definition._normalLayer = to_base(layer);
        definition._surfaceLayer = withSurface ? to_base(layer) : Decals::NO_LAYER;
        definition._sortPriority = sortPriority;
        return definition;
    }

    [[nodiscard]] Decals::Placement PlaceOnBoxTop(const U16 definition, const TransformComponent& box, const float3& boxCentre, const float3& tint)
    {
        const float3 centre = boxCentre + float3(0.0f, 0.5f * box.getWorldScale().y, 0.0f);
        const float3 boxForward = box.getWorldOrientation() * WORLD_Z_AXIS;
        return PlaceOnSurface(definition, centre, WORLD_Y_AXIS, -boxForward, float2(0.8f * box.getWorldScale().x), tint);
    }
}

TestDecals::TestDecals(PlatformContext& context, Project& parent, const SceneEntry& entry)
    : Scene(context, parent, entry)
{
}

TestDecals::~TestDecals() = default;

bool TestDecals::load()
{
    const bool loadState = Scene::load();

    Camera::GetUtilityCamera(Camera::UtilityCamera::DEFAULT)->lookAt(g_cameraEye, g_cameraTarget, WORLD_Y_AXIS);

    return loadState;
}

void TestDecals::postLoadMainThread()
{
    Scene::postLoadMainThread();

    _movingBox = _sceneGraph->findNode(g_movingBoxNode);
}

void TestDecals::placeDecals()
{
    if (!decalPool()->enabled())
    {
        Console::warnfn("TestDecals: decals are disabled in the configuration; the scene shows its receivers only");
        return;
    }

    Decals::DecalStore& store = decalPool()->store();

    // Bullet holes sort above blood, so a hole on a splat stays visible when a cluster overflows
    Decals::Definition splat = PlaceholderDefinition(Decals::PlaceholderLayer::SPLAT, false, 0u);
    splat._strengths[to_base(Decals::Channel::METALNESS)] = 0.0f;
    _splatDefinition = store.addDefinition(splat);
    _bulletHoleDefinition = store.addDefinition(PlaceholderDefinition(Decals::PlaceholderLayer::BULLET_HOLE, true, 1u));
    _checkerDefinition = store.addDefinition(PlaceholderDefinition(Decals::PlaceholderLayer::CHECKER, true, 0u));
    const float3 untinted(1.0f);

    U32 placed = 0u;
    const auto add = [&](const Decals::Placement& placement)
    {
        if (store.addAuthored(placement) != Decals::INVALID_SLOT)
        {
            ++placed;
        }
    };

    for (const char* wallName : g_wallNodes)
    {
        SceneGraphNode* wall = _sceneGraph->findNode(wallName);
        if (wall == nullptr)
        {
            Console::errorfn("TestDecals: wall node [ {} ] missing", wallName);
            continue;
        }

        const TransformComponent& transform = *wall->get<TransformComponent>();
        const float3& wallCentre = transform.getWorldPosition();
        const float3& wallScale = transform.getWorldScale();
        const quatf& wallOrientation = transform.getWorldOrientation();

        float3 normal = wallOrientation * WORLD_Z_AXIS;
        if (Dot(normal, g_cameraEye - wallCentre) < 0.0f)
        {
            normal = -normal;
        }
        const float3 along = wallOrientation * WORLD_X_AXIS;
        const float3 faceCentre = wallCentre + normal * (0.5f * wallScale.z);
        const F32 columnSpacing = wallScale.x / g_wallColumns;
        const F32 rowSpacing = wallScale.y / g_wallRows;

        for (U8 row = 0u; row < g_wallRows; ++row)
        {
            for (U8 column = 0u; column < g_wallColumns; ++column)
            {
                const F32 x = (column + 0.5f) * columnSpacing - 0.5f * wallScale.x;
                const F32 y = (row + 0.5f) * rowSpacing - 0.5f * wallScale.y;
                const U16 definition = (row + column) % 2u == 0u ? _bulletHoleDefinition : _splatDefinition;
                add(PlaceOnSurface(definition, faceCentre + along * x + WORLD_Y_AXIS * y, normal, WORLD_Y_AXIS, float2(g_wallDecalSize), untinted));
            }
        }
    }

    for (U8 row = 0u; row < g_floorRows; ++row)
    {
        for (U8 column = 0u; column < g_floorColumns; ++column)
        {
            const float3 offset((column - 0.5f * (g_floorColumns - 1u)) * g_floorSpacing, 0.0f, (row - 0.5f * (g_floorRows - 1u)) * g_floorSpacing);
            const U16 definition = (row + column) % 3u == 0u ? _checkerDefinition : ((row + column) % 3u == 1u ? _splatDefinition : _bulletHoleDefinition);
            add(PlaceOnFloor(definition, g_floorGridCentre + offset, g_floorDecalSize, untinted));
        }
    }

    for (U8 i = 0u; i < g_overlapStackCount; ++i)
    {
        // Each turned a little further, so the blend order of the stack shows in its outline
        add(PlaceOnFloor(i % 2u == 0u ? _splatDefinition : _bulletHoleDefinition, g_overlapStackCentre, g_overlapStackSize, untinted, to_F32(i) * 0.157f));
    }

    if (SceneGraphNode* sphere = _sceneGraph->findNode(g_offscreenSphereNode); sphere != nullptr)
    {
        const TransformComponent& transform = *sphere->get<TransformComponent>();
        const float3 centre = transform.getWorldPosition() + WORLD_Z_AXIS * transform.getWorldScale().z;
        add(PlaceOnSurface(_splatDefinition, centre, WORLD_Z_AXIS, WORLD_Y_AXIS, float2(2.0f), untinted));
    }

    if (_movingBox != nullptr)
    {
        const TransformComponent& transform = *_movingBox->get<TransformComponent>();
        _movingBoxHome = transform.getLocalPosition();
        _movingBoxDecal = store.addAuthored(PlaceOnBoxTop(_checkerDefinition, transform, transform.getWorldPosition(), untinted));
        placed += _movingBoxDecal != Decals::INVALID_SLOT ? 1u : 0u;
    }

    Console::printfn("TestDecals: placed [ {} ] authored decals", placed);
}

void TestDecals::updateSceneStateInternal(const U64 deltaTimeUS)
{
    // This runs before the step's transform update, so world transforms first hold the loaded nodes on the second step
    if (_fixedStepsBeforePlacement > 0u)
    {
        if (--_fixedStepsBeforePlacement == 0u)
        {
            placeDecals();
        }
        return;
    }

    if (_movingBox == nullptr || _movingBoxDecal == Decals::INVALID_SLOT)
    {
        return;
    }

    _movingBoxTimeS += Time::MicrosecondsToSeconds<D64>(deltaTimeUS);
    const F32 offset = g_movingBoxAmplitude * to_F32(std::sin(_movingBoxTimeS * M_PI * 2.0 / g_movingBoxPeriodS));

    TransformComponent& transform = *_movingBox->get<TransformComponent>();
    transform.setPosition(_movingBoxHome + WORLD_X_AXIS * offset);

    // The world transform still holds the previous step, so move it by this step's offset in the parent's space
    float3 worldStep = WORLD_X_AXIS * (offset - _movingBoxOffset);
    _movingBoxOffset = offset;
    const SceneGraphNode* parent = _movingBox->parent();
    if (const TransformComponent* parentTransform = parent != nullptr ? parent->get<TransformComponent>() : nullptr)
    {
        worldStep = parentTransform->getWorldOrientation() * (worldStep * parentTransform->getWorldScale());
    }
    auto updated = decalPool()->store().update(_movingBoxDecal, PlaceOnBoxTop(_checkerDefinition, transform, transform.getWorldPosition() + worldStep, float3(1.0f)));
    DIVIDE_UNUSED(updated);
}

} // namespace Divide
