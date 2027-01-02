// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/NavigationComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Systems/Headers/ECSManager.h"
#include "Editor/Headers/NodeCreator.h"
#include "Editor/Headers/NodeNames.h"
#include "Editor/Widgets/DockedWindows/Headers/PropertyWindowEdits.h"
#include "Environment/Sky/Headers/Sky.h"
#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Shapes/Headers/Mesh.h"
#include "Geometry/Shapes/Headers/SubMesh.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneNodeEventQueue.h"
#include "Graphs/Headers/SceneNodeRemovalQueue.h"
#include "Graphs/Headers/SGNRelationshipCache.h"
#include "Graphs/Headers/SceneNodeFwd.h"
#include "Graphs/Headers/SceneNodeNotifications.h"
#include "Graphs/Headers/SceneGraphIntersection.h"
#include "Graphs/Headers/SceneGraphCollisionBroadphase.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/ProjectManager.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Networking/Headers/Client.h"
#include "Platform/Video/Headers/PlanarTargets.h"
#include "Platform/Video/Headers/RenderPackage.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Decals/Headers/DecalPool.h"
#include "Rendering/Decals/Headers/DecalSpawnQueue.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Rendering/RenderPass/Headers/RenderPassCuller.h"
#include "Scenes/Headers/Scene.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"
#include "UnitTests/Test-Engine/GFXDeviceTestAccess.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "UnitTests/Test-Engine/SceneGraphTestAccess.h"
#include "UnitTests/Test-Engine/TransformTestHelpers.h"

#include <array>
#include <limits>
#include <set>

namespace Divide
{
    namespace Attorney
    {
        class RenderingCompPlanarTestAccess
        {
          public:
            static void SetPlanarTextures( RenderingComponent& comp, const Handle<Texture> reflection, const Handle<Texture> refraction )
            {
                comp._reflectionPlanar.first = reflection;
                comp._refractionPlanar.first = refraction;
            }
            [[nodiscard]] static Handle<Texture> ReflectionTexture( const RenderingComponent& comp ) { return comp._reflectionPlanar.first; }
            [[nodiscard]] static Handle<Texture> RefractionTexture( const RenderingComponent& comp ) { return comp._refractionPlanar.first; }
            [[nodiscard]] static RenderPackage& DisplayPackage( RenderingComponent& comp )
            {
                return comp.getDrawPackage( RenderStagePass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS } );
            }
        };

        class SceneTestAccess
        {
          public:
            static void FlushDirtyData( Scene& scene ) { scene.flushDirtySceneData(); }
            static void SetSun( Scene& scene, Sky& sky, DirectionalLightComponent& light )
            {
                scene._dayNightData._skyInstance = &sky;
                scene._dayNightData._sunLight    = &light;
                scene._dayNightData._resetTime   = false;
            }
            static void UpdateDayNight( Scene& scene ) { scene.updateDayNight( 0u ); }
            static void RebuildWaterBodies( Scene& scene ) { scene.rebuildWaterBodySlots(); }
            [[nodiscard]] static size_t WaterBodyCount( const Scene& scene ) { return scene._waterBodySlots.size(); }
            [[nodiscard]] static ResourceDescriptor<Sky> MakeSkyDescriptor( const Scene& scene, const SceneGraphNode& parentNode, const Str<64>& nodeName )
            {
                return scene.makeSkyDescriptor( parentNode, nodeName );
            }
        };

        class MeshTestAccess
        {
          public:
            /// A loaded model with one part and no geometry
            static void SetPart( Divide::Mesh& mesh, const Handle<SubMesh> part )
            {
                mesh.addSubMesh( part, 0u );
                mesh.setNodeData( { ._meshIndices = { 0u } } );
                mesh.setState( ResourceState::RES_LOADED );
            }

            /// The part is also below a child node of the model
            static void SetPartTwice( Divide::Mesh& mesh, const Handle<SubMesh> part )
            {
                SetPart( mesh, part );
                MeshNodeData root{ ._meshIndices = { 0u } };
                root._children.push_back( { ._meshIndices = { 0u }, ._name = "Arm" } );
                mesh.setNodeData( root );
            }
        };
    }

    TEST_CASE( "Scene ray hits are filtered, deduplicated and ordered in place", "[scene_graph][raycast]" )
    {
        const auto resolveNode = [](const I64 guid)
        {
            switch (guid)
            {
                case 1: return SceneRayNodeInfo{ true, SceneNodeType::TYPE_SPHERE_3D };
                case 2: return SceneRayNodeInfo{ true, SceneNodeType::TYPE_SUBMESH };
                case 3: return SceneRayNodeInfo{ true, SceneNodeType::TYPE_TRANSFORM };
                case 4: return SceneRayNodeInfo{ true, SceneNodeType::TYPE_WATER };
                case 5: return SceneRayNodeInfo{ true, SceneNodeType::TYPE_SUBMESH };
                default: return SceneRayNodeInfo{};
            }
        };
        const SceneNodeType ignored[] = { SceneNodeType::TYPE_WATER };
        SGNIntersectionParams params{};
        params._ignoredTypes = ignored;
        params._ignoredTypesCount = std::size(ignored);

        SECTION( "Invalid, ignored, stale and behind-origin hits are removed" )
        {
            vector<SGNRayResult> results
            {
                { 2, 4.f, false, false, "mesh" },
                { 3, 3.f, false, false, "transform" },
                { 4, 2.f, false, false, "water" },
                { 5, -1.f, false, false, "behind" },
                { 99, 1.f, false, false, "stale" },
                { -1, 1.f, false, false, "invalid" },
                { 1, std::numeric_limits<F32>::quiet_NaN(), false, false, "nan" }
            };
            FinalizeSceneRayHits(params, results, resolveNode);
            REQUIRE(results.size() == 2u);
            CHECK(results[0].sgnGUID == 3);
            CHECK(results[1].sgnGUID == 2);
        }

        SECTION( "Physics and bounds hits deduplicate by node and sort by distance" )
        {
            vector<SGNRayResult> results
            {
                { 1, 5.f, false, false, "sphere" },
                { 1, 2.f, false, false, "sphere" },
                { 99, 0.5f, false, false, "stale" },
                { 2, 4.f, false, false, "mesh" },
                { 3, 3.f, false, false, "transform" }
            };
            FinalizeSceneRayHits(params, results, resolveNode);
            REQUIRE(results.size() == 3u);
            CHECK(results[0].sgnGUID == 1);
            CHECK(results[0].dist == 2.f);
            CHECK(results[1].sgnGUID == 3);
            CHECK(results[2].sgnGUID == 2);
        }

        SECTION( "A node keeps its collision-shape hit over a nearer bounds hit" )
        {
            vector<SGNRayResult> results
            {
                { 1, 4.f, false, false, "sphere bounds" },
                { 1, 4.2f, false, true, "sphere body" }
            };
            FinalizeSceneRayHits(params, results, resolveNode);
            REQUIRE(results.size() == 1u);
            CHECK(results[0].collider);
            CHECK(results[0].dist == 4.2f);
        }

        SECTION( "LOS excludes transforms" )
        {
            params._includeTransformNodes = false;
            vector<SGNRayResult> results
            {
                { 1, 1.f, false, false, "sphere" },
                { 2, 4.f, false, false, "mesh" },
                { 3, 3.f, false, false, "transform" }
            };
            FinalizeSceneRayHits(params, results, resolveNode);
            REQUIRE(results.size() == 2u);
            CHECK(results[0].sgnGUID == 1);
            CHECK(results[1].sgnGUID == 2);
        }

        SECTION( "Equal-distance hits have deterministic GUID order" )
        {
            vector<SGNRayResult> results
            {
                { 2, 2.f, false, false, "mesh" },
                { 1, 2.f, false, false, "sphere" }
            };
            FinalizeSceneRayHits(params, results, resolveNode);
            REQUIRE(results.size() == 2u);
            CHECK(results[0].sgnGUID == 1);
            CHECK(results[1].sgnGUID == 2);
        }
    }

    TEST_CASE( "Only shadow-casting geometry invalidates cached shadows", "[scene_graph][shadows][render_smoke]" )
    {
        for (const SceneNodeType type : {SceneNodeType::TYPE_SPHERE_3D, SceneNodeType::TYPE_BOX_3D,
                                        SceneNodeType::TYPE_QUAD_3D, SceneNodeType::TYPE_SUBMESH,
                                        SceneNodeType::TYPE_TERRAIN, SceneNodeType::TYPE_VEGETATION,
                                        SceneNodeType::TYPE_PARTICLE_EMITTER})
        {
            CAPTURE(to_base(type));
            CHECK(IsShadowCaster(type, true));
            CHECK_FALSE(IsShadowCaster(type, false));
        }

        // Light nodes and aggregate mesh/root bounds are not rendered geometry.
        for (const SceneNodeType type : {SceneNodeType::TYPE_TRANSFORM, SceneNodeType::TYPE_MESH,
                                        SceneNodeType::TYPE_SKY, SceneNodeType::TYPE_WATER,
                                        SceneNodeType::TYPE_INFINITEPLANE, SceneNodeType::COUNT})
        {
            CAPTURE(to_base(type));
            CHECK_FALSE(IsShadowCaster(type, true));
            CHECK_FALSE(IsShadowCaster(type, false));
        }
    }

    namespace
    {
        ECS::CustomEvent MakeEvent(const U32 id)
        {
            ECS::CustomEvent event{};
            event._type = ECS::CustomEvent::Type::EntityFlagChanged;
            event._flag = id;
            event._data = id ^ 0xA5A55A5Au;
            return event;
        }

        struct RemovalTestGraph
        {
            struct Node
            {
                I64 _guid = -1;
                I64 _parent = -1;
                bool _alive = false;
                vector<I64> _children;
            };

            std::array<Node, 5u> _nodes
            {{
                { 0, -1, true, { 1, 2, 3 } },
                { 1, 0, true, { 4 } },
                { 2, 0, true, {} },
                { 3, 0, true, {} },
                { 4, 1, true, {} }
            }};
            vector<I64> _removed;

            Node* resolve(const I64 guid)
            {
                if (guid < 0 || guid >= to_I64(_nodes.size()))
                {
                    return nullptr;
                }
                Node& node = _nodes[to_size(guid)];
                return node._alive ? &node : nullptr;
            }

            void remove(Node& node)
            {
                const vector<I64> children = node._children;
                for (const I64 child : children)
                {
                    if (Node* childNode = resolve(child))
                    {
                        remove(*childNode);
                    }
                }
                if (Node* parent = resolve(node._parent))
                {
                    erase_if(parent->_children, [&node](const I64 child) { return child == node._guid; });
                }
                node._alive = false;
                _removed.push_back(node._guid);
            }

            void move(const I64 guid, const I64 newParent)
            {
                Node& node = *resolve(guid);
                Node& oldParent = *resolve(node._parent);
                erase_if(oldParent._children, [guid](const I64 child) { return child == guid; });
                node._parent = newParent;
                resolve(newParent)->_children.push_back(guid);
            }
        };

        class RelationshipCacheProbe final : public SGNRelationshipCache
        {
        public:
            RelationshipCacheProbe() : SGNRelationshipCache(nullptr) {}

            void replace(const I64 child, const I64 parent, const I64 sibling)
            {
                clearEntries();
                _childrenRecursiveCache.push_back({ child, 0u });
                _parentRecursiveCache.push_back({ parent, 0u });
                _siblingCache.push_back({ sibling, 0u });
                _isValid = true;
            }
        };
    }

    TEST_CASE( "Scene node events retain large bursts and defer reentrant events", "[scene_graph][threading][render_smoke]" )
    {
        SceneNodeEventQueue queue;
        constexpr U32 count = 1024u + 32u;
        for (U32 i = 0u; i < count; ++i)
        {
            queue.push(MakeEvent(i));
        }

        vector<U32> received;
        queue.drain([&](const ECS::CustomEvent& event)
        {
            CHECK(event._data == (event._flag ^ 0xA5A55A5Au));
            received.push_back(event._flag);
        });
        REQUIRE(received.size() == count);
        for (U32 i = 0u; i < count; ++i)
        {
            CHECK(received[i] == i);
        }

        queue.push(MakeEvent(count));
        queue.drain([&](const ECS::CustomEvent& event)
        {
            received.push_back(event._flag);
            queue.push(MakeEvent(count + 1u));
        });
        REQUIRE(received.size() == count + 1u);
        queue.drain([&](const ECS::CustomEvent& event)
        {
            received.push_back(event._flag);
        });
        REQUIRE(received.size() == count + 2u);
        CHECK(received.back() == count + 1u);
    }

    TEST_CASE( "Concurrent scene event producers publish complete payloads once", "[scene_graph][threading][render_smoke]" )
    {
        SceneNodeEventQueue queue;
        constexpr U32 producerCount = 4u;
        constexpr U32 eventsPerProducer = 1000u;
        constexpr U32 eventCount = producerCount * eventsPerProducer;
        std::array<U32, eventCount> received{};
        std::atomic_uint finished{0u};
        std::array<std::thread, producerCount> producers;
        for (U32 producer = 0u; producer < producerCount; ++producer)
        {
            producers[producer] = std::thread([&, producer]
            {
                for (U32 i = 0u; i < eventsPerProducer; ++i)
                {
                    queue.push(MakeEvent(producer * eventsPerProducer + i));
                }
                finished.fetch_add(1u);
            });
        }

        U32 invalid = 0u;
        const auto record = [&](const ECS::CustomEvent& event)
        {
            if (event._type != ECS::CustomEvent::Type::EntityFlagChanged ||
                event._flag >= eventCount ||
                event._data != (event._flag ^ 0xA5A55A5Au))
            {
                ++invalid;
            }
            else
            {
                ++received[event._flag];
            }
        };
        while (finished.load() != producerCount)
        {
            queue.drain(record);
            std::this_thread::yield();
        }
        for (std::thread& producer : producers)
        {
            producer.join();
        }
        queue.drain(record);

        CHECK(invalid == 0u);
        for (const U32 count : received)
        {
            CHECK(count == 1u);
        }
    }

    TEST_CASE( "Scene node event queues ask for one drain however many events arrive", "[scene_graph]" )
    {
        SceneNodeEventQueue queue;
        queue.push( MakeEvent( 0u ) );
        CHECK( queue.requestDrain() );
        queue.push( MakeEvent( 1u ) );
        CHECK_FALSE( queue.requestDrain() );

        // An event sent while the queue is draining waits for the next drain, so it has to ask for one.
        U32 received = 0u;
        U32 requests = 0u;
        queue.drain( [&]( const ECS::CustomEvent& )
        {
            ++received;
            queue.push( MakeEvent( 2u ) );
            requests += queue.requestDrain() ? 1u : 0u;
        } );
        CHECK( received == 2u );
        CHECK( requests == 1u );

        queue.drain( [&]( const ECS::CustomEvent& ) { ++received; } );
        CHECK( received == 4u );
        CHECK( queue.requestDrain() );
    }

    TEST_CASE( "Scene node events are never left behind without a drain request", "[scene_graph][threading]" )
    {
        SceneNodeEventQueue queue;
        constexpr U32 producerCount = 4u;
        constexpr U32 eventsPerProducer = 5000u;
        std::atomic_uint pendingDrains{ 0u };
        std::atomic_uint maxPendingDrains{ 0u };
        std::atomic_uint finished{ 0u };
        std::array<std::thread, producerCount> producers;
        for ( std::thread& producer : producers )
        {
            producer = std::thread( [&]
            {
                for ( U32 i = 0u; i < eventsPerProducer; ++i )
                {
                    queue.push( MakeEvent( i ) );
                    if ( queue.requestDrain() )
                    {
                        const U32 pending = pendingDrains.fetch_add( 1u ) + 1u;
                        U32 previousMax = maxPendingDrains.load();
                        while ( previousMax < pending && !maxPendingDrains.compare_exchange_weak( previousMax, pending ) )
                        {
                        }
                    }
                }
                finished.fetch_add( 1u );
            } );
        }

        // Drains only when asked to, as the scene graph does.
        U32 received = 0u;
        while ( finished.load() != producerCount || pendingDrains.load() > 0u )
        {
            if ( pendingDrains.load() > 0u )
            {
                pendingDrains.fetch_sub( 1u );
                queue.drain( [&]( const ECS::CustomEvent& ) { ++received; } );
            }
        }
        for ( std::thread& producer : producers )
        {
            producer.join();
        }
        CHECK( received == producerCount * eventsPerProducer );
        CHECK( maxPendingDrains.load() == 1u );
    }

    TEST_CASE( "Scene node events ignore empty drains and keep each producer's order", "[scene_graph][threading][render_smoke]" )
    {
        SceneNodeEventQueue queue;
        U32 calls = 0u;
        queue.drain([&](const ECS::CustomEvent&) { ++calls; });
        CHECK(calls == 0u);

        constexpr U32 producerCount = 3u;
        constexpr U32 eventsPerProducer = 500u;
        std::array<std::thread, producerCount> producers;
        for (U32 producer = 0u; producer < producerCount; ++producer)
        {
            producers[producer] = std::thread([&, producer]
            {
                for (U32 i = 0u; i < eventsPerProducer; ++i)
                {
                    queue.push(MakeEvent(producer * eventsPerProducer + i));
                }
            });
        }
        for (std::thread& producer : producers)
        {
            producer.join();
        }

        std::array<U32, producerCount> next{};
        U32 outOfOrder = 0u;
        queue.drain([&](const ECS::CustomEvent& event)
        {
            const U32 producer = event._flag / eventsPerProducer;
            if (producer >= producerCount || event._flag % eventsPerProducer != next[producer]++)
            {
                ++outOfOrder;
            }
        });
        CHECK(outOfOrder == 0u);
        for (const U32 count : next)
        {
            CHECK(count == eventsPerProducer);
        }

        calls = 0u;
        queue.drain([&](const ECS::CustomEvent&) { ++calls; });
        CHECK(calls == 0u);
        queue.push(MakeEvent(7u));
        queue.drain([&](const ECS::CustomEvent& event)
        {
            ++calls;
            CHECK(event._flag == 7u);
        });
        CHECK(calls == 1u);
    }

    TEST_CASE( "Scene node events pushed during concurrent drains are never lost", "[scene_graph][threading][render_smoke]" )
    {
        SceneNodeEventQueue queue;
        constexpr U32 producerCount = 4u;
        constexpr U32 eventsPerProducer = 2000u;
        constexpr U32 eventCount = producerCount * eventsPerProducer;
        std::array<U32, eventCount> received{};
        std::atomic_uint finished{0u};
        std::array<std::thread, producerCount> producers;
        for (U32 producer = 0u; producer < producerCount; ++producer)
        {
            producers[producer] = std::thread([&, producer]
            {
                for (U32 i = 0u; i < eventsPerProducer; ++i)
                {
                    queue.push(MakeEvent(producer * eventsPerProducer + i));
                }
                finished.fetch_add(1u);
            });
        }

        const auto record = [&](const ECS::CustomEvent& event)
        {
            if (event._flag < eventCount)
            {
                ++received[event._flag];
            }
        };
        while (finished.load() != producerCount)
        {
            queue.drain(record);
        }
        for (std::thread& producer : producers)
        {
            producer.join();
        }
        queue.drain(record);

        for (const U32 count : received)
        {
            CHECK(count == 1u);
        }
    }

    TEST_CASE( "Deferred node removal follows stable identities across topology changes", "[scene_graph][threading][render_smoke]" )
    {
        SceneNodeRemovalQueue queue;
        RemovalTestGraph graph;
        vector<I64> processed;
        const auto resolve = [&](const I64 guid) { return graph.resolve(guid); };
        const auto remove = [&](RemovalTestGraph::Node& node)
        {
            processed.push_back(node._guid);
            graph.remove(node);
        };

        SECTION( "a sibling removal does not change the target" )
        {
            queue.push(2);
            graph.remove(*graph.resolve(1));
            queue.drain(resolve, remove);
            CHECK(graph.resolve(2) == nullptr);
            CHECK(graph.resolve(3) != nullptr);
            CHECK(processed == vector<I64>{ 2 });
        }

        SECTION( "a reparented target is removed from its current parent" )
        {
            queue.push(2);
            graph.move(2, 3);
            queue.drain(resolve, remove);
            CHECK(graph.resolve(2) == nullptr);
            REQUIRE(graph.resolve(3) != nullptr);
            CHECK(graph.resolve(3)->_children.empty());
            CHECK(graph.resolve(1) != nullptr);
        }

        SECTION( "nested and duplicate removals do not resolve destroyed descendants" )
        {
            queue.push(1);
            queue.push(4);
            queue.push(1);
            queue.drain(resolve, remove);
            CHECK(graph.resolve(1) == nullptr);
            CHECK(graph.resolve(4) == nullptr);
            CHECK(processed == vector<I64>{ 1 });
            CHECK(graph.resolve(2) != nullptr);
        }

        SECTION( "reentrant requests wait for the next batch" )
        {
            queue.push(2);
            queue.push(99);
            queue.drain(resolve, [&](RemovalTestGraph::Node& node)
            {
                remove(node);
                queue.push(3);
            });
            CHECK(graph.resolve(2) == nullptr);
            CHECK(graph.resolve(3) != nullptr);
            queue.drain(resolve, remove);
            CHECK(graph.resolve(3) == nullptr);
        }
    }

    TEST_CASE( "Concurrent deferred removal requests are deduplicated", "[scene_graph][threading][render_smoke]" )
    {
        SceneNodeRemovalQueue queue;
        constexpr U32 producerCount = 4u;
        constexpr U32 perProducer = 250u;
        constexpr U32 count = producerCount * perProducer;
        std::array<U32, count> removed{};
        std::array<std::thread, producerCount> producers;
        for (U32 producer = 0u; producer < producerCount; ++producer)
        {
            producers[producer] = std::thread([&, producer]
            {
                for (U32 index = 0u; index < perProducer; ++index)
                {
                    const I64 guid = to_I64(producer * perProducer + index);
                    queue.push(guid);
                    queue.push(guid);
                }
            });
        }
        for (std::thread& producer : producers)
        {
            producer.join();
        }
        queue.drain([&](const I64 guid) { return &removed[to_size(guid)]; },
                    [](U32& occurrences) { ++occurrences; });
        for (const U32 occurrences : removed)
        {
            CHECK(occurrences == 1u);
        }
    }

    TEST_CASE( "Deferred removal clear discards pending requests and the queue stays usable", "[scene_graph][threading][render_smoke]" )
    {
        SceneNodeRemovalQueue queue;
        RemovalTestGraph graph;
        const auto resolve = [&](const I64 guid) { return graph.resolve(guid); };
        const auto remove = [&](RemovalTestGraph::Node& node) { graph.remove(node); };

        for (I64 guid = 0; guid < 200; ++guid)
        {
            queue.push(guid % 5);
        }
        queue.clear();
        queue.drain(resolve, remove);
        CHECK(graph._removed.empty());

        queue.push(3);
        queue.drain(resolve, remove);
        CHECK(graph._removed == vector<I64>{ 3 });
    }

    TEST_CASE( "Deferred removal requests racing with a drain are retained exactly once", "[scene_graph][threading][render_smoke]" )
    {
        SceneNodeRemovalQueue queue;
        constexpr U32 producerCount = 4u;
        constexpr U32 perProducer = 500u;
        constexpr U32 count = producerCount * perProducer;
        std::array<U32, count> removed{};
        std::atomic_uint finished{0u};
        std::array<std::thread, producerCount> producers;
        for (U32 producer = 0u; producer < producerCount; ++producer)
        {
            producers[producer] = std::thread([&, producer]
            {
                for (U32 index = 0u; index < perProducer; ++index)
                {
                    queue.push(to_I64(producer * perProducer + index));
                }
                finished.fetch_add(1u);
            });
        }

        const auto resolve = [&](const I64 guid) { return &removed[to_size(guid)]; };
        const auto remove = [](U32& occurrences) { ++occurrences; };
        while (finished.load() != producerCount)
        {
            queue.drain(resolve, remove);
        }
        for (std::thread& producer : producers)
        {
            producer.join();
        }
        queue.drain(resolve, remove);

        for (const U32 occurrences : removed)
        {
            CHECK(occurrences == 1u);
        }
    }

    TEST_CASE( "Rebuilt relationship entries discard previous topology", "[scene_graph][threading][render_smoke]" )
    {
        RelationshipCacheProbe cache;
        using Type = SGNRelationshipCache::RelationshipType;
        cache.replace(1, 2, 3);
        CHECK(cache.validateRelationship(1, Type::CHILD));
        CHECK(cache.validateRelationship(2, Type::PARENT));
        CHECK(cache.validateRelationship(3, Type::SIBLING));
        cache.replace(4, 5, 6);
        CHECK_FALSE(cache.validateRelationship(1, Type::CHILD));
        CHECK_FALSE(cache.validateRelationship(2, Type::PARENT));
        CHECK_FALSE(cache.validateRelationship(3, Type::SIBLING));
        CHECK(cache.validateRelationship(4, Type::CHILD));
        CHECK(cache.validateRelationship(5, Type::PARENT));
        CHECK(cache.validateRelationship(6, Type::SIBLING));
    }

    namespace
    {
        ECS::CustomEvent NotificationEvent( const ECS::CustomEvent::Type type, const U32 flag = 0u )
        {
            ECS::CustomEvent event{};
            event._type = type;
            event._flag = flag;
            return event;
        }

        constexpr U8 Spatial = to_base( NodeNotification::SPATIAL_CHANGED );
        constexpr U8 Pose = to_base( NodeNotification::POSE_INTERPOLATES );
        constexpr U8 Moved = to_base( NodeNotification::MOVED );
        constexpr U8 ShaderReady = to_base( NodeNotification::SHADER_READY );
        constexpr U8 Posed = to_base( NodeNotification::POSED );
        constexpr U8 None = to_base( NodeNotification::NONE );
    }

    TEST_CASE( "Every node event type has a declared notification", "[scene_graph][notifications]" )
    {
        // Adding an event type fails here until its notifications are decided and listed.
        const auto expected = []( const ECS::CustomEvent::Type type ) -> U8
        {
            switch ( type )
            {
                case ECS::CustomEvent::Type::TransformUpdated: return Moved | Spatial | Pose;
                case ECS::CustomEvent::Type::AnimationUpdated: return Posed;
                case ECS::CustomEvent::Type::AnimationChanged:
                case ECS::CustomEvent::Type::AnimationReSync:
                case ECS::CustomEvent::Type::BoundsUpdated: return Spatial;
                case ECS::CustomEvent::Type::NewShaderReady: return ShaderReady;
                case ECS::CustomEvent::Type::RelationshipCacheInvalidated:
                case ECS::CustomEvent::Type::EntityPostLoad:
                case ECS::CustomEvent::Type::EntityFlagChanged: return None;
                case ECS::CustomEvent::Type::COUNT:
                default: break;
            }
            return 0xFFu;
        };

        for ( U8 i = 0u; i < to_base( ECS::CustomEvent::Type::COUNT ); ++i )
        {
            const auto type = static_cast<ECS::CustomEvent::Type>(i);
            INFO( "event type index " << to_U32( i ) );
            REQUIRE( expected( type ) != 0xFFu );
            CHECK( NotificationsForEvent( NotificationEvent( type ) ) == expected( type ) );
        }
    }

    TEST_CASE( "A ready shader raises no spatial, moved or collision notification", "[scene_graph][notifications]" )
    {
        NodeNotifications notifications;
        for ( U32 stage = 0u; stage < 6u; ++stage )
        {
            notifications.add( NotificationEvent( ECS::CustomEvent::Type::NewShaderReady ) );
        }

        CHECK( notifications.has( NodeNotification::SHADER_READY ) );
        CHECK_FALSE( notifications.has( NodeNotification::SPATIAL_CHANGED ) );
        CHECK_FALSE( notifications.has( NodeNotification::MOVED ) );
        CHECK_FALSE( notifications.has( NodeNotification::POSE_INTERPOLATES ) );
        CHECK( notifications._spatialRequests == 0u );
    }

    TEST_CASE( "Entity flag events only raise a spatial change for active", "[scene_graph][notifications]" )
    {
        using Flags = SceneGraphNode::Flags;
        CHECK( NotificationsForEvent( NotificationEvent( ECS::CustomEvent::Type::EntityFlagChanged, static_cast<U32>( Flags::ACTIVE ) ) ) == Spatial );
        for ( const Flags flag : { Flags::HOVERED, Flags::SELECTED, Flags::VISIBILITY_LOCKED, Flags::SELECTION_LOCKED,
                                   Flags::IS_CONTAINER, Flags::VEGETATION_TREE, Flags::SHADOW_AT_ANY_SIZE } )
        {
            CHECK( NotificationsForEvent( NotificationEvent( ECS::CustomEvent::Type::EntityFlagChanged, static_cast<U32>( flag ) ) ) == None );
        }
    }

    TEST_CASE( "Repeated spatial events coalesce into one notification and keep the pose flag", "[scene_graph][notifications]" )
    {
        NodeNotifications notifications;
        notifications.add( NotificationEvent( ECS::CustomEvent::Type::BoundsUpdated ) );
        notifications.add( NotificationEvent( ECS::CustomEvent::Type::AnimationUpdated ) );
        notifications.add( NotificationEvent( ECS::CustomEvent::Type::NewShaderReady ) );
        notifications.add( NotificationEvent( ECS::CustomEvent::Type::TransformUpdated ) );
        notifications.add( NotificationEvent( ECS::CustomEvent::Type::BoundsUpdated ) );

        // The mask is applied once per drain; the request count still reports how many events asked.
        CHECK( notifications._mask == (Spatial | Pose | Moved | ShaderReady | Posed) );
        CHECK( notifications._spatialRequests == 3u );
        CHECK( notifications.has( NodeNotification::POSE_INTERPOLATES ) );
    }

    TEST_CASE( "A new pose asks for no collision or spatial work", "[scene_graph][notifications]" )
    {
        NodeNotifications notifications;
        notifications.add( NotificationEvent( ECS::CustomEvent::Type::AnimationUpdated ) );

        CHECK( notifications._mask == Posed );
        CHECK( notifications._spatialRequests == 0u );
    }

    TEST_CASE( "A pose that moves between ticks keeps its shadows moving, with and without new bounds", "[scene_graph][notifications]" )
    {
        NodeNotifications notifications;
        notifications.add( NotificationEvent( ECS::CustomEvent::Type::AnimationUpdated, 1u ) );
        CHECK( notifications._mask == (Posed | Pose) );

        notifications.add( NotificationEvent( ECS::CustomEvent::Type::BoundsUpdated ) );
        CHECK( notifications._mask == (Posed | Pose | Spatial) );
    }

    TEST_CASE( "Bounds and animation changes alone do not interpolate the pose", "[scene_graph][notifications]" )
    {
        NodeNotifications notifications;
        notifications.add( NotificationEvent( ECS::CustomEvent::Type::BoundsUpdated ) );
        notifications.add( NotificationEvent( ECS::CustomEvent::Type::AnimationChanged ) );

        CHECK( notifications._mask == Spatial );
        CHECK_FALSE( notifications.has( NodeNotification::MOVED ) );
        CHECK_FALSE( notifications.has( NodeNotification::POSE_INTERPOLATES ) );
        CHECK( notifications._spatialRequests == 2u );
    }

    namespace
    {
        struct BroadphaseTestBounds
        {
            I64 _guid = -1;
            BoundingBox _box{};
            BoundingSphere _sphere{};
            bool _hasRigidBody = false;
            bool _collisionsEnabled = true;
            bool _isStatic = false;
            bool _hasListener = true;

            BroadphaseTestBounds( const I64 guid, const float3& minPt, const float3& maxPt,
                                  const bool hasRigidBody = true, const bool collisionsEnabled = true, const bool isStatic = false )
                : _guid( guid )
                , _box( minPt, maxPt )
                , _hasRigidBody( hasRigidBody )
                , _collisionsEnabled( collisionsEnabled )
                , _isStatic( isStatic )
            {
                _sphere.fromBoundingBox( _box );
            }

            [[nodiscard]] const BoundingBox& getBoundingBox() const noexcept { return _box; }
            [[nodiscard]] const BoundingSphere& getBoundingSphere() const noexcept { return _sphere; }
        };

        void SyncBroadphaseNode( SceneGraphCollisionBroadphase<BroadphaseTestBounds>& broadphase, BroadphaseTestBounds& node )
        {
            if ( node._hasRigidBody && node._collisionsEnabled )
            {
                broadphase.registerOrUpdate( node._guid, &node, node._isStatic, node._hasListener );
            }
            else
            {
                broadphase.unregister( node._guid );
            }
        }

        using BroadphaseHits = fixed_vector<BroadphaseTestBounds*, 16u, true>;

        [[nodiscard]] U32 QueryBroadphase( const SceneGraphCollisionBroadphase<BroadphaseTestBounds>& broadphase, const BroadphaseTestBounds& node, BroadphaseHits& hitsOut )
        {
            return broadphase.query( node._guid,               //queryGuid
                                     node.getBoundingSphere(), //querySphere
                                     node.getBoundingBox(),    //queryBox
                                     node._isStatic,           //queryIsStatic
                                     node._hasListener,        //queryHasListener
                                     hitsOut );                //hitsOut
        }
    }

    TEST_CASE( "Collision broadphase detects overlapping rigid-body pairs and excludes self and static-static pairs", "[scene_graph][collision]" )
    {
        SceneGraphCollisionBroadphase<BroadphaseTestBounds> broadphase;

        BroadphaseTestBounds dynamicA{ 1, float3{ 0.f, 0.f, 0.f }, float3{ 2.f, 2.f, 2.f }, true, true, false };
        BroadphaseTestBounds dynamicOverlapping{ 2, float3{ 1.f, 1.f, 1.f }, float3{ 3.f, 3.f, 3.f }, true, true, false };
        BroadphaseTestBounds dynamicDisjoint{ 3, float3{ 10.f, 0.f, 0.f }, float3{ 12.f, 2.f, 2.f }, true, true, false };
        BroadphaseTestBounds staticOverlapping{ 4, float3{ -1.f, -1.f, -1.f }, float3{ 0.5f, 0.5f, 0.5f }, true, true, true };
        BroadphaseTestBounds staticOther{ 5, float3{ -0.9f, -0.9f, -0.9f }, float3{ -0.2f, -0.2f, -0.2f }, true, true, true };

        SyncBroadphaseNode( broadphase, dynamicA );
        SyncBroadphaseNode( broadphase, dynamicOverlapping );
        SyncBroadphaseNode( broadphase, dynamicDisjoint );
        SyncBroadphaseNode( broadphase, staticOverlapping );
        SyncBroadphaseNode( broadphase, staticOther );

        BroadphaseHits hits;
        const U32 visitedDynamic = QueryBroadphase( broadphase, dynamicA, hits );
        CHECK( visitedDynamic == 4u );
        REQUIRE( hits.size() == 2u );
        CHECK( std::find( hits.begin(), hits.end(), &dynamicOverlapping ) != hits.end() );
        CHECK( std::find( hits.begin(), hits.end(), &staticOverlapping ) != hits.end() );
        CHECK( std::find( hits.begin(), hits.end(), &dynamicA ) == hits.end() );
        CHECK( std::find( hits.begin(), hits.end(), &dynamicDisjoint ) == hits.end() );

        // Static query skips static candidates (staticOther) and only visits dynamic candidates.
        hits.clear();
        const U32 visitedStatic = QueryBroadphase( broadphase, staticOverlapping, hits );
        CHECK( visitedStatic == 3u );
        REQUIRE( hits.size() == 1u );
        CHECK( hits[0] == &dynamicA );

        // Switching staticOther to dynamic makes it visible to staticOverlapping.
        staticOther._isStatic = false;
        broadphase.updateStaticState( staticOther._guid, false );
        hits.clear();
        const U32 visitedAfterUsageChange = QueryBroadphase( broadphase, staticOverlapping, hits );
        CHECK( visitedAfterUsageChange == 4u );
        REQUIRE( hits.size() == 2u );
        CHECK( std::find( hits.begin(), hits.end(), &staticOther ) != hits.end() );
    }

    TEST_CASE( "Collision broadphase handles node addition, removal, and collision toggling without visiting non-collidable nodes", "[scene_graph][collision]" )
    {
        SceneGraphCollisionBroadphase<BroadphaseTestBounds> broadphase;

        // Populate many non-rigid-body and collision-disabled nodes that must never enter or be visited by the broadphase.
        vector<BroadphaseTestBounds> nonCollidable;
        nonCollidable.reserve( 200u );
        for ( I64 i = 0; i < 100; ++i )
        {
            nonCollidable.emplace_back( 1000 + i, float3{ 0.f, 0.f, 0.f }, float3{ 2.f, 2.f, 2.f }, false, true, false );
            SyncBroadphaseNode( broadphase, nonCollidable.back() );
        }
        for ( I64 i = 0; i < 100; ++i )
        {
            nonCollidable.emplace_back( 2000 + i, float3{ 0.f, 0.f, 0.f }, float3{ 2.f, 2.f, 2.f }, true, false, false );
            SyncBroadphaseNode( broadphase, nonCollidable.back() );
        }
        CHECK( broadphase.size() == 0u );

        BroadphaseTestBounds bodyA{ 10, float3{ 0.f, 0.f, 0.f }, float3{ 2.f, 2.f, 2.f }, true, true, false };
        BroadphaseTestBounds bodyB{ 11, float3{ 1.f, 0.f, 0.f }, float3{ 3.f, 2.f, 2.f }, true, true, false };
        BroadphaseTestBounds bodyC{ 12, float3{ 1.5f, 0.f, 0.f }, float3{ 3.5f, 2.f, 2.f }, true, true, false };
        SyncBroadphaseNode( broadphase, bodyA );
        SyncBroadphaseNode( broadphase, bodyB );
        SyncBroadphaseNode( broadphase, bodyC );
        CHECK( broadphase.size() == 3u );

        BroadphaseHits hits;
        CHECK( QueryBroadphase( broadphase, bodyA, hits ) == 2u );
        CHECK( hits.size() == 2u );

        // Disable collisions on bodyB (middle entry: exercises swap-and-pop index maintenance).
        bodyB._collisionsEnabled = false;
        SyncBroadphaseNode( broadphase, bodyB );
        CHECK( broadphase.size() == 2u );
        CHECK_FALSE( broadphase.contains( bodyB._guid ) );
        CHECK( broadphase.contains( bodyC._guid ) );

        hits.clear();
        CHECK( QueryBroadphase( broadphase, bodyA, hits ) == 1u );
        REQUIRE( hits.size() == 1u );
        CHECK( hits[0] == &bodyC );

        // Re-enable collisions on bodyB.
        bodyB._collisionsEnabled = true;
        SyncBroadphaseNode( broadphase, bodyB );
        CHECK( broadphase.size() == 3u );

        hits.clear();
        CHECK( QueryBroadphase( broadphase, bodyA, hits ) == 2u );
        CHECK( hits.size() == 2u );

        // Remove bodyC (destruction / RigidBodyComponent removal).
        broadphase.unregister( bodyC._guid );
        CHECK( broadphase.size() == 2u );
        CHECK_FALSE( broadphase.contains( bodyC._guid ) );

        hits.clear();
        CHECK( QueryBroadphase( broadphase, bodyA, hits ) == 1u );
        REQUIRE( hits.size() == 1u );
        CHECK( hits[0] == &bodyB );

        broadphase.clear();
        CHECK( broadphase.size() == 0u );
        hits.clear();
        CHECK( QueryBroadphase( broadphase, bodyA, hits ) == 0u );
        CHECK( hits.empty() );
    }

    TEST_CASE( "Collision broadphase only reports pairs in which one side has a listener", "[scene_graph][collision]" )
    {
        SceneGraphCollisionBroadphase<BroadphaseTestBounds> broadphase;

        BroadphaseTestBounds bodyA{ 1, float3{ 0.f, 0.f, 0.f }, float3{ 2.f, 2.f, 2.f } };
        BroadphaseTestBounds bodyB{ 2, float3{ 1.f, 0.f, 0.f }, float3{ 3.f, 2.f, 2.f } };
        BroadphaseTestBounds bodyC{ 3, float3{ 1.5f, 0.f, 0.f }, float3{ 3.5f, 2.f, 2.f } };
        for ( BroadphaseTestBounds* body : { &bodyA, &bodyB, &bodyC } )
        {
            body->_hasListener = false;
            SyncBroadphaseNode( broadphase, *body );
        }

        BroadphaseHits hits;
        const auto queryHits = [&broadphase, &hits]( const BroadphaseTestBounds& body )
        {
            hits.clear();
            const U32 visited = QueryBroadphase( broadphase, body, hits );
            DIVIDE_UNUSED( visited );
            return hits.size();
        };

        CHECK_FALSE( broadphase.hasListeners() );
        CHECK( queryHits( bodyA ) == 0u );

        // A listener that starts after registration hears about its own moves and about others moving into it.
        bodyB._hasListener = true;
        broadphase.updateListener( bodyB._guid, true );
        CHECK( broadphase.hasListeners() );
        CHECK( queryHits( bodyB ) == 2u );
        REQUIRE( queryHits( bodyA ) == 1u );
        CHECK( hits[0] == &bodyB );

        // Registering again or repeating the state must not count the same listener twice.
        SyncBroadphaseNode( broadphase, bodyB );
        broadphase.updateListener( bodyB._guid, true );
        bodyB._hasListener = false;
        broadphase.updateListener( bodyB._guid, false );
        CHECK_FALSE( broadphase.hasListeners() );
        CHECK( queryHits( bodyA ) == 0u );

        // Removing a listener keeps the others, including the entry that is moved into its place.
        bodyA._hasListener = true;
        bodyC._hasListener = true;
        SyncBroadphaseNode( broadphase, bodyA );
        SyncBroadphaseNode( broadphase, bodyC );
        broadphase.unregister( bodyA._guid );
        CHECK( broadphase.hasListeners() );
        REQUIRE( queryHits( bodyB ) == 1u );
        CHECK( hits[0] == &bodyC );

        broadphase.unregister( bodyC._guid );
        CHECK_FALSE( broadphase.hasListeners() );

        bodyB._hasListener = true;
        SyncBroadphaseNode( broadphase, bodyB );
        CHECK( broadphase.hasListeners() );
        broadphase.clear();
        CHECK_FALSE( broadphase.hasListeners() );
    }

    TEST_CASE( "Collision broadphase supports concurrent read queries across worker threads", "[scene_graph][collision][threading]" )
    {
        SceneGraphCollisionBroadphase<BroadphaseTestBounds> broadphase;
        constexpr size_t bodyCount = 32u;
        vector<BroadphaseTestBounds> bodies;
        bodies.reserve( bodyCount );
        for ( size_t i = 0u; i < bodyCount; ++i )
        {
            const F32 offset = to_F32( i ) * 0.5f;
            bodies.emplace_back( to_I64( i + 1u ), float3{ offset, 0.f, 0.f }, float3{ offset + 1.f, 1.f, 1.f }, true, true, false );
            SyncBroadphaseNode( broadphase, bodies.back() );
        }

        std::atomic_bool mismatch{ false };
        std::array<std::thread, 4u> workers;
        for ( size_t t = 0u; t < workers.size(); ++t )
        {
            workers[t] = std::thread( [&, t]
            {
                BroadphaseHits hits;
                for ( U32 iter = 0u; iter < 200u; ++iter )
                {
                    const BroadphaseTestBounds& body = bodies[(t + iter) % bodyCount];
                    hits.clear();
                    const U32 visited = QueryBroadphase( broadphase, body, hits );
                    if ( visited != to_U32( bodyCount - 1u ) || hits.empty() )
                    {
                        mismatch.store( true, std::memory_order_relaxed );
                    }
                }
            } );
        }
        for ( std::thread& worker : workers )
        {
            worker.join();
        }
        CHECK_FALSE( mismatch.load() );
    }

    TEST_CASE( "Node save locations keep existing file names and qualify generated hierarchies", "[scene_graph][serialisation]" )
    {
        const NodeSaveLocation root = NodeSaveLocation::Root( "ROOT" );

        SECTION( "Nodes outside generated hierarchies keep the parent and node name" )
        {
            const NodeSaveLocation box = root.child( "Box 2", false, 0u );
            CHECK( box.fileName() == Util::MakeFileNameSafe( "ROOT_Box 2" ) );
            CHECK( box.child( "Light", false, 0u ).fileName() == Util::MakeFileNameSafe( "Box 2_Light" ) );
        }

        const NodeSaveLocation robot1 = root.child( "Robot1", false, 0u );
        const NodeSaveLocation robot2 = root.child( "Robot2", false, 0u );

        SECTION( "Generated nodes of two model instances get different files" )
        {
            const NodeSaveLocation arm1 = robot1.child( "Arm", true, 0u ).child( "Hand", true, 0u );
            const NodeSaveLocation arm2 = robot2.child( "Arm", true, 0u ).child( "Hand", true, 0u );
            CHECK( arm1.fileName() != arm2.fileName() );
            CHECK( arm1.fileName().starts_with( "Arm_Hand_" ) );
            CHECK( arm1.fileName() == robot1.child( "Arm", true, 0u ).child( "Hand", true, 0u ).fileName() );
        }

        SECTION( "Repeated generated names and hand-added namesakes get different files" )
        {
            const NodeSaveLocation first = robot1.child( "spine", true, 0u );
            const NodeSaveLocation second = robot1.child( "spine", true, 1u );
            const NodeSaveLocation handAdded = robot1.child( "spine", false, 0u );
            CHECK( first.fileName() != second.fileName() );
            CHECK( first.fileName() != handAdded.fileName() );
            CHECK( handAdded.fileName() == Util::MakeFileNameSafe( "Robot1_spine" ) );
        }

        SECTION( "Nodes added by hand under a generated node are qualified too" )
        {
            const NodeSaveLocation light1 = robot1.child( "Arm", true, 0u ).child( "Torch", false, 0u );
            const NodeSaveLocation light2 = robot2.child( "Arm", true, 0u ).child( "Torch", false, 0u );
            CHECK( light1.fileName() != light2.fileName() );
            CHECK( light1.fileName().starts_with( "Arm_Torch_" ) );
        }
    }

    namespace
    {
        /// Records which nodes the graph reports as destroyed
        class DestroyRecordingScene final : public Scene
        {
          public:
            DestroyRecordingScene( PlatformContext& context, Project& project )
                : Scene( context, project, SceneEntry{ ._name = "DestroyRecordingScene" } )
            {
                // The graph only handles frame events for a loaded scene
                setState( ResourceState::RES_LOADED );
            }

            vector<string> _destroyed;
            vector<string> _destroyedWithoutComponents;

          private:
            void onNodeDestroyInternal( SceneGraphNode& node ) override
            {
                _destroyed.emplace_back( node.name().c_str() );
                // Unlike transforms and bounds, the node keeps no pointer of its own to this component
                if ( node.get<NavigationComponent>() == nullptr )
                {
                    _destroyedWithoutComponents.emplace_back( node.name().c_str() );
                }
                // Game code can still change the node here
                node.SendEvent( ECS::CustomEvent{ ._type = ECS::CustomEvent::Type::EntityFlagChanged } );
            }
        };
    }

    namespace
    {
        /// Runs body( context, projectManager ) with everything a scene without content needs
        template <typename Body>
        void WithEngine( Body&& body )
        {
            platformInitRunListener::PlatformInit();
            const platformInitRunListener::LocalizationScope localization{};
            Application app;
            Kernel kernel{ EngineCommandLine{}, app };
            PlatformContext& context = kernel.platformContext();
            SCOPE_EXIT
            {
                Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
                context.terminate();
            };
            context.config().rendering.decals.enabled = false;
            context.networking()._client = std::make_unique<Networking::Client>();

            TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
            REQUIRE( loader.init( 1u ) );
            SCOPE_EXIT
            {
                loader.shutdown();
            };
            ResourceCache::Init( RenderAPI::None, context );
            SCOPE_EXIT
            {
                ResourceCache::Stop();
            };

            std::atomic_uint loadTasks{ 0u };
            Attorney::GFXDeviceTestAccess::CreateImShaders( context.gfx(), loadTasks );
            WAIT_FOR_CONDITION( loadTasks.load() == 0u );
            SCOPE_EXIT
            {
                Attorney::GFXDeviceTestAccess::DestroyImShaders( context.gfx() );
                ResourceCache::OnFrameStart();
            };

            body( context, *kernel.projectManager() );
        }

        class TestWater final : public SceneNode
        {
          public:
            explicit TestWater( const ResourceDescriptorBase& descriptor )
                : SceneNode( descriptor, SceneNodeType::TYPE_WATER, to_base( ComponentType::TRANSFORM ) )
            {
                setState( ResourceState::RES_LOADED );
            }

            [[nodiscard]] U8 dirtyFlushMask() const noexcept override { return to_base( DirtyFlushType::REBUILD_WATER_BODIES ); }
            [[nodiscard]] bool extractWaterBodyData( const SceneGraphNode*, WaterBodyData& dataOut ) const override
            {
                dataOut = _data;
                return true;
            }

            WaterBodyData _data{};
        };

        class TestVegetation final : public SceneNode
        {
          public:
            explicit TestVegetation( const ResourceDescriptorBase& descriptor )
                : SceneNode( descriptor, SceneNodeType::TYPE_VEGETATION, to_base( ComponentType::TRANSFORM ) )
            {
                setState( ResourceState::RES_LOADED );
            }

            void flushSceneData( SceneGraphNode*, SceneState& sceneState ) override
            {
                ++_flushes;
                _water = sceneState.waterBodies();
            }

            std::array<WaterBodyData, GLOBAL_WATER_BODIES_COUNT> _water{};
            U32 _flushes = 0u;
        };

        class TestTypedNode final : public SceneNode
        {
          public:
            TestTypedNode( const ResourceDescriptorBase& descriptor, const SceneNodeType type )
                : SceneNode( descriptor, type, to_base( ComponentType::TRANSFORM ) )
            {
                setState( ResourceState::RES_LOADED );
            }
        };
    }

    TEST_CASE( "A scene hears of each destroyed node once, while the node still has its components", "[scene_graph][ecs]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            Project project{ manager, ProjectID{ ._name = "SceneNodeEventTest" } };
            DestroyRecordingScene scene{ context, project };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                if ( graph.getRoot() != nullptr )
                {
                    graph.unload();
                }
            };

            const auto addNode = []( SceneGraphNode& parent, const char* name )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::NAVIGATION );
                return parent.addChildNode( descriptor );
            };
            SceneGraphNode* unit = addNode( *graph.getRoot(), "Unit" );
            const SceneGraphNode* weapon = addNode( *unit, "Weapon" );
            const SceneGraphNode* bystander = addNode( *graph.getRoot(), "Bystander" );
            const I64 unitGUID   = unit->getGUID();
            const I64 weaponGUID = weapon->getGUID();

            Camera* follower = Camera::CreateCamera( "destroyed_target_test", Camera::Mode::ORBIT );
            SCOPE_EXIT
            {
                DIVIDE_EXPECTED_CALL( Camera::DestroyCamera( follower ) );
            };
            const auto isFollowing = [follower]()
            {
                auto settled = follower->updateLookAt();
                DIVIDE_UNUSED( settled );
                Camera::Update( 16'667u );
                return follower->updateLookAt();
            };
            follower->setTarget( unit->get<TransformComponent>() );
            CHECK( isFollowing() );

            REQUIRE( graph.removeNode( unit ) );
            CHECK( scene._destroyed.empty() );
            REQUIRE( Attorney::SceneGraphTestAccess::FrameEnded( graph ) );
            CHECK_FALSE( isFollowing() );

            CHECK( scene._destroyed == vector<string>{ "Unit", "Weapon" } );
            CHECK( scene._destroyedWithoutComponents.empty() );
            CHECK( graph.findNodeByGUID( unitGUID ) == nullptr );
            CHECK( graph.findNodeByGUID( weaponGUID ) == nullptr );

            // The scene sent both nodes an event while they were being destroyed. Only pointers are compared, the nodes are gone.
            const vector<const SceneGraphNode*> queued = Attorney::SceneGraphTestAccess::NodesWithEvents( graph );
            CHECK( std::ranges::count( queued, unit ) == 0 );
            CHECK( std::ranges::count( queued, weapon ) == 0 );
            CHECK( std::ranges::count( queued, bystander ) == 1 );

            // Unloading reports the nodes that are left, but not the root
            graph.unload();
            CHECK( scene._destroyed == vector<string>{ "Unit", "Weapon", "Bystander" } );
            CHECK( scene._destroyedWithoutComponents.empty() );
        } );
    }

    TEST_CASE( "Vegetation is updated once when moved water has come to rest", "[scene_graph][vegetation][water]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            using SceneAccess = Attorney::SceneTestAccess;

            Project project{ manager, ProjectID{ ._name = "MovedWaterTest" } };
            TestWater water{ ResourceDescriptor<TransformNode>{ "Water" } };
            TestVegetation vegetation{ ResourceDescriptor<TransformNode>{ "Vegetation" } };
            DestroyRecordingScene scene{ context, project };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };
            const auto addNode = [&graph]( SceneNode& node, const char* name )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = { ._handle  = { ._generation = 0u, ._index = 0u },
                                              ._nodePtr = &node,
                                              ._type    = node.type(),
                                              ._deleter = [](){} };
                descriptor._componentMask = to_base( ComponentType::TRANSFORM );
                return graph.getRoot()->addChildNode( descriptor );
            };
            const auto tick = [&scene]( const U32 count )
            {
                for ( U32 i = 0u; i < count; ++i )
                {
                    SceneAccess::FlushDirtyData( scene );
                }
            };

            water._data._extents = { 1.f, 1.f, 1.f, 0.f };
            SceneGraphNode* waterNode = addNode( water, "Water" );
            DIVIDE_UNUSED( addNode( vegetation, "Vegetation" ) );
            tick( TICKS_PER_SECOND );
            CHECK( vegetation._flushes == 1u );

            for ( U32 i = 0u; i < TICKS_PER_SECOND; ++i )
            {
                water._data._positionW.x += 1.f;
                scene.markWaterBodiesDirty();
                tick( 2u );
            }
            CHECK( vegetation._flushes == 1u );

            tick( TICKS_PER_SECOND );
            CHECK( vegetation._flushes == 2u );
            CHECK( std::ranges::count( vegetation._water, water._data ) == 1 );

            REQUIRE( graph.removeNode( waterNode ) );
            REQUIRE( Attorney::SceneGraphTestAccess::FrameEnded( graph ) );
            tick( TICKS_PER_SECOND );
            CHECK( vegetation._flushes == 3u );
            CHECK( std::ranges::count( vegetation._water, WaterBodyData{} ) == GLOBAL_WATER_BODIES_COUNT );
        } );
    }

    TEST_CASE( "The editor keeps names, saved files and static nodes consistent", "[scene_graph][serialisation][editor]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            Project project{ manager, ProjectID{ ._name = "EditorNodeTest" } };
            Scene scene{ context, project, SceneEntry{ ._name = "EditorNodeTest" } };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };

            const auto addNode = []( SceneGraphNode& parent, const char* name,
                                     const NodeUsageContext usage = NodeUsageContext::NODE_STATIC,
                                     const bool serialize = true,
                                     const bool generated = false )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM );
                descriptor._usageContext  = usage;
                descriptor._serialize     = serialize;
                descriptor._generated     = generated;
                return parent.addChildNode( descriptor );
            };
            SceneGraphNode& root = *graph.getRoot();

            SECTION( "A new node shares neither its name nor its saved file" )
            {
                const SceneGraphNode* parent = addNode( root, "A" );
                SceneGraphNode* otherParent = addNode( root, "A_B" );
                addNode( *otherParent, "C" );

                CHECK( NodeCreator::IsNameTaken( graph, root, "c" ) );
                CHECK( NodeCreator::IsNameTaken( graph, *parent, "B_C" ) );
                CHECK( NodeCreator::IsNameTaken( graph, *parent, "b_c" ) );
                addNode( root, "\xC3\x89toile" );
                CHECK( NodeCreator::IsNameTaken( graph, root, "\xC3\xA9TOILE" ) );
                CHECK_FALSE( NodeCreator::IsNameTaken( graph, *parent, "B_C 2" ) );
                CHECK_FALSE( NodeCreator::IsNameTaken( graph, *otherParent, "B_C" ) );

                addNode( root, "\xC3\x89" ); // E with an acute accent
                CHECK( NodeCreator::IsNameTaken( graph, root, "\xC3\xA9" ) );
                addNode( *otherParent, "\xC3\x89tage" );
                CHECK( NodeCreator::IsNameTaken( graph, *parent, "b_\xC3\xA9tage" ) );
            }

            SECTION( "Only nodes whose file was taken in the meantime come back under a new name" )
            {
                SceneGraphNode* otherParent = addNode( root, "A_B" );
                addNode( *otherParent, "C" );
                addNode( *addNode( *otherParent, "Mesh 2" ), "mesh 2_0" );
                addNode( root, "Free" );
                addNode( root, "\xC3\x89" ); // E with an acute accent

                const auto makeNode = []( const char* name, const char* type, vector<XML::SceneNode> children = {} )
                {
                    XML::SceneNode node;
                    node.name     = name;
                    node.typeHash = _ID( type );
                    node.children = MOV( children );
                    return node;
                };
                NodeNames names{ graph };

                XML::SceneNode parent = makeNode( "A", "TRANSFORM", { makeNode( "B_C", "TRANSFORM" ), makeNode( "Free", "TRANSFORM" ) } );
                names.take( parent, root.saveLocation() );
                CHECK( parent.name == "A" );
                CHECK( parent.children[0].name == "B_C 2" );
                CHECK( parent.children[1].name == "Free" );

                // Its own file is free, but not that of its part
                XML::SceneNode model = makeNode( "Mesh 2", "MESH", { makeNode( "Mesh 2_0", "SUBMESH" ) } );
                names.take( model, root.saveLocation() );
                CHECK( model.name == "Mesh 3" );
                CHECK( model.children[0].name == "Mesh 3_0" );

                XML::SceneNode sameAgain = makeNode( "A", "TRANSFORM" );
                names.take( sameAgain, root.saveLocation() );
                CHECK( sameAgain.name == "A 2" );

                XML::SceneNode accented = makeNode( "\xC3\xA9", "TRANSFORM" );
                names.take( accented, root.saveLocation() );
                CHECK( accented.name == "\xC3\xA9 2" );
            }

            const auto move = [&graph]( SceneGraphNode& node, SceneGraphNode& parent )
            {
                node.setParent( &parent );
                REQUIRE( node.parent() == &parent );
                NodeCreator::SeparateSavedFiles( graph, node );
            };

            SECTION( "A node that moves to where another node has its file gets a new name" )
            {
                const auto [childName, movedName, newName] = GENERATE( table<const char*, const char*, const char*>( {
                    { "C", "B_C", "B_C 2" },
                    { "C", "b_c", "b_c 2" },
                    { "\xC3\x89", "B_\xC3\xA9", "B_\xC3\xA9 2" }, // E with an acute accent
                    { "D", "B_C", "B_C" }
                } ) );
                CAPTURE( childName, movedName );
                SceneGraphNode* parent = addNode( root, "A" );
                SceneGraphNode* otherParent = addNode( root, "A_B" );
                const SceneGraphNode* child = addNode( *otherParent, childName );
                SceneGraphNode* moved = addNode( root, movedName );
                const SceneGraphNode* below = addNode( *moved, "Below" );

                move( *moved, *parent );
                CHECK( moved->name() == newName );
                CHECK( graph.findNode( Str<128>( newName ) ) == moved );
                CHECK( child->name() == childName );
                CHECK( below->name() == "Below" );
            }

            SECTION( "A node that moves next to one with the same name gets a new name" )
            {
                const string name = GENERATE( string{ "Lamp" }, string( 63u, 'x' ) );
                SceneGraphNode* parent = addNode( root, "A" );
                const SceneGraphNode* sibling = addNode( *parent, name.c_str() );
                SceneGraphNode* moved = addNode( root, name.c_str() );
                SceneGraphNode* secondMoved = addNode( root, name.c_str() );

                move( *moved, *parent );
                move( *secondMoved, *parent );
                CHECK( sibling->name() == name.c_str() );
                CHECK( moved->saveFileName() != sibling->saveFileName() );
                CHECK( secondMoved->saveFileName() != sibling->saveFileName() );
                CHECK( secondMoved->saveFileName() != moved->saveFileName() );
            }

            SECTION( "Nodes that aren't saved don't cause a new name" )
            {
                SceneGraphNode* parent = addNode( root, "A" );
                addNode( *parent, "Lamp", NodeUsageContext::NODE_STATIC, false );
                SceneGraphNode* lamp = addNode( root, "Lamp" );
                move( *lamp, *parent );
                CHECK( lamp->name() == "Lamp" );

                addNode( *parent, "Torch" );
                SceneGraphNode* torch = addNode( root, "Torch", NodeUsageContext::NODE_STATIC, false );
                move( *torch, *parent );
                CHECK( torch->name() == "Torch" );
            }

            SECTION( "The new name is free in the whole scene" )
            {
                SceneGraphNode* parent = addNode( root, "A" );
                addNode( *parent, "Lamp" );
                SceneGraphNode* otherParent = addNode( root, "B" );
                addNode( *otherParent, "Lamp 2" );
                SceneGraphNode* lamp = addNode( root, "Lamp" );
                move( *lamp, *parent );
                CHECK( lamp->name() == "Lamp 3" );
            }

            SECTION( "A renamed node gets the name, or the next free one" )
            {
                const auto [name, newName] = GENERATE( table<const char*, const char*>( {
                    { "Torch", "Torch" },
                    { "lamp", "lamp" },     // Only the case differs from its own name
                    { "Lamp", "Lamp" },
                    { "Box 2", "Box 3" },   // Another node has it
                    { "B_C", "B_C 2" }      // Another node has the file
                } ) );
                CAPTURE( name );
                SceneGraphNode* parent = addNode( root, "A" );
                SceneGraphNode* lamp = addNode( *parent, "Lamp" );
                const SceneGraphNode* child = addNode( *lamp, "Child" );
                SceneGraphNode* otherParent = addNode( root, "A_B" );
                addNode( *otherParent, "C" );
                addNode( *otherParent, "box 2" );

                NodeCreator::Rename( graph, *lamp, name );
                CHECK( lamp->name() == newName );
                CHECK( graph.findNode( Str<128>( newName ) ) == lamp );
                CHECK( child->name() == "Child" );
            }

            SECTION( "A name that is too long is cut" )
            {
                SceneGraphNode* lamp = addNode( root, "Lamp" );
                NodeCreator::Rename( graph, *lamp, string( 100u, 'x' ) );
                CHECK( lamp->name().size() < Str<64>::kMaxSize );
                CHECK( lamp->name().find( 'x' ) == 0u );
            }

            SECTION( "Nodes below a renamed one don't take the file of another node" )
            {
                SceneGraphNode* lamp = addNode( root, "Lamp" );
                const SceneGraphNode* child = addNode( *lamp, "B_C" );
                SceneGraphNode* otherParent = addNode( root, "A_B" );
                const SceneGraphNode* otherChild = addNode( *otherParent, "C" );

                const vector<NodeCreator::NodeState> states = NodeCreator::CaptureStates( *lamp );
                NodeCreator::Rename( graph, *lamp, "A" );
                CHECK( lamp->name() == "A" );
                CHECK( child->name() == "B_C 2" );
                CHECK( otherChild->name() == "C" );

                // Another node can have the old file by now
                const bool taken = GENERATE( false, true );
                CAPTURE( taken );
                if ( taken )
                {
                    addNode( root, "Lamp" );
                }
                NodeCreator::RestoreStates( graph, states );
                NodeCreator::SeparateSavedFiles( graph, *lamp );
                CHECK( lamp->name() == ( taken ? "Lamp 2" : "Lamp" ) );
                CHECK( child->name() == "B_C" );
            }

            SECTION( "A node that was moved out of a renamed one keeps its name on Undo" )
            {
                SceneGraphNode* lamp = addNode( root, "Lamp" );
                SceneGraphNode* child = addNode( *lamp, "B_C" );
                SceneGraphNode* parent = addNode( root, "A" );
                SceneGraphNode* otherParent = addNode( root, "A_B" );
                addNode( *otherParent, "C" );

                const vector<NodeCreator::NodeState> states = NodeCreator::CaptureStates( *lamp );
                NodeCreator::Rename( graph, *lamp, "Torch" );
                move( *child, *parent );
                REQUIRE( child->name() == "B_C 2" );
                NodeCreator::RestoreStates( graph, states );
                NodeCreator::SeparateSavedFiles( graph, *lamp );
                CHECK( lamp->name() == "Lamp" );
                CHECK( child->name() == "B_C 2" );
            }

            SECTION( "The parts of a renamed model don't take the name of another node" )
            {
                SceneGraphNode* car = addNode( root, "Car" );
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = "Car_0";
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<SubMesh>{ "Car_0" } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM );
                const SceneGraphNode* part = car->addChildNode( descriptor );
                addNode( root, "Truck_0" );

                NodeCreator::Rename( graph, *car, "car" );
                CHECK( car->name() == "car" );
                CHECK( part->name() == "car_0" );
                NodeCreator::Rename( graph, *car, "Truck" );
                CHECK( car->name() == "Truck 2" );
                CHECK( part->name() == "Truck 2_0" );
            }

            SECTION( "A node added below a part of a renamed model doesn't take the file of a later part" )
            {
                const auto addPart = []( SceneGraphNode& model, const char* name )
                {
                    SceneGraphNodeDescriptor descriptor{};
                    descriptor._name          = name;
                    descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<SubMesh>{ name } ) );
                    descriptor._componentMask = to_base( ComponentType::TRANSFORM );
                    return model.addChildNode( descriptor );
                };
                SceneGraphNode* parent = addNode( root, "A" );
                addNode( *parent, "Car" );
                SceneGraphNode* car = addNode( root, "Car" );
                SceneGraphNode* firstPart = addPart( *car, "Car_0" );
                const SceneGraphNode* secondPart = addPart( *car, "Car_1" );
                SceneGraphNode* group = addNode( *firstPart, "Car__2" );
                const SceneGraphNode* added = addNode( *group, "Car__2_1" );

                const vector<NodeCreator::NodeState> states = NodeCreator::CaptureStates( *car );
                const bool byMove = GENERATE( true, false );
                CAPTURE( byMove );
                if ( byMove )
                {
                    move( *car, *parent );
                }
                else
                {
                    NodeCreator::Rename( graph, *car, "Car" );
                }
                CHECK( car->name() == "Car 2" );
                CHECK( firstPart->name() == "Car 2_0" );
                CHECK( secondPart->name() == "Car 2_1" );
                CHECK( added->saveFileName() != secondPart->saveFileName() );

                if ( !byMove )
                {
                    NodeCreator::RestoreStates( graph, states );
                    NodeCreator::SeparateSavedFiles( graph, *car );
                    CHECK( car->name() == "Car" );
                    CHECK( firstPart->name() == "Car_0" );
                    CHECK( added->name() == "Car__2_1" );
                }
            }

            SECTION( "Nodes below one that leaves a model don't share a file either" )
            {
                SceneGraphNode* robot = addNode( root, "Robot" );
                SceneGraphNode* arm = addNode( *robot, "Arm", NodeUsageContext::NODE_STATIC, true, true );
                SceneGraphNode* top = addNode( *arm, "Top" );
                SceneGraphNode* hand = addNode( *top, "A" );
                const SceneGraphNode* thumb = addNode( *hand, "B_C" );
                SceneGraphNode* finger = addNode( *hand, "A_B" );
                const SceneGraphNode* nail = addNode( *finger, "C" );
                SceneGraphNode* otherHand = addNode( root, "A" );
                const SceneGraphNode* otherThumb = addNode( *otherHand, "B_C" );

                move( *top, root );
                CHECK( top->name() == "Top" );
                CHECK( otherThumb->name() == "B_C" );
                std::set<string> files;
                const std::array<const SceneGraphNode*, 7u> nodes{
                    top, hand, thumb, finger, nail, otherHand, otherThumb
                };
                for ( const SceneGraphNode* node : nodes )
                {
                    CAPTURE( node->name().c_str() );
                    CHECK( files.insert( node->saveFileName() ).second );
                }
            }

            SECTION( "Every node of a copy gets a free name, and the parts of a model go with it" )
            {
                addNode( *addNode( root, "Unrelated" ), "mesh 2_0" );
                NodeNames names{ graph };

                XML::SceneNode model;
                model.name     = "Mesh";
                model.typeHash = _ID( "MESH" );
                for ( const auto& [name, type] : { std::pair{ "Mesh_0", _ID( "SUBMESH" ) }, std::pair{ "Lamp 7", _ID( "TRANSFORM" ) } } )
                {
                    XML::SceneNode& child = model.children.emplace_back();
                    child.name     = name;
                    child.typeHash = type;
                }
                names.takeForCopy( model, root.saveLocation() );
                CHECK( model.name == "Mesh 3" );
                CHECK( model.children[0].name == "Mesh 3_0" );
                CHECK( model.children[1].name == "Lamp 8" );
            }

            SECTION( "A node under one that moves can't be made static" )
            {
                SceneGraphNode* moving = addNode( root, "Moving", NodeUsageContext::NODE_DYNAMIC );
                SceneGraphNode* child = addNode( *moving, "Child", NodeUsageContext::NODE_DYNAMIC );

                SetUsageUnderParent( *child, NodeUsageContext::NODE_STATIC );
                CHECK( child->usageContext() == NodeUsageContext::NODE_DYNAMIC );

                SetUsageUnderParent( *moving, NodeUsageContext::NODE_STATIC );
                SetUsageUnderParent( *child, NodeUsageContext::NODE_STATIC );
                CHECK( moving->usageContext() == NodeUsageContext::NODE_STATIC );
                CHECK( child->usageContext() == NodeUsageContext::NODE_STATIC );

                SetUsageUnderParent( *child, NodeUsageContext::NODE_DYNAMIC );
                CHECK( child->usageContext() == NodeUsageContext::NODE_DYNAMIC );
            }
        } );
    }

    TEST_CASE( "Nodes that were taken out of a scene come back with everything below them", "[scene_graph][serialisation][editor]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            Project project{ manager, ProjectID{ ._name = "CapturedNodeTest" } };
            TestTypedNode skyNode{ ResourceDescriptor<TransformNode>{ "Sky" }, SceneNodeType::TYPE_SKY };
            TestTypedNode geometryNode{ ResourceDescriptor<TransformNode>{ "Geometry" }, SceneNodeType::TYPE_SPHERE_3D };
            TestTypedNode terrainNode{ ResourceDescriptor<TransformNode>{ "Terrain" }, SceneNodeType::TYPE_TERRAIN };
            TestTypedNode vegetationNode{ ResourceDescriptor<TransformNode>{ "Vegetation" }, SceneNodeType::TYPE_TRANSFORM };
            TestTypedNode chunkNode{ ResourceDescriptor<TransformNode>{ "Chunk" }, SceneNodeType::TYPE_VEGETATION };
            TestTypedNode playerNode{ ResourceDescriptor<TransformNode>{ "Player" }, SceneNodeType::TYPE_TRANSFORM };
            DestroyRecordingScene scene{ context, project };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };

            const auto addNode = []( SceneGraphNode& parent, const char* name, const F32 height, const bool saved = true )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM );
                descriptor._serialize     = saved;
                SceneGraphNode* node = parent.addChildNode( descriptor );
                node->get<TransformComponent>()->setPosition( float3{ 0.f, height, 0.f } );
                return node;
            };
            const auto list = []( const auto& self, const SceneGraphNode& node ) -> string
            {
                const F32 height = Attorney::TransformComponentTestAccess::PendingLocalValues( *node.get<TransformComponent>() )._translation.y;
                string ret = Util::StringFormat( "{}:{}", node.name(), to_I32( height ) );
                const SceneGraphNode::ChildContainer& children = node.getChildren();
                for ( U32 i = 0u; i < children._count; ++i )
                {
                    ret += ( i == 0u ? "(" : " " ) + self( self, *children._data[i] );
                }
                return children._count > 0u ? ret + ")" : ret;
            };

            SceneGraphNode& root = *graph.getRoot();
            SceneGraphNode* street = addNode( root, "Street", 1.f );
            addNode( *street, "Lamp", 2.f );
            SceneGraphNode* lamp = addNode( *street, "Lamp", 3.f );
            addNode( *lamp, "Bulb", 4.f );
            addNode( *lamp, "Moth", 5.f, false );
            addNode( *street, "Bench", 6.f );
            REQUIRE( list( list, *street ) == "Street:1(Lamp:2 Lamp:3(Bulb:4 Moth:5) Bench:6)" );
            const auto lostNames = []( const SceneGraphNode& node )
            {
                string ret;
                for ( const SceneGraphNode* lostNode : NodeCreator::FindLostNodes( node ) )
                {
                    ret += lostNode->name().c_str();
                    ret += ' ';
                }
                return ret;
            };
            CHECK( lostNames( *street ) == "Moth " );

            const I64 streetGUID = street->getGUID();
            const I64 lampGUID   = lamp->getGUID();
            const XML::SceneNode captured = SceneGraph::CaptureNode( *street );
            CHECK( captured.snapshot->_nodeGUID == streetGUID );
            REQUIRE( captured.children.size() == 3u );
            CHECK( captured.children[1].snapshot->_nodeGUID == lampGUID );

            REQUIRE( graph.removeNode( streetGUID, true ) );
            REQUIRE( Attorney::SceneGraphTestAccess::FrameEnded( graph ) );
            REQUIRE( graph.findNodeByGUID( streetGUID ) == nullptr );

            // The same copy can be used again
            for ( U64 loadPath = 1u; loadPath <= 2u; ++loadPath )
            {
                const SceneGraphNode* restored = scene.addCapturedNode( captured, root, loadPath );
                REQUIRE( restored != nullptr );
                CHECK( restored->parent() == &root );
                CHECK( list( list, *restored ) == "Street:1(Lamp:2 Lamp:3(Bulb:4) Bench:6)" );
                CHECK( lostNames( *restored ).empty() );
            }

            // A sky and a terrain add their own parts again. Nothing brings back a player, or parts that were moved to another node
            const auto addTyped = []( SceneGraphNode& parent, SceneNode& node, const char* name, const bool saved, const ComponentType component )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name           = name;
                descriptor._nodeHandle     = { ._handle  = { ._generation = 0u, ._index = 0u },
                                               ._nodePtr = &node,
                                               ._type    = node.type(),
                                               ._deleter = [](){} };
                descriptor._componentMask  = to_base( ComponentType::TRANSFORM ) | to_base( component );
                descriptor._serialize      = saved;
                descriptor._persistOnReset = true;
                return parent.addChildNode( descriptor );
            };
            SceneGraphNode* sky      = addTyped( root, skyNode, "Sky", true, ComponentType::TRANSFORM );
            SceneGraphNode* terrain  = addTyped( root, terrainNode, "Terrain", true, ComponentType::TRANSFORM );
            SceneGraphNode* geometry = addTyped( *sky, geometryNode, "Geometry", false, ComponentType::TRANSFORM );
            SceneGraphNode* plants   = addTyped( *terrain, vegetationNode, "Vegetation", false, ComponentType::TRANSFORM );
            SceneGraphNode* chunk    = addTyped( *plants, chunkNode, "Chunk", false, ComponentType::TRANSFORM );
            CHECK( lostNames( *sky ).empty() );
            CHECK( lostNames( *terrain ).empty() );
            CHECK( lostNames( *geometry ) == "Geometry " );

            SceneGraphNode* player = addTyped( *terrain, playerNode, "Player", false, ComponentType::UNIT );
            CHECK( lostNames( *terrain ) == "Player " );
            player->setParent( sky );
            CHECK( lostNames( *terrain ).empty() );
            chunk->setParent( geometry );
            CHECK( lostNames( *sky ) == "Chunk Player " );
            chunk->setParent( plants );
            addNode( *geometry, "Nest", 2.f );
            CHECK( lostNames( *sky ) == "Nest Player " );
            geometry->setParent( terrain );
            CHECK( lostNames( *sky ) == "Player " );
            CHECK( lostNames( *terrain ) == "Geometry Nest " );
        } );
    }

    TEST_CASE( "A node that gets a new resource keeps its place, children and components", "[scene_graph][ecs]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            Project project{ manager, ProjectID{ ._name = "ReplaceNodeTest" } };
            DestroyRecordingScene scene{ context, project };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };

            U32 released = 0u;
            const auto makeNode = [&released]( const char* name )
            {
                SceneNodeHandle handle = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
                handle._deleter = [&released, release = handle._deleter]()
                {
                    ++released;
                    release();
                };
                return handle;
            };
            const auto addNode = [&makeNode]( SceneGraphNode& parent, const char* name )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = makeNode( name );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS );
                return parent.addChildNode( descriptor );
            };
            SceneGraphNode*           ground    = addNode( *graph.getRoot(), "Ground" );
            const SceneGraphNode*     tree      = addNode( *ground, "Tree" );
            const TransformComponent* transform = ground->get<TransformComponent>();

            const SceneNodeHandle replacement = makeNode( "New" );
            ground->replaceNode( replacement );
            CHECK( released == 1u );
            CHECK( &ground->getNode() == replacement._nodePtr );
            CHECK( ground->parent() == graph.getRoot() );
            CHECK( ground->getChildren()._count == 1u );
            CHECK( tree->parent() == ground );
            CHECK( ground->get<TransformComponent>() == transform );

            REQUIRE( Attorney::SceneGraphTestAccess::FrameEnded( graph ) );
            CHECK( scene._destroyed.empty() );
            CHECK( graph.findNodeByGUID( ground->getGUID() ) == ground );
        } );
    }

    TEST_CASE( "An attached decal hides with its owner and keeps its age and placement", "[scene_graph][decals]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            Project project{ manager, ProjectID{ ._name = "AttachedDecalTest" } };
            DestroyRecordingScene scene{ context, project };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };
            const auto store = std::make_unique<Decals::DecalStore>();
            const auto queue = std::make_unique<Decals::SpawnQueue>();
            REQUIRE( store->addDefinition( {} ) == 0u );
            const auto step = [&]( const U32 gameTimeMS )
            {
                store->expireTransients( gameTimeMS );
                queue->apply( *store, gameTimeMS, [&graph]( const I64 owner, Decals::Placement& worldInOut )
                {
                    return Decals::ResolveAttachment( graph, owner, worldInOut );
                } );
            };

            SceneGraphNodeDescriptor descriptor{};
            descriptor._name          = "Owner";
            descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ "Owner" } ) );
            descriptor._componentMask = to_base( ComponentType::TRANSFORM );
            SceneGraphNode* owner = graph.getRoot()->addChildNode( descriptor );

            constexpr U32 SLOT = Decals::DecalStore::AUTHORED_SLOT_COUNT;
            Decals::Placement local{};
            local._position   = WORLD_X_AXIS;
            local._opacity    = 0.5f;
            local._lifetimeMS = 100.f;
            REQUIRE( queue->push( 0u, local, owner->getGUID() ) );
            step( 10u );
            REQUIRE( store->isLive( SLOT ) );
            CHECK( store->placement( SLOT )._opacity == 0.5f );

            owner->clearFlag( SceneGraphNode::Flags::ACTIVE );
            step( 20u );
            REQUIRE( store->isLive( SLOT ) );
            CHECK( store->placement( SLOT )._opacity == 0.f );

            TransformComponent* transform = owner->get<TransformComponent>();
            transform->setScale( VECTOR3_ZERO );
            graph.GetECSManager().resolveTransformsNow();
            REQUIRE( transform->getWorldScale() == VECTOR3_ZERO );
            step( 25u );
            REQUIRE( store->isLive( SLOT ) );

            transform->setScale( VECTOR3_UNIT );
            graph.GetECSManager().resolveTransformsNow();
            owner->setFlag( SceneGraphNode::Flags::ACTIVE );
            step( 30u );
            REQUIRE( store->isLive( SLOT ) );
            CHECK( store->placement( SLOT )._opacity == 0.5f );
            CHECK( store->placement( SLOT )._position == WORLD_X_AXIS );
            CHECK( store->placement( SLOT )._spawnTimeMS == 10u );

            SECTION( "It expires on time while its owner is off" )
            {
                owner->clearFlag( SceneGraphNode::Flags::ACTIVE );
                step( 110u );
                CHECK( store->transientCount() == 0u );
            }

            SECTION( "It goes when its owner is removed" )
            {
                REQUIRE( graph.removeNode( owner ) );
                REQUIRE( Attorney::SceneGraphTestAccess::FrameEnded( graph ) );
                step( 40u );
                CHECK( store->transientCount() == 0u );
            }
        } );
    }

    TEST_CASE( "A simulation reset restores only the nodes the scene still owns", "[scene_graph][simulation_reset]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            using GraphAccess = Attorney::SceneGraphTestAccess;
            using SceneAccess = Attorney::SceneTestAccess;

            Project project{ manager, ProjectID{ ._name = "SimulationResetTest" } };
            TestWater water{ ResourceDescriptor<TransformNode>{ "Water" } };
            DestroyRecordingScene scene{ context, project };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };

            const auto addWater = [&graph, &water]( const char* name )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = { ._handle  = { ._generation = 0u, ._index = 0u },
                                              ._nodePtr = &water,
                                              ._type    = SceneNodeType::TYPE_WATER,
                                              ._deleter = [](){} };
                descriptor._componentMask = to_base( ComponentType::TRANSFORM );
                return graph.getRoot()->addChildNode( descriptor );
            };
            const auto addBody = [&graph]( const char* name, const bool restoreOnReset )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name           = name;
                descriptor._nodeHandle     = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
                descriptor._componentMask  = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::RIGID_BODY );
                descriptor._usageContext   = NodeUsageContext::NODE_DYNAMIC;
                descriptor._restoreOnReset = restoreOnReset;
                return graph.getRoot()->addChildNode( descriptor );
            };
            const auto removeAtFrameEnd = [&graph]( SceneGraphNode* node )
            {
                REQUIRE( graph.removeNode( node ) );
                REQUIRE( GraphAccess::FrameEnded( graph ) );
            };

            SECTION( "Water that is back before the next update keeps its slot" )
            {
                SceneGraphNode* authored = addWater( "Authored" );
                SceneAccess::FlushDirtyData( scene );
                REQUIRE( SceneAccess::WaterBodyCount( scene ) == 1u );

                scene.simulationBaseline().begin( 1u );
                removeAtFrameEnd( authored );
                CHECK( graph.getNodesByType( SceneNodeType::TYPE_WATER ).empty() );
                const vector<const SceneGraphNode*> nodes = graph.authoredNodes();
                CHECK( std::ranges::find( nodes, authored ) != nodes.end() );
                graph.restoreSimulationNodes();
                REQUIRE( graph.findNodeByGUID( authored->getGUID() ) == authored );
                SceneAccess::FlushDirtyData( scene );
                CHECK( SceneAccess::WaterBodyCount( scene ) == 1u );

                removeAtFrameEnd( authored );
                SceneAccess::FlushDirtyData( scene );
                CHECK( SceneAccess::WaterBodyCount( scene ) == 0u );
            }

            SECTION( "Water spawned by gameplay leaves no slot behind" )
            {
                scene.simulationBaseline().begin( 1u );
                REQUIRE( addWater( "Spawned" )->simulationSpawned() );
                SceneAccess::FlushDirtyData( scene );
                REQUIRE( SceneAccess::WaterBodyCount( scene ) == 1u );

                graph.restoreSimulationNodes();
                SceneAccess::RebuildWaterBodies( scene );
                CHECK( SceneAccess::WaterBodyCount( scene ) == 0u );
            }

            SECTION( "A node that opted out stays removed" )
            {
                SceneGraphNode* authored = addBody( "Authored", true );
                SceneGraphNode* tool     = addBody( "Tool", false );
                const I64 toolGUID       = tool->getGUID();
                scene.simulationBaseline().begin( 2u );
                removeAtFrameEnd( authored );
                removeAtFrameEnd( tool );
                CHECK( graph.findNodeByGUID( authored->getGUID() ) == nullptr );
                CHECK( graph.findAuthoredNode( authored->getGUID() ) == authored );
                CHECK( NodeCreator::IsNameTaken( graph, *graph.getRoot(), "Authored" ) );
                CHECK_FALSE( NodeCreator::IsNameTaken( graph, *graph.getRoot(), "Tool" ) );

                graph.restoreSimulationNodes();
                CHECK( graph.findNodeByGUID( authored->getGUID() ) == authored );
                CHECK( graph.findNodeByGUID( toolGUID ) == nullptr );
                CHECK( graph.findAuthoredNode( toolGUID ) == nullptr );
            }

            SECTION( "A removed node starts no collision until it is back" )
            {
                SceneGraphNode* mover    = addBody( "Mover", true );
                SceneGraphNode* obstacle = addBody( "Obstacle", true );
                CHECK( GraphAccess::CollisionsAfterMove( graph, *mover ) == 0u );
                obstacle->get<RigidBodyComponent>()->onCollisionCbk( []( const RigidBodyComponent& ) {} );
                REQUIRE( GraphAccess::CollisionsAfterMove( graph, *mover ) == 1u );

                scene.simulationBaseline().begin( 2u );
                removeAtFrameEnd( mover );
                CHECK( GraphAccess::CollisionsAfterMove( graph, *mover ) == 0u );

                graph.restoreSimulationNodes();
                CHECK( GraphAccess::CollisionsAfterMove( graph, *mover ) == 1u );
            }

            SECTION( "A restored collision target uses its current callback" )
            {
                SceneGraphNode* mover    = addBody( "Mover", true );
                SceneGraphNode* obstacle = addBody( "Obstacle", true );
                RigidBodyComponent* body = obstacle->get<RigidBodyComponent>();
                scene.simulationBaseline().begin( 2u );

                removeAtFrameEnd( obstacle );
                body->onCollisionCbk( []( const RigidBodyComponent& ) {} );
                CHECK( GraphAccess::CollisionsAfterMove( graph, *mover ) == 0u );
                graph.restoreSimulationNodes();
                REQUIRE( GraphAccess::CollisionsAfterMove( graph, *mover ) == 1u );

                removeAtFrameEnd( obstacle );
                body->onCollisionCbk( {} );
                graph.restoreSimulationNodes();
                CHECK( GraphAccess::CollisionsAfterMove( graph, *mover ) == 0u );
            }
        } );
    }

    TEST_CASE( "The parts of a model renamed by a move keep the names that loading needs", "[scene_graph][serialisation][editor]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            context.networking()._client = std::make_unique<Networking::Client>();
            Project project{ manager, ProjectID{ ._name = "ModelMoveTest" } };
            Handle<SubMesh> part = CreateResource( ResourceDescriptor<SubMesh>{ "Part" } );
            Mesh model{ ResourceDescriptor<Mesh>{ "Model" } };
            Attorney::MeshTestAccess::SetPartTwice( model, part );
            DestroyRecordingScene scene{ context, project };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
                DestroyResource( part );
            };

            const auto addModel = [&model]( SceneGraphNode& parent, const char* name )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = { ._handle  = { ._generation = 0u, ._index = 0u },
                                              ._nodePtr = &model,
                                              ._type    = SceneNodeType::TYPE_MESH,
                                              ._deleter = [](){} };
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS );
                SceneGraphNode* node = parent.addChildNode( descriptor );
                REQUIRE( node != nullptr );
                return node;
            };
            const auto partNames = []( const SceneGraphNode& node )
            {
                const SceneGraphNode* arm = node.findGeneratedChild( _ID( "Arm" ), 0u );
                REQUIRE( arm != nullptr );
                REQUIRE( arm->getChildren()._count == 1u );
                return std::array<string, 2u>{ node.getChildren()._data[0]->name().c_str(),
                                               arm->getChildren()._data[0]->name().c_str() };
            };

            SceneGraphNode& root = *graph.getRoot();
            SceneGraphNode* parent = addModel( root, "A" );
            SceneGraphNode* sibling = addModel( *parent, "Crate" );
            SceneGraphNode* moved = addModel( root, "Crate" );
            moved->setParent( parent );
            NodeCreator::SeparateSavedFiles( graph, *moved );

            const std::array<string, 2u> siblingParts{ "Crate_0", "Crate_0" };
            CHECK( sibling->name() == "Crate" );
            CHECK( partNames( *sibling ) == siblingParts );
            REQUIRE( moved->name() == "Crate 2" );
            CHECK( partNames( *moved ) == partNames( *addModel( root, "Crate 2" ) ) );

            SceneGraphNode* oddParent = addModel( root, "0_0" );
            SceneGraphNode* odd = addModel( root, "0" );
            odd->setParent( oddParent );
            NodeCreator::SeparateSavedFiles( graph, *odd );
            CHECK( odd->saveFileName() != odd->getChildren()._data[0]->saveFileName() );
        } );
    }

    TEST_CASE( "The parts of a model follow it through a simulation reset", "[scene_graph][simulation_reset]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            Project project{ manager, ProjectID{ ._name = "ModelResetTest" } };
            Handle<SubMesh> part = CreateResource( ResourceDescriptor<SubMesh>{ "Part" } );
            Mesh model{ ResourceDescriptor<Mesh>{ "Model" } };
            Attorney::MeshTestAccess::SetPart( model, part );
            DestroyRecordingScene scene{ context, project };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
                DestroyResource( part );
            };

            const auto addModel = [&graph, &model]( const bool persistOnReset )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name           = "Model";
                descriptor._nodeHandle     = { ._handle  = { ._generation = 0u, ._index = 0u },
                                               ._nodePtr = &model,
                                               ._type    = SceneNodeType::TYPE_MESH,
                                               ._deleter = [](){} };
                descriptor._componentMask  = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS );
                descriptor._persistOnReset = persistOnReset;
                REQUIRE( graph.getRoot()->addChildNode( descriptor ) != nullptr );
                REQUIRE( graph.findNode( "Model_0" ) != nullptr );
            };

            scene.simulationBaseline().begin( 1u );
            SECTION( "Added in the editor while paused" )
            {
                addModel( true );
                graph.restoreSimulationNodes();
                CHECK( graph.findNode( "Model" ) != nullptr );
                CHECK( graph.findNode( "Model_0" ) != nullptr );
            }

            SECTION( "Spawned by gameplay" )
            {
                addModel( false );
                CHECK( graph.findNode( "Model_0" )->simulationSpawned() );
                graph.restoreSimulationNodes();
                CHECK( graph.findNode( "Model" ) == nullptr );
                CHECK( graph.findNode( "Model_0" ) == nullptr );
            }
        } );
    }

    TEST_CASE( "A part shown without its model leaves the bounds it shares alone", "[scene_graph][animation]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            Project project{ manager, ProjectID{ ._name = "LonePartTest" } };
            DestroyRecordingScene scene{ context, project };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };

            SceneGraphNodeDescriptor descriptor{};
            descriptor._name          = "Part";
            descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<SubMesh>{ "Part" } ) );
            descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS );
            SceneGraphNode* part = graph.createDetachedNode( descriptor );
            REQUIRE( part != nullptr );

            // This part has no animations, so looking up the bounds of one would fail
            const BoundingBox bounds = part->getNode().getBounds();
            part->SendEvent( ECS::CustomEvent{ ._type = ECS::CustomEvent::Type::AnimationChanged, ._flag = 0u } );
            CHECK( part->getNode().getBounds() == bounds );
            graph.destroySceneGraphNode( part );
        } );
    }

    TEST_CASE( "Scenes that are loaded together each get their own sky", "[scene_graph][sky][scene_loading]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            using SceneAccess = Attorney::SceneTestAccess;

            Project project{ manager, ProjectID{ ._name = "SkyPerSceneTest" } };
            DestroyRecordingScene leaving{ context, project };
            DestroyRecordingScene next{ context, project };
            leaving.sceneGraph()->load();
            next.sceneGraph()->load();
            SCOPE_EXIT
            {
                next.sceneGraph()->unload();
                leaving.sceneGraph()->unload();
            };
            const SceneGraphNode& leavingRoot = *leaving.sceneGraph()->getRoot();
            const SceneGraphNode& nextRoot    = *next.sceneGraph()->getRoot();

            // The resource cache returns the same sky for equal descriptors
            CHECK( SceneAccess::MakeSkyDescriptor( leaving, leavingRoot, "DefaultSky" ) != SceneAccess::MakeSkyDescriptor( next, nextRoot, "DefaultSky" ) );
            CHECK( SceneAccess::MakeSkyDescriptor( next, nextRoot, "DefaultSky" ) == SceneAccess::MakeSkyDescriptor( next, nextRoot, "DefaultSky" ) );
        } );
    }

    TEST_CASE( "The sky and its captured light follow a sun under a rotated parent", "[scene_graph][sky][lighting]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            using SceneAccess = Attorney::SceneTestAccess;

            TaskPool& updatePool = context.taskPool( TaskPoolType::HIGH_PRIORITY );
            REQUIRE( updatePool.init( 1u ) );
            SCOPE_EXIT
            {
                updatePool.shutdown();
            };

            Attorney::ProjectManagerTestAccess::SetProject( manager, std::make_unique<Project>( manager, ProjectID{ ._name = "SunDirectionTest" } ) );
            SCOPE_EXIT
            {
                Attorney::ProjectManagerTestAccess::SetProject( manager, nullptr );
            };
            Sky sky{ ResourceDescriptor<Sky>{ "SunDirectionSky" } };
            DestroyRecordingScene scene{ context, *manager.activeProject() };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };
            Attorney::ProjectManagerTestAccess::SetActiveScene( manager, scene );

            const auto addNode = []( SceneGraphNode& parent, const char* name, const U32 componentMask )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
                descriptor._componentMask = componentMask;
                descriptor._usageContext  = NodeUsageContext::NODE_DYNAMIC;
                return parent.addChildNode( descriptor );
            };
            SceneGraphNode* parent = addNode( *graph.getRoot(), "Parent", to_base( ComponentType::TRANSFORM ) );
            SceneGraphNode* sun    = addNode( *parent, "Sun", to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::DIRECTIONAL_LIGHT ) );
            parent->get<TransformComponent>()->setRotationY( Angle::DEGREES_F{ 90.f } );
            sun->get<TransformComponent>()->setDirection( Normalized( float3{ 1.f, -1.f, 0.f } ) );

            DirectionalLightComponent& light = *sun->get<DirectionalLightComponent>();
            SceneAccess::SetSun( scene, sky, light );
            const auto update = [&graph, &scene]()
            {
                graph.GetECSEngine().OnFrameStart();
                graph.sceneUpdate( Time::MillisecondsToMicroseconds( 16u ), *scene.state() );
                SceneAccess::UpdateDayNight( scene );
            };
            update();

            constexpr F32 TOLERANCE = 1e-4f;
            REQUIRE_FALSE( light.directionCache().compare( sun->get<TransformComponent>()->getLocalDirection(), TOLERANCE ) );
            CHECK( scene.getSunDirection().compare( light.directionCache(), TOLERANCE ) );

            // The clock stands still, only the parent turns
            SceneEnvironmentProbePool::SkyLightNeedsRefresh( false );
            update();
            CHECK_FALSE( SceneEnvironmentProbePool::SkyLightNeedsRefresh() );
            parent->get<TransformComponent>()->setRotationY( Angle::DEGREES_F{ 180.f } );
            update();
            CHECK( scene.getSunDirection().compare( light.directionCache(), TOLERANCE ) );
            CHECK( SceneEnvironmentProbePool::SkyLightNeedsRefresh() );

            // The ground in the sky light shows the sun's light, so an edit of the light captures it again, once
            const auto refreshes = [&update]()
            {
                SceneEnvironmentProbePool::SkyLightNeedsRefresh( false );
                update();
                return SceneEnvironmentProbePool::SkyLightNeedsRefresh();
            };
            CHECK_FALSE( refreshes() );
            light.intensity( light.intensity() * 2.f );
            CHECK( refreshes() );
            CHECK_FALSE( refreshes() );
            light.setDiffuseColour( FColour3{ 1.f, 0.5f, 0.25f } );
            CHECK( refreshes() );
            CHECK_FALSE( refreshes() );
            scene.lightPool()->toggleLightType( LightType::DIRECTIONAL, false );
            CHECK( refreshes() );
            CHECK( scene.sunIntensity() == 0.f );
            CHECK_FALSE( refreshes() );
            scene.lightPool()->toggleLightType( LightType::DIRECTIONAL, true );
            CHECK( refreshes() );
            static_cast<Light&>( light ).enabled( false );
            CHECK( refreshes() );
            CHECK_FALSE( refreshes() );
            // Without a sun the ground loses its sunlight
            scene.onSunRemoved( *parent );
            CHECK_FALSE( SceneEnvironmentProbePool::SkyLightNeedsRefresh() );
            scene.onSunRemoved( *sun );
            CHECK( SceneEnvironmentProbePool::SkyLightNeedsRefresh() );
        } );
    }

    TEST_CASE( "A scene drives its sun and clouds by an exact time without a reset", "[scene_graph][sky]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            using SceneAccess = Attorney::SceneTestAccess;

            Project project{ manager, ProjectID{ ._name = "ExactTimeTest" } };
            Sky sky{ ResourceDescriptor<Sky>{ "ExactTimeSky" } };
            DestroyRecordingScene scene{ context, project };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };
            SceneGraphNodeDescriptor descriptor{};
            descriptor._name          = "Sun";
            descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ "Sun" } ) );
            descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::DIRECTIONAL_LIGHT );
            SceneGraphNode* sun       = graph.getRoot()->addChildNode( descriptor );
            SceneAccess::SetSun( scene, sky, *sun->get<DirectionalLightComponent>() );

            constexpr D64 HOUR = 3600.0;
            const Scene::DayNightData& dayNight = scene.dayNightData();
            const auto updateTo = [&scene]( const D64 seconds )
            {
                scene.setSecondsOfDay( seconds );
                SceneAccess::UpdateDayNight( scene );
            };

            // The first update of a scene is a reset too
            const CloudDrift& drift = dayNight._cloudDrift;
            const F32 atStart       = drift._minCoverage;
            REQUIRE( scene.getCurrentAtmosphere()._cloudCoverage != Catch::Approx( atStart ) );
            scene.setTimeOfDay( SimpleTime{ 9u, 0u } );
            scene.setCloudClock( 0.0 );
            SceneAccess::UpdateDayNight( scene );
            CHECK( scene.getCurrentAtmosphere()._cloudCoverage == Catch::Approx( atStart ) );

            updateTo( 10.0 * HOUR );
            const float3 atTen = sky.getSunPosition();
            CHECK( scene.getTimeOfDay()._hour == 10u );
            CHECK( dayNight._sunClock.secondsOfDay() == 10.0 * HOUR );

            // Too short for a step of the sun
            updateTo( 10.0 * HOUR + 1.0 );
            CHECK( dayNight._sunClock.secondsOfDay() == 10.0 * HOUR );
            CHECK( sky.getSunPosition() == atTen );
            updateTo( 11.0 * HOUR );
            CHECK( sky.getSunPosition() != atTen );

            // An hour past midnight, first as a longer day and then as a new one, which is no jump
            const U8 day   = scene.getSunDate()._day;
            const U8 month = scene.getSunDate()._month;
            updateTo( 25.0 * HOUR );
            CHECK( scene.getTimeOfDay()._hour == 1u );
            CHECK( scene.getSunDate()._day == day );
            CHECK( scene.getSunDate()._month == month );
            SceneEnvironmentProbePool::SkyLightNeedsRefresh( false );
            updateTo( HOUR + 60.0 );
            CHECK( scene.getSunDate()._day == day );
            CHECK_FALSE( SceneEnvironmentProbePool::SkyLightNeedsRefresh() );

            // The last call wins
            scene.setSecondsOfDay( 5.0 * HOUR );
            scene.setTimeOfDay( SimpleTime{ 9u, 30u } );
            SceneAccess::UpdateDayNight( scene );
            CHECK( dayNight._sunClock.secondsOfDay() == 9.5 * HOUR );
            scene.setTimeOfDay( SimpleTime{ 9u, 30u } );
            updateTo( 5.0 * HOUR );
            CHECK( dayNight._sunClock.secondsOfDay() == 5.0 * HOUR );

            // Ten days after midsummer the noon sun has hardly moved, so only the time that passed asks for new captures
            updateTo( 12.0 * HOUR );
            updateTo( 12.0 * HOUR );
            SceneEnvironmentProbePool::SkyLightNeedsRefresh( false );
            U32 jumps = sky.cloudJumps();
            updateTo( 12.0 * HOUR );
            CHECK_FALSE( SceneEnvironmentProbePool::SkyLightNeedsRefresh() );
            CHECK( sky.cloudJumps() == jumps );
            updateTo( ( 10.0 * 24.0 + 12.0 ) * HOUR );
            CHECK( SceneEnvironmentProbePool::SkyLightNeedsRefresh() );
            CHECK( sky.cloudJumps() == jumps + 1u );

            // The same hour of another date, which is a reset
            scene.setTimeOfDay( SimpleTime{ 12u, 0u } );
            SceneAccess::UpdateDayNight( scene );
            jumps = sky.cloudJumps();
            scene.setSunDate( SimpleDate{ 21u, 9u } );
            updateTo( 12.0 * HOUR );
            CHECK( sky.cloudJumps() == jumps + 1u );

            scene.setCloudClock( 20.0 );
            SceneAccess::UpdateDayNight( scene );
            const F32 later = atStart + 20.f * drift._coveragePerSecond;
            CHECK( scene.getCurrentAtmosphere()._cloudCoverage == Catch::Approx( later ) );
            CHECK( dayNight._increaseWeatherScale );

            // Let go on the way down, the cover keeps falling
            const F32 secondsToTurn = ( drift._maxCoverage - drift._minCoverage ) / drift._coveragePerSecond;
            scene.setCloudClock( to_D64( secondsToTurn ) + 10.0 );
            SceneAccess::UpdateDayNight( scene );
            scene.setCloudClock( std::nullopt );
            SceneAccess::UpdateDayNight( scene );
            CHECK( scene.getCurrentAtmosphere()._cloudCoverage < drift._maxCoverage );
            CHECK_FALSE( dayNight._increaseWeatherScale );
        } );
    }

    TEST_CASE( "The graph lists the nodes that draw a reflection or refraction view", "[scene_graph][simulation_reset]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            Project project{ manager, ProjectID{ ._name = "ViewNodeTest" } };
            DestroyRecordingScene scene{ context, project };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };

            const auto addNode = [&graph]( const char* name )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::RENDERING );
                return graph.getRoot()->addChildNode( descriptor );
            };
            const auto removeAtFrameEnd = [&graph]( SceneGraphNode* node )
            {
                REQUIRE( graph.removeNode( node ) );
                REQUIRE( Attorney::SceneGraphTestAccess::FrameEnded( graph ) );
            };
            const auto listed = [&graph]()
            {
                vector<SceneGraphNode*> nodes;
                graph.getNodesDrawingViews( nodes );
                return nodes;
            };
            using Nodes = vector<SceneGraphNode*>;
            const RenderCallback draw = []( RenderCbkParams&, GFX::CommandBuffer&, GFX::MemoryBarrierCommand& ) { return true; };

            SceneGraphNode* mirror = addNode( "Mirror" );
            SceneGraphNode* glass  = addNode( "Glass" );
            CHECK( listed().empty() );

            mirror->get<RenderingComponent>()->setReflectionCallback( draw );
            mirror->get<RenderingComponent>()->setRefractionCallback( draw );
            glass->get<RenderingComponent>()->setRefractionCallback( draw );
            REQUIRE( listed() == Nodes{ mirror, glass } );

            SECTION( "Until its last callback is cleared" )
            {
                mirror->get<RenderingComponent>()->setReflectionCallback( {} );
                CHECK( listed() == Nodes{ mirror, glass } );
                mirror->get<RenderingComponent>()->setRefractionCallback( {} );
                CHECK( listed() == Nodes{ glass } );
            }

            SECTION( "In the same order when a callback is replaced" )
            {
                mirror->get<RenderingComponent>()->setRefractionCallback( draw );
                CHECK( listed() == Nodes{ mirror, glass } );
            }

            SECTION( "Until it is destroyed" )
            {
                removeAtFrameEnd( mirror );
                CHECK( listed() == Nodes{ glass } );
            }

            SECTION( "Not while it is hidden" )
            {
                using RenderOptions = RenderingComponent::RenderOptions;
                mirror->get<RenderingComponent>()->toggleRenderOption( RenderOptions::IS_VISIBLE, false );
                CHECK( listed() == Nodes{ glass } );
                mirror->get<RenderingComponent>()->toggleRenderOption( RenderOptions::IS_VISIBLE, true );
                CHECK( listed() == Nodes{ mirror, glass } );
            }

            SECTION( "Not while the simulation has it removed" )
            {
                scene.simulationBaseline().begin( 1u );
                removeAtFrameEnd( mirror );
                CHECK( listed() == Nodes{ glass } );

                graph.restoreSimulationNodes();
                CHECK( std::ranges::count( listed(), mirror ) == 1 );
            }
        } );
    }

    TEST_CASE( "A material alone makes a node a mirror, for as long as it reflects", "[renderer][reflection][scene_graph]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            Attorney::GFXDeviceTestAccess::InitializeShaderQueue( context.gfx() );
            TaskPool& updatePool = context.taskPool( TaskPoolType::HIGH_PRIORITY );
            REQUIRE( updatePool.init( 1u ) );
            SCOPE_EXIT
            {
                updatePool.shutdown();
            };

            Attorney::ProjectManagerTestAccess::SetProject( manager, std::make_unique<Project>( manager, ProjectID{ ._name = "MirrorTest" } ) );
            SCOPE_EXIT
            {
                Attorney::ProjectManagerTestAccess::SetProject( manager, nullptr );
            };
            DestroyRecordingScene scene{ context, *manager.activeProject() };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };
            Attorney::ProjectManagerTestAccess::SetActiveScene( manager, scene );

            const Handle<TransformNode> pane = CreateResource( ResourceDescriptor<TransformNode>{ "Pane" } );
            const Handle<Material> glossy = CreateResource( ResourceDescriptor<Material>{ "PaneMaterial" } );
            Get( glossy )->setPipelineLayout( PrimitiveTopology::TRIANGLES, AttributeMap{} );
            Get( pane )->setMaterialTemplate( glossy );

            SceneGraphNodeDescriptor descriptor{};
            descriptor._name          = "Pane";
            descriptor._nodeHandle    = FromHandle( pane );
            descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::RENDERING );
            SceneGraphNode* node = graph.getRoot()->addChildNode( descriptor );

            using Access = Attorney::RenderingCompPlanarTestAccess;
            RenderingComponent& rendering = *node->get<RenderingComponent>();
            Material::Properties& properties = Get( rendering.getMaterialInstance() )->properties();
            properties.metallic( 1.f );
            properties.roughness( 0.f );

            const U32 others = RenderingComponent::GetPlanarTargetDemand()._reflectors;
            const auto isMirror = [&graph, &scene, node, others]()
            {
                graph.GetECSEngine().OnFrameStart();
                graph.sceneUpdate( Time::MillisecondsToMicroseconds( 16u ), *scene.state() );

                vector<SceneGraphNode*> listed;
                graph.getNodesDrawingViews( listed );
                const bool counted = RenderingComponent::GetPlanarTargetDemand()._reflectors == others + 1u;
                CHECK( counted == (std::ranges::count( listed, node ) == 1) );
                return counted;
            };

            const RenderCallback draw = []( auto&&... ) { return true; };
            CHECK_FALSE( isMirror() );
            properties.reflectorType( ReflectorType::PLANAR );
            REQUIRE( isMirror() );

            const Handle<Texture> texture{ ._generation = 1u, ._index = 1u }; // Only compared
            Access::SetPlanarTextures( rendering, texture, INVALID_HANDLE<Texture> );

            SECTION( "Until the surface is fully rough" )
            {
                properties.roughness( 1.f );
                CHECK_FALSE( isMirror() );
                CHECK( Access::ReflectionTexture( rendering ) == INVALID_HANDLE<Texture> );
                properties.roughness( 0.f );
                CHECK( isMirror() );
            }

            SECTION( "Until it reflects a cube instead" )
            {
                properties.reflectorType( ReflectorType::CUBE );
                CHECK_FALSE( isMirror() );
                CHECK( Access::ReflectionTexture( rendering ) == INVALID_HANDLE<Texture> );
            }

            SECTION( "Behind the nodes with a callback, which have no fallback without a render target" )
            {
                descriptor._name       = "Water";
                descriptor._nodeHandle = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ "Water" } ) );
                SceneGraphNode* water  = graph.getRoot()->addChildNode( descriptor );
                water->get<RenderingComponent>()->setReflectionCallback( draw );

                vector<SceneGraphNode*> listed;
                graph.getNodesDrawingViews( listed );
                CHECK( listed == vector<SceneGraphNode*>{ water, node } );

                rendering.setReflectionCallback( draw );
                graph.getNodesDrawingViews( listed );
                CHECK( listed == vector<SceneGraphNode*>{ water, node } );
                water->get<RenderingComponent>()->setReflectionCallback( {} );
                graph.getNodesDrawingViews( listed );
                CHECK( listed == vector<SceneGraphNode*>{ node } );
            }

            SECTION( "Behind them after the cull drops one, too" )
            {
                const auto addWater = [&]( const char* name )
                {
                    descriptor._name       = name;
                    descriptor._nodeHandle = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
                    SceneGraphNode* water  = graph.getRoot()->addChildNode( descriptor );
                    water->get<RenderingComponent>()->setReflectionCallback( draw );
                    return water;
                };
                SceneGraphNode* inactive = addWater( "InactiveWater" );
                SceneGraphNode* water    = addWater( "Water" );

                NodeCullParams params{};
                params._stagePass._stage = RenderStage::DISPLAY;
                const auto visible = [&]()
                {
                    vector<SceneGraphNode*> listed;
                    graph.getNodesDrawingViews( listed );
                    VisibleNodeList<> culled;
                    RenderPassCuller::FrustumCull( context, params, to_base( CullOptions::CULL_AGAINST_CLIPPING_PLANES ), listed, culled );
                    vector<SceneGraphNode*> ret;
                    for ( size_t i = 0u; i < culled.size(); ++i )
                    {
                        ret.push_back( culled.node( i )._node );
                    }
                    return ret;
                };
                CHECK( visible() == vector<SceneGraphNode*>{ inactive, water, node } );
                inactive->clearFlag( SceneGraphNode::Flags::ACTIVE );
                CHECK( visible() == vector<SceneGraphNode*>{ water, node } );
            }

            SECTION( "Until it loses its rendering component" )
            {
                node->RemoveComponents( to_base( ComponentType::RENDERING ) );
                vector<SceneGraphNode*> listed;
                graph.getNodesDrawingViews( listed );
                CHECK( listed.empty() );
                CHECK( RenderingComponent::GetPlanarTargetDemand()._reflectors == others );
            }

            SECTION( "Also after a callback of its own is cleared" )
            {
                rendering.setReflectionCallback( draw );
                CHECK( isMirror() );
                rendering.setReflectionCallback( {} );
                CHECK( isMirror() );
                CHECK( Access::ReflectionTexture( rendering ) == texture );
            }
        } );
    }

    TEST_CASE( "A surface that stops one planar view lets go of its slot and keeps the other", "[renderer][reflection]" )
    {
        WithEngine( []( PlatformContext& context, ProjectManager& manager )
        {
            Project project{ manager, ProjectID{ ._name = "PlanarHandoverTest" } };
            DestroyRecordingScene scene{ context, project };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };

            const auto addNode = [&graph]( const char* name )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::RENDERING );
                return graph.getRoot()->addChildNode( descriptor )->get<RenderingComponent>();
            };
            using Access = Attorney::RenderingCompPlanarTestAccess;
            const RenderCallback draw = []( RenderCbkParams&, GFX::CommandBuffer&, GFX::MemoryBarrierCommand& ) { return true; };
            constexpr U32 PREPARED = 7u;

            RenderingComponent* first  = addNode( "First" );
            RenderingComponent* second = addNode( "Second" );
            first->setReflectionCallback( draw );
            first->setRefractionCallback( draw );

            const Handle<Texture> texture{ ._generation = 1u, ._index = 1u }; // Only compared
            Access::SetPlanarTextures( *first, texture, texture );
            Access::DisplayPackage( *first ).drawCmdOffset( PREPARED );
            const PlanarTargetDemand before = RenderingComponent::GetPlanarTargetDemand();

            SECTION( "Reflection" )
            {
                first->setReflectionCallback( {} );
                second->setReflectionCallback( draw );
                CHECK( Access::ReflectionTexture( *first ) == INVALID_HANDLE<Texture> );
                CHECK( Access::RefractionTexture( *first ) == texture );
            }

            SECTION( "Refraction" )
            {
                first->setRefractionCallback( {} );
                second->setRefractionCallback( draw );
                CHECK( Access::ReflectionTexture( *first ) == texture );
                CHECK( Access::RefractionTexture( *first ) == INVALID_HANDLE<Texture> );
            }

            // The same demand replaces no target, so only the surface itself can let go of the slot
            const PlanarTargetDemand after = RenderingComponent::GetPlanarTargetDemand();
            CHECK( after._reflectors == before._reflectors );
            CHECK( after._refractors == before._refractors );
            CHECK( Access::DisplayPackage( *first ).drawCmdOffset() == RenderPackage::INVALID_CMD_OFFSET );
        } );
    }

    namespace
    {
        /// A loaded node of a chosen type and size
        class SizedNode final : public SceneNode
        {
          public:
            SizedNode( const SceneNodeType type, const float3& size )
                : SceneNode( ResourceDescriptorBase{ "SizeLimitTestNode" }, type, 0u )
            {
                setBounds( BoundingBox{ size * -0.5f, size * 0.5f } );
                setState( ResourceState::RES_LOADED );
            }
        };
    }

    TEST_CASE( "A pass's size limit judges animated parts by their whole character", "[scene_graph][animation][shadows]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            context.terminate();
        };
        context.config().rendering.decals.enabled = false;

        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT
        {
            loader.shutdown();
        };
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT
        {
            ResourceCache::Stop();
        };

        std::atomic_uint loadTasks{ 0u };
        Attorney::GFXDeviceTestAccess::CreateImShaders( context.gfx(), loadTasks );
        WAIT_FOR_CONDITION( loadTasks.load() == 0u );
        SCOPE_EXIT
        {
            Attorney::GFXDeviceTestAccess::DestroyImShaders( context.gfx() );
            ResourceCache::OnFrameStart();
        };

        // Declared before the scene, because its nodes point at them until the graph unloads
        SizedNode character{ SceneNodeType::TYPE_MESH, float3{ 1.f, 2.f, 1.f } };
        SizedNode group{ SceneNodeType::TYPE_TRANSFORM, float3{ 0.5f } };
        SizedNode part{ SceneNodeType::TYPE_SUBMESH, float3{ 0.25f } };

        Project project{ *kernel.projectManager(), ProjectID{ ._name = "SizeLimitTest" } };
        DestroyRecordingScene scene{ context, project };
        SceneGraph& graph = *scene.sceneGraph();
        graph.load();
        SCOPE_EXIT
        {
            graph.unload();
        };

        const auto addNode = []( SceneGraphNode& parent, SizedNode& sceneNode, const char* const name, const U32 extraComponents = 0u )
        {
            SceneGraphNodeDescriptor descriptor{};
            descriptor._name                = name;
            descriptor._usageContext        = NodeUsageContext::NODE_DYNAMIC;
            descriptor._nodeHandle._handle  = Handle<SceneNode>{ ._generation = 0u, ._index = 0u };
            descriptor._nodeHandle._nodePtr = &sceneNode;
            descriptor._nodeHandle._type    = sceneNode.type();
            descriptor._nodeHandle._deleter = [] {};
            descriptor._componentMask       = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | extraComponents;
            return parent.addChildNode( descriptor );
        };
        constexpr U32 ANIMATED = to_base( ComponentType::ANIMATION );

        SceneGraphNode& root          = *graph.getRoot();
        SceneGraphNode* model         = addNode( root, character, "Character" );
        SceneGraphNode* modelGroup    = addNode( *model, group, "CharacterGroup" );
        SceneGraphNode* animatedPart  = addNode( *model, part, "AnimatedPart", ANIMATED );
        SceneGraphNode* nestedPart    = addNode( *modelGroup, part, "NestedAnimatedPart", ANIMATED );
        SceneGraphNode* staticPart    = addNode( *model, part, "StaticPart" );
        SceneGraphNode* sceneGroup    = addNode( root, group, "SceneGroup" );

        const auto isKept = [&context]( SceneGraphNode* const node, const F32 minExtent, const U16 cullFlags = 0u )
        {
            NodeCullParams params{};
            params._minExtents.set( minExtent );
            VisibleNodeList<> visible;
            RenderPassCuller::FrustumCull( context, params, cullFlags, { node }, visible );
            return visible.size() == 1u;
        };

        // Larger than every part and smaller than the character: animated parts stay, along with the nodes that lead to them
        constexpr F32 BELOW_CHARACTER = 1.75f;
        CHECK( isKept( model, BELOW_CHARACTER ) );
        CHECK( isKept( animatedPart, BELOW_CHARACTER ) );
        CHECK( isKept( modelGroup, BELOW_CHARACTER ) );
        CHECK( isKept( nestedPart, BELOW_CHARACTER ) );
        CHECK_FALSE( isKept( staticPart, BELOW_CHARACTER ) );
        CHECK_FALSE( isKept( sceneGroup, BELOW_CHARACTER ) );

        // Larger than the character: everything goes at once
        constexpr F32 ABOVE_CHARACTER = 3.f;
        for ( SceneGraphNode* const node : { model, animatedPart, modelGroup, nestedPart, staticPart, sceneGroup } )
        {
            CHECK_FALSE( isKept( node, ABOVE_CHARACTER ) );
            CHECK( isKept( node, 0.f ) );
        }

        // A node marked to cast a shadow at any size passes in the passes that ask for it
        constexpr U16 KEEP_MARKED = to_base( CullOptions::KEEP_ANY_SIZE_CASTERS );
        CHECK_FALSE( isKept( staticPart, ABOVE_CHARACTER, KEEP_MARKED ) );
        staticPart->setFlag( SceneGraphNode::Flags::SHADOW_AT_ANY_SIZE );
        CHECK( isKept( staticPart, ABOVE_CHARACTER, KEEP_MARKED ) );
        CHECK_FALSE( isKept( staticPart, ABOVE_CHARACTER ) );
    }
}
