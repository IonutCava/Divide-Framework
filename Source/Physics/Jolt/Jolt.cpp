#include "Headers/Jolt.h"
#include "Headers/JoltRayTest.h"

#include "Physics/Headers/PXDevice.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"

// Jolt includes
// Disable common warnings triggered by Jolt, you can use JPH_SUPPRESS_WARNING_PUSH / JPH_SUPPRESS_WARNING_POP to store and restore the warning state
JPH_SUPPRESS_WARNING_PUSH
#include <Jolt/RegisterTypes.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/ScaleHelpers.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Body/BodyManager.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Renderer/DebugRendererSimple.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollidePointResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Body/BodyLock.h>
JPH_SUPPRESS_WARNING_POP

#include "Graphs/Headers/SceneGraphNode.h"
#include "Graphs/Headers/SceneNode.h"
#include "Geometry/Shapes/Headers/SubMesh.h"
#include "Geometry/Shapes/Headers/Object3DTriangleList.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Systems/Headers/TransformHierarchy.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Core/Math/Headers/MathVectors.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/IMPrimitive.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

static void TraceImpl(const char* inFMT, ...)
{
    // Format the message
    va_list list;
    va_start(list, inFMT);
    char buffer[2048];
    vsnprintf(buffer, sizeof(buffer) - 1, inFMT, list);
    va_end(list);

    Divide::Console::printfn("JoltPhysics: {}", buffer);
}

#ifdef JPH_ENABLE_ASSERTS

// Callback for asserts, connect this to your own assert handler if you have one
static bool AssertFailedImpl(const char* inExpression, const char* inMessage, const char* inFile, JPH::uint inLine)
{
    DIVIDE_UNEXPECTED_CALL_MSG(Divide::Util::StringFormat("[{}:{}] : ( {} ) - {}", inFile, inLine, inExpression, (inMessage != nullptr ? inMessage : "")).c_str());
}

#endif // JPH_ENABLE_ASSERTS

namespace Divide
{

    class JoltDebugRenderer final : public JPH::DebugRendererSimple
    {
    public:
        explicit JoltDebugRenderer(GFXDevice& gfx)
            : _gfx(gfx), _primitive(gfx.newIMP("Jolt Debug Draw"))
        {
            Initialize();

            PipelineDescriptor descriptor{};
            descriptor._stateBlock._cullMode = CullMode::NONE;
            descriptor._stateBlock._depthTestEnabled = true;
            descriptor._stateBlock._depthWriteEnabled = false;
            descriptor._shaderProgramHandle = gfx.imShaders()->imShaderNoTexture();
            _primitive->setPipelineDescriptor(descriptor);
        }

        ~JoltDebugRenderer() override
        {
            if (_primitive && !_gfx.destroyIMP(_primitive))
            {
                DebugBreak();
            }
        }

        void DrawLine(JPH::RVec3Arg from, JPH::RVec3Arg to, JPH::ColorArg color) override
        {
            _hasLines = true;
            _primitive->attribute4f(to_base(AttribLocation::COLOR),
                                    Util::ToFloatColour(UColour4(color.r, color.g, color.b, color.a)));
            _primitive->vertex(to_F32(from.GetX()), to_F32(from.GetY()), to_F32(from.GetZ()));
            _primitive->vertex(to_F32(to.GetX()), to_F32(to.GetY()), to_F32(to.GetZ()));
        }

        void DrawText3D([[maybe_unused]] JPH::RVec3Arg position, [[maybe_unused]] const JPH::string_view& text,
                        [[maybe_unused]] JPH::ColorArg color, [[maybe_unused]] float height) override {}

        void draw(JPH::PhysicsSystem& physics, const float3& cameraPosition,
                  GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut)
        {
            SetCameraPos(JPH::RVec3(cameraPosition.x, cameraPosition.y, cameraPosition.z));
            _hasLines = false;
            _primitive->beginBatch(true, 1024, 2);
            _primitive->attribute4f(to_base(AttribLocation::COLOR), FColour4(1.f, 1.f, 1.f, 1.f));
            _primitive->attribute2f(to_base(AttribLocation::GENERIC), float2(1.f, 1.f));
            _primitive->begin(PrimitiveTopology::LINES);
            JPH::BodyManager::DrawSettings settings;
            settings.mDrawShapeWireframe = true;
            settings.mDrawShapeColor = JPH::BodyManager::EShapeColor::SleepColor;
            settings.mDrawVelocity = true;
            physics.DrawBodies(settings, this);
            _primitive->end();
            if (_hasLines)
            {
                _primitive->endBatch();
                _primitive->getCommandBuffer(bufferInOut, memCmdInOut);
            }
            else
            {
                _primitive->clearBatch();
            }
            NextFrame();
        }

    private:
        GFXDevice& _gfx;
        IMPrimitive* _primitive;
        bool _hasLines = false;
    };

    // Layer that objects can be in, determines which other objects it can collide with
    // Typically you at least want to have 1 layer for moving bodies and 1 layer for static bodies, but you can have more
    // layers if you want. E.g. you could have a layer for high detail collision (which is not used by the physics simulation
    // but only if you do collision testing).
    namespace Layers
    {
        static constexpr JPH::ObjectLayer NON_MOVING = 0;
        static constexpr JPH::ObjectLayer MOVING = 1;
        static constexpr JPH::ObjectLayer NUM_LAYERS = 2;
    };

    /// Class that determines if two object layers can collide
    class ObjectLayerPairFilterImpl : public JPH::ObjectLayerPairFilter
    {
    public:
        virtual bool ShouldCollide(JPH::ObjectLayer inObject1, JPH::ObjectLayer inObject2) const override
        {
            switch (inObject1)
            {
            case Layers::NON_MOVING:
                return inObject2 == Layers::MOVING; // Non moving only collides with moving
            case Layers::MOVING:
                return true; // Moving collides with everything
            default:
                JPH_ASSERT(false);
                return false;
            }
        }
    };

    namespace BroadPhaseLayers
    {
        static constexpr JPH::BroadPhaseLayer NON_MOVING(0);
        static constexpr JPH::BroadPhaseLayer MOVING(1);
        static constexpr JPH::uint NUM_LAYERS(2);
    };

    // BroadPhaseLayerInterface implementation
    // This defines a mapping between object and broadphase layers.
    class BPLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface
    {
    public:
        BPLayerInterfaceImpl()
        {
            // Create a mapping table from object to broad phase layer
            mObjectToBroadPhase[Layers::NON_MOVING] = BroadPhaseLayers::NON_MOVING;
            mObjectToBroadPhase[Layers::MOVING] = BroadPhaseLayers::MOVING;
        }

        virtual JPH::uint GetNumBroadPhaseLayers() const override
        {
            return BroadPhaseLayers::NUM_LAYERS;
        }

        virtual JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override
        {
            JPH_ASSERT(inLayer < Layers::NUM_LAYERS);
            return mObjectToBroadPhase[inLayer];
        }

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
        virtual const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override
        {
            switch ((JPH::BroadPhaseLayer::Type)inLayer)
            {
            case (JPH::BroadPhaseLayer::Type)BroadPhaseLayers::NON_MOVING:	return "NON_MOVING";
            case (JPH::BroadPhaseLayer::Type)BroadPhaseLayers::MOVING:		return "MOVING";
            default:													JPH_ASSERT(false); return "INVALID";
            }
        }
#endif // JPH_EXTERNAL_PROFILE || JPH_PROFILE_ENABLED

    private:
        JPH::BroadPhaseLayer mObjectToBroadPhase[Layers::NUM_LAYERS];
    };

    /// Class that determines if an object layer can collide with a broadphase layer
    class ObjectVsBroadPhaseLayerFilterImpl : public JPH::ObjectVsBroadPhaseLayerFilter
    {
    public:
        virtual bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override
        {
            switch (inLayer1)
            {
            case Layers::NON_MOVING:
                return inLayer2 == BroadPhaseLayers::MOVING;
            case Layers::MOVING:
                return true;
            default:
                JPH_ASSERT(false);
                return false;
            }
        }
    };

    // An example contact listener
    class MyContactListener : public JPH::ContactListener
    {
    public:
        // See: ContactListener
        virtual JPH::ValidateResult	OnContactValidate([[maybe_unused]] const JPH::Body& inBody1, [[maybe_unused]] const JPH::Body& inBody2, [[maybe_unused]] JPH::RVec3Arg inBaseOffset, [[maybe_unused]] const JPH::CollideShapeResult& inCollisionResult) override
        {
            // Allows you to ignore a contact before it is created (using layers to not make objects collide is cheaper!)
            return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
        }

        virtual void OnContactAdded([[maybe_unused]] const JPH::Body& inBody1, [[maybe_unused]] const JPH::Body& inBody2, [[maybe_unused]] const JPH::ContactManifold& inManifold, [[maybe_unused]] JPH::ContactSettings& ioSettings) override
        {
        }

        virtual void OnContactPersisted([[maybe_unused]] const JPH::Body& inBody1, [[maybe_unused]] const JPH::Body& inBody2, [[maybe_unused]] const JPH::ContactManifold& inManifold, [[maybe_unused]] JPH::ContactSettings& ioSettings) override
        {
        }

        virtual void OnContactRemoved([[maybe_unused]] const JPH::SubShapeIDPair& inSubShapePair) override
        {
        }
    };

    // An example activation listener
    class MyBodyActivationListener : public JPH::BodyActivationListener
    {
    public:
        virtual void OnBodyActivated([[maybe_unused]] const JPH::BodyID& inBodyID, [[maybe_unused]] JPH::uint64 inBodyUserData) override
        {
        }

        virtual void OnBodyDeactivated([[maybe_unused]] const JPH::BodyID& inBodyID, [[maybe_unused]] JPH::uint64 inBodyUserData) override
        {
        }
    };

    namespace 
    {
        constexpr JPH::uint cNumBodyMutexes = 0;

        U32 ClampCapacity(const char* settingName, U32& capacity)
        {
            const U32 clamped = std::clamp(capacity, Config::Physics::MIN_CAPACITY, Config::Physics::MAX_CAPACITY);
            if (clamped != capacity)
            {
                Console::errorfn("PhysicsJolt: physics.{} value [ {} ] is outside [ {} - {} ]; clamping to [ {} ]",
                                 settingName, capacity, Config::Physics::MIN_CAPACITY, Config::Physics::MAX_CAPACITY, clamped);
                capacity = clamped;
            }
            return capacity;
        }
        BPLayerInterfaceImpl broad_phase_layer_interface;
        ObjectVsBroadPhaseLayerFilterImpl object_vs_broadphase_layer_filter;
        ObjectLayerPairFilterImpl object_vs_object_layer_filter;
        MyBodyActivationListener body_activation_listener;
        MyContactListener contact_listener;

        JPH::RVec3 toJoltVec3(const float3& value)
        {
            return JPH::RVec3(value._v[0], value._v[1], value._v[2]);
        }

        /// Temporary ray query buffers owned by the caller's PhysicsRayQueryScratch. Engine containers, so
        /// destruction does not depend on the Jolt allocator or a live physics system.
        struct JoltRayQueryScratch final : PhysicsRayQueryStorage
        {
            vector<JPH::RayCastResult> _rayHits;
            vector<JPH::BodyID> _originBodies;
        };

        class RayHitCollector final : public JPH::CastRayCollector
        {
        public:
            explicit RayHitCollector(vector<JPH::RayCastResult>& hits) noexcept
                : _hits(hits)
            {
            }

            void AddHit(const ResultType& result) override
            {
                _hits.push_back(result);
            }

        private:
            vector<JPH::RayCastResult>& _hits;
        };

        class OriginBodyCollector final : public JPH::CollidePointCollector
        {
        public:
            explicit OriginBodyCollector(vector<JPH::BodyID>& bodies) noexcept
                : _bodies(bodies)
            {
            }

            void AddHit(const ResultType& result) override
            {
                _bodies.push_back(result.mBodyID);
            }

        private:
            vector<JPH::BodyID>& _bodies;
        };

        /// Clears scratch, collects every ray hit (and the bodies at the original origin when the interval
        /// starts after it) and only then reports hits, so onHit may lock bodies freely.
        template<typename OnHit>
        void CastRay(const JPH::PhysicsSystem& system, const Ray& intersectionRay, const float2 range, JoltRayQueryScratch& scratch, const OnHit& onHit)
        {
            scratch._rayHits.clear();
            scratch._originBodies.clear();

            const float3& origin = intersectionRay._origin.xyz;
            const float3& direction = intersectionRay._direction.xyz;
            if (!std::isfinite(range.min) || !std::isfinite(range.max) ||
                !std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z) ||
                !std::isfinite(direction.x) || !std::isfinite(direction.y) || !std::isfinite(direction.z))
            {
                return;
            }

            const F32 start = std::max(0.f, range.min);
            const F32 directionLengthSq = Dot(direction, direction);
            const bool zeroDirection = direction.x == 0.f && direction.y == 0.f && direction.z == 0.f;
            if (start >= range.max || !std::isfinite(directionLengthSq) || zeroDirection)
            {
                return;
            }

            const F32 length = range.max - start;
            const JPH::RRayCast ray(toJoltVec3(origin + direction * start),
                                   JPH::Vec3(direction.x, direction.y, direction.z) * length);
            RayHitCollector collector(scratch._rayHits);
            system.GetNarrowPhaseQuery().CastRay(ray, JPH::RayCastSettings{}, collector);

            if (start > 0.f &&
                std::any_of(scratch._rayHits.begin(), scratch._rayHits.end(),
                            [](const JPH::RayCastResult& hit) { return hit.mFraction == 0.f; }))
            {
                OriginBodyCollector originCollector(scratch._originBodies);
                system.GetNarrowPhaseQuery().CollidePoint(toJoltVec3(intersectionRay._origin.xyz), originCollector);
            }

            for (const JPH::RayCastResult& hit : scratch._rayHits)
            {
                const F32 distance = start + hit.mFraction * length;
                if (distance < range.min || distance > range.max)
                {
                    continue;
                }

                bool inside = hit.mFraction == 0.f;
                if (inside && start > 0.f)
                {
                    inside = std::find(scratch._originBodies.begin(), scratch._originBodies.end(), hit.mBodyID) != scratch._originBodies.end();
                }
                onHit(hit.mBodyID, RayResult{ true, inside, distance });
            }
        }

        JPH::Quat toJoltQuat(const quatf& value)
        {
            // Composed world orientations drift off unit length, but Jolt asserts on non-normalized rotations
            const JPH::Quat rotation(value.X(), value.Y(), value.Z(), value.W());
            const F32 lengthSq = rotation.LengthSq();
            return lengthSq > 1e-12f ? rotation / std::sqrt(lengthSq) : JPH::Quat::sIdentity();
        }

        float3 fromJoltVec3(const JPH::RVec3& value)
        {
            return float3(value.GetX(), value.GetY(), value.GetZ());
        }

        quatf fromJoltQuat(const JPH::Quat& value)
        {
            return quatf(value.GetX(), value.GetY(), value.GetZ(), value.GetW());
        }

        /// Builds the collision shape for a supported node from its local bounds and the given world scale.
        /// Returns null when the node type has no shape or the result would be degenerate.
        bool IsFinite(const float3& value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        JPH::ShapeRefC CookStaticMesh(const vector<VertexBuffer::Vertex>& vertices, const vector<U32>& sourceIndices,
                                      const size_t offset, const size_t count)
        {
            vector<uint3> indices;
            if (!Geometry::detail::ExtractTriangleList(sourceIndices, offset, count, vertices.size(),
                                                       PrimitiveTopology::TRIANGLES, indices))
            {
                return {};
            }

            JPH::TriangleList triangles;
            triangles.reserve(indices.size());
            for (const uint3& triangle : indices)
            {
                const float3& a = vertices[triangle.x]._position;
                const float3& b = vertices[triangle.y]._position;
                const float3& c = vertices[triangle.z]._position;
                if (!IsFinite(a) || !IsFinite(b) || !IsFinite(c))
                {
                    return {};
                }
                triangles.emplace_back(JPH::Float3(a.x, a.y, a.z), JPH::Float3(b.x, b.y, b.z), JPH::Float3(c.x, c.y, c.z));
            }

            const auto result = JPH::MeshShapeSettings(triangles).Create();
            return result.IsValid() ? JPH::ShapeRefC(result.Get().GetPtr()) : JPH::ShapeRefC{};
        }

        JPH::ShapeRefC CookStaticMesh(SubMesh& mesh)
        {
            Object3D& geometry = mesh;
            if (!geometry.hasGeometryBuffer())
            {
                return {};
            }
            VertexBuffer* buffer = geometry.geometryBuffer();
            const U16 partition = mesh.getGeometryPartitionID(0u);
            if (partition >= buffer->partitionCount())
            {
                return {};
            }

            return CookStaticMesh(buffer->getVertices(), buffer->getIndices(), buffer->getPartitionOffset(partition),
                                  buffer->getPartitionIndexCount(partition));
        }

        JPH::ShapeRefC ScaleStaticMesh(const JPH::Shape& mesh, const float3& scale)
        {
            const JPH::Vec3 joltScale(scale.x, scale.y, scale.z);
            if (!IsFinite(scale) || !mesh.IsValidScale(joltScale))
            {
                return {};
            }
            return new JPH::ScaledShape(&mesh, joltScale);
        }

        JPH::ShapeRefC CreateShapeForNode(const SceneGraphNode& node, const BoundingBox& localBounds, const float3& scale)
        {
            const SceneNodeType nodeType = node.handle()._type;
            if (nodeType != SceneNodeType::TYPE_SPHERE_3D &&
                nodeType != SceneNodeType::TYPE_BOX_3D &&
                nodeType != SceneNodeType::TYPE_QUAD_3D)
            {
                return nullptr;
            }

            const float3 halfExtent = localBounds.getHalfExtent();

            JPH::ShapeRefC shape;
            if (nodeType == SceneNodeType::TYPE_SPHERE_3D)
            {
                const F32 radius = ScaledSphereRadius(halfExtent, scale);
                if (radius <= 0.001f)
                {
                    return nullptr;
                }
                shape = new JPH::SphereShape(radius);
            }
            else
            {
                // Clamp thin extents (e.g. quads) so the box stays valid
                constexpr F32 minHalfExtent = 0.01f;
                const float3 boxHalfExtent = ScaledBoxHalfExtents(halfExtent, scale, minHalfExtent);
                shape = new JPH::BoxShape(JPH::Vec3(boxHalfExtent.x, boxHalfExtent.y, boxHalfExtent.z));
            }

            // Nodes whose bounds are not centred on the pivot (e.g. quads) need the
            // shape offset so that it lines up with the rendered geometry; signed scale keeps mirrored offsets mirrored
            const float3 boundsCenter = localBounds.getCenter();
            if (std::abs(boundsCenter._v[0]) > 0.001f ||
                std::abs(boundsCenter._v[1]) > 0.001f ||
                std::abs(boundsCenter._v[2]) > 0.001f)
            {
                const float3 scaledCenter{ boundsCenter._v[0] * scale._v[0],
                                           boundsCenter._v[1] * scale._v[1],
                                           boundsCenter._v[2] * scale._v[2] };
                shape = new JPH::RotatedTranslatedShape(toJoltVec3(scaledCenter), JPH::Quat::sIdentity(), shape);
            }

            return shape;
        }

        [[nodiscard]] U32 SceneDepth(const SceneGraphNode& node)
        {
            U32 depth = 0u;
            for (const SceneGraphNode* ancestor = node.parent(); ancestor != nullptr; ancestor = ancestor->parent())
            {
                ++depth;
            }
            return depth;
        }

        /// True when write-back moved an ancestor after the given generation, so this node's inherited pose changed
        /// because of the simulation rather than an edit. A simulated ancestor that has not moved is no evidence.
        [[nodiscard]] bool AncestorMovedBySimulation(const SceneGraphNode& node, const U64 sinceGeneration)
        {
            for (const SceneGraphNode* ancestor = node.parent(); ancestor != nullptr; ancestor = ancestor->parent())
            {
                const RigidBodyComponent* ancestorBody = ancestor->get<RigidBodyComponent>();
                if (ancestorBody != nullptr && ancestorBody->simulationMoveGeneration() > sinceGeneration)
                {
                    return true;
                }
            }
            return false;
        }

        /// Collects broad-phase hits into a reused array, unlike BodyInterface::ActivateBodiesInAABox which allocates per query
        class BodyIDCollector final : public JPH::CollideShapeBodyCollector
        {
        public:
            explicit BodyIDCollector(JPH::BodyIDVector& hits) noexcept
                : _hits(hits)
            {
            }

            void AddHit(const JPH::BodyID& bodyID) override
            {
                _hits.push_back(bodyID);
            }

        private:
            JPH::BodyIDVector& _hits;
        };

        [[nodiscard]] bool SameTransform(const TransformValues& lhs, const TransformValues& rhs) noexcept
        {
            return lhs._translation == rhs._translation &&
                   lhs._orientation == rhs._orientation &&
                   lhs._scale == rhs._scale;
        }
    }

    /// Jolt-specific rigid body. Kept out of the shared headers so JPH::BodyID
    /// does not leak into engine-wide code.
    class PhysicsAssetJolt final : public PhysicsAsset
    {
    public:
        PhysicsAssetJolt(RigidBodyComponent& parent, PhysicsAPIWrapper& metrics, JPH::PhysicsSystem& physicsSystem, JPH::BodyIDVector& wakeScratch, const U64& writeBackGeneration, const JPH::BodyID bodyID, const TransformValues& worldTransform, const BoundingBox& localBounds, JPH::ShapeRefC meshShape) noexcept
            : PhysicsAsset(parent)
            , _localAtSync()
            , _parentWorldAtSync()
            , _meshShape(MOV(meshShape))
            , _shapeBounds(localBounds)
            , _syncedOrientation(worldTransform._orientation)
            , _syncedPosition(worldTransform._translation)
            , _syncedScale(worldTransform._scale)
            , _metrics(&metrics)
            , _physicsSystem(&physicsSystem)
            , _wakeScratch(&wakeScratch)
            , _writeBackGeneration(&writeBackGeneration)
            , _seenGeneration(writeBackGeneration)
            , _bodyID(bodyID)
        {
        }

        ~PhysicsAssetJolt() override
        {
            if (isValid())
            {
                JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
                removeFromWorld(bodyInterface);
                bodyInterface.DestroyBody(_bodyID);
            }
        }

        void physicsCollisionGroup(const PhysicsGroup group) override
        {
            if (!isValid())
            {
                return;
            }

            JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
            _group = group;
            _syncRecorded = false;

            switch (group)
            {
                case PhysicsGroup::GROUP_STATIC:
                case PhysicsGroup::GROUP_IGNORE:
                {
                    // Become static first (deactivates the body), then leave the moving layer
                    bodyInterface.SetMotionType(_bodyID, JPH::EMotionType::Static, JPH::EActivation::DontActivate);
                    bodyInterface.SetObjectLayer(_bodyID, Layers::NON_MOVING);
                    _motionType = JPH::EMotionType::Static;
                } break;
                case PhysicsGroup::GROUP_KINEMATIC:
                {
                    bodyInterface.SetObjectLayer(_bodyID, Layers::MOVING);
                    bodyInterface.SetMotionType(_bodyID, JPH::EMotionType::Kinematic, JPH::EActivation::DontActivate);
                    // SetMotionType keeps velocities; a body leaving Dynamic would keep drifting while the node owns its pose
                    bodyInterface.SetLinearAndAngularVelocity(_bodyID, JPH::Vec3::sZero(), JPH::Vec3::sZero());
                    bodyInterface.SetMotionQuality(_bodyID, JPH::EMotionQuality::Discrete);
                    _motionType = JPH::EMotionType::Kinematic;
                    _poseCacheValid = false;
                } break;
                case PhysicsGroup::GROUP_DYNAMIC:
                case PhysicsGroup::GROUP_RAGDOL:
                case PhysicsGroup::GROUP_VEHICLE:
                {
                    // The node may have moved since the last sync; the simulation owns the body from here on.
                    // Pending values, because the resolved world transform can still be a frame behind here.
                    if (const TransformComponent* tComp = getParent().parentSGN()->get<TransformComponent>())
                    {
                        pushNodeTransform(bodyInterface, JPH::EActivation::DontActivate, PendingWorldTransform(*tComp));
                        recordSyncState(*tComp);
                    }
                    // Ragdoll and vehicle bodies are simulated as plain dynamic bodies for now
                    bodyInterface.SetObjectLayer(_bodyID, Layers::MOVING);
                    bodyInterface.SetMotionType(_bodyID, JPH::EMotionType::Dynamic, JPH::EActivation::Activate);
                    // Continuous collision, so fast small bodies cannot tunnel through thin colliders such as quads
                    bodyInterface.SetMotionQuality(_bodyID, JPH::EMotionQuality::LinearCast);
                    _motionType = JPH::EMotionType::Dynamic;
                    _poseCacheValid = false;
                } break;
                default:
                case PhysicsGroup::GROUP_COUNT:
                    break;
            }

            updateWorldMembership(bodyInterface);
        }

        void syncShapeFromSceneNode() override
        {
            // Ignored bodies and bodies of an inactive scene are refreshed when they rejoin the world
            if (!isValid() || _group == PhysicsGroup::GROUP_IGNORE || !_sceneActive)
            {
                return;
            }

            const TransformComponent* tComp = getParent().parentSGN()->get<TransformComponent>();
            if (tComp == nullptr)
            {
                return;
            }

            JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
            // Pending values: the resolved world transform can be a tick behind at frame start
            pushNodeShape(bodyInterface, PendingWorldTransform(*tComp)._scale);
            updateWorldMembership(bodyInterface);
        }

        void syncPoseFromSceneNode(const U64 simulatedStepUS) override
        {
            if (!isValid() || _group == PhysicsGroup::GROUP_IGNORE || !_inWorld)
            {
                return;
            }

            TransformComponent* tComp = getParent().parentSGN()->get<TransformComponent>();
            if (tComp == nullptr)
            {
                return;
            }

            JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
            const TransformValues nodeWorld = PendingWorldTransform(*tComp);

            if (_motionType == JPH::EMotionType::Dynamic)
            {
                pushNodeEditToDynamicBody(bodyInterface, *tComp, nodeWorld);
            }
            else if (_motionType == JPH::EMotionType::Kinematic && simulatedStepUS > 0u)
            {
                bodyInterface.MoveKinematic(_bodyID, toJoltVec3(nodeWorld._translation), toJoltQuat(nodeWorld._orientation),
                                            Time::MicrosecondsToSeconds<F32>(simulatedStepUS));
                _poseCacheValid = false;
            }
            else
            {
                if (_motionType == JPH::EMotionType::Kinematic)
                {
                    bodyInterface.SetLinearAndAngularVelocity(_bodyID, JPH::Vec3::sZero(), JPH::Vec3::sZero());
                }
                pushNodeTransform(bodyInterface, _motionType == JPH::EMotionType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate, nodeWorld);
            }
        }

        [[nodiscard]] U64 simulationMoveGeneration() const noexcept override
        {
            return _movedGeneration;
        }

        void sceneActive(const bool state) override
        {
            if (!isValid() || _sceneActive == state)
            {
                return;
            }

            _sceneActive = state;
            updateWorldMembership(_physicsSystem->GetBodyInterface());
        }

        /// Copies the simulated pose into the node unless the node was edited after this tick's sync,
        /// in which case the edit wins and the next sync moves the body to it. Runs parents first, so an ancestor
        /// written back in this pass already carries the current generation.
        void writeBack(const JPH::BodyInterface& bodyInterface)
        {
            const bool ancestorSimulated = AncestorMovedBySimulation(*getParent().parentSGN(), _seenGeneration);

            TransformComponent* tComp = getParent().parentSGN()->get<TransformComponent>();
            if (tComp == nullptr)
            {
                return;
            }

            if (!_syncRecorded)
            {
                if (writeBodyPoseToNode(bodyInterface, *tComp))
                {
                    _movedGeneration = *_writeBackGeneration;
                }
                return;
            }

            const TransformValues localNow = PendingLocalTransform(*tComp);
            if (!(localNow._translation == _localAtSync._translation) ||
                !(localNow._orientation == _localAtSync._orientation))
            {
                _metrics->noteWriteBackSkippedEdit();
                _metrics->noteWriteBackSkippedLocal();
                return;
            }

            if (!ancestorSimulated && !SameTransform(pendingParentWorld(), _parentWorldAtSync))
            {
                _metrics->noteWriteBackSkippedEdit();
                _metrics->noteWriteBackSkippedParent();
                return;
            }

            if (writeBodyPoseToNode(bodyInterface, *tComp))
            {
                _movedGeneration = *_writeBackGeneration;
            }
        }

        [[nodiscard]] bool isValid() const noexcept { return _physicsSystem != nullptr && !_bodyID.IsInvalid(); }
        [[nodiscard]] bool isInWorld() const noexcept override { return isValid() && _inWorld; }

    private:
        [[nodiscard]] TransformValues pendingParentWorld() const
        {
            if (const SceneGraphNode* parentNode = getParent().parentSGN()->parent())
            {
                if (const TransformComponent* parentComp = parentNode->get<TransformComponent>())
                {
                    return PendingWorldTransform(*parentComp);
                }
            }
            return TransformValues{};
        }

        /// What the physics side last saw of (or wrote to) the node, so later scene edits can be told apart
        void recordSyncState(const TransformComponent& tComp)
        {
            _localAtSync = PendingLocalTransform(tComp);
            _parentWorldAtSync = pendingParentWorld();
            _syncRecorded = true;
        }

        /// Converts the body's world pose into the node's local space against the parent's pending world transform
        /// (the inverse of ComposeWorldTransform, so the rotation mode is honoured). Scale is left untouched, which
        /// keeps pushNodeShape from treating the write as an edit.
        bool writeBodyPoseToNode(const JPH::BodyInterface& bodyInterface, TransformComponent& tComp)
        {
            JPH::RVec3 bodyPosition;
            JPH::Quat bodyRotation;
            bodyInterface.GetPositionAndRotation(_bodyID, bodyPosition, bodyRotation);

            const TransformValues bodyWorld
            {
                ._orientation = fromJoltQuat(bodyRotation),
                ._translation = fromJoltVec3(bodyPosition),
                ._scale = tComp.getWorldScale()
            };

            const TransformValues parentWorld = pendingParentWorld();
            const bool hasParent = getParent().parentSGN()->parent() != nullptr;

            TransformValues local;
            if (!TryReparentTransform(bodyWorld,
                                      nullptr,
                                      hasParent ? &parentWorld : nullptr,
                                      tComp.rotationMode() == TransformComponent::RotationMode::LOCAL,
                                      local))
            {
                _metrics->noteWriteBackReparentFail();
                return false;
            }

            tComp.setPosition(local._translation);
            tComp.setRotation(local._orientation);
            recordSyncState(tComp);
            _metrics->noteWriteBackApplied();
            return true;
        }

        /// The body belongs in the world unless it is ignored, its node is too small for a collider, or its scene is inactive
        void updateWorldMembership(JPH::BodyInterface& bodyInterface)
        {
            const bool wanted = _group != PhysicsGroup::GROUP_IGNORE && !_shapeSuspended && _sceneActive;
            if (wanted == _inWorld)
            {
                return;
            }

            if (!wanted)
            {
                removeFromWorld(bodyInterface);
                return;
            }

            // Sync skips bodies outside the world, so bring the collider up to date before it rejoins
            if (const TransformComponent* tComp = getParent().parentSGN()->get<TransformComponent>())
            {
                const TransformValues nodeWorld = PendingWorldTransform(*tComp);
                pushNodeShape(bodyInterface, nodeWorld._scale);
                if (_shapeSuspended)
                {
                    return;
                }
                pushNodeTransform(bodyInterface, JPH::EActivation::DontActivate, nodeWorld);
            }

            bodyInterface.AddBody(_bodyID, _motionType == JPH::EMotionType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
            _inWorld = true;
            wakeBodiesTouchingAddedStatic(bodyInterface);
        }

        void removeFromWorld(JPH::BodyInterface& bodyInterface)
        {
            if (!_inWorld)
            {
                return;
            }

            const JPH::AABox previousBounds = worldBounds(bodyInterface);
            bodyInterface.RemoveBody(_bodyID);
            _inWorld = false;

            // Bodies sleeping on this one lost their support
            wakeBodiesAround(bodyInterface, previousBounds);
        }

        void pushNodeTransform(JPH::BodyInterface& bodyInterface, const JPH::EActivation activation, const TransformValues& world)
        {
            const float3& worldPosition = world._translation;
            const quatf& worldOrientation = world._orientation;
            if (_poseCacheValid && worldPosition == _syncedPosition && worldOrientation == _syncedOrientation)
            {
                return;
            }

            const JPH::AABox previousBounds = worldBounds(bodyInterface);
            bodyInterface.SetPositionAndRotation(_bodyID, toJoltVec3(worldPosition), toJoltQuat(worldOrientation), activation);
            _syncedPosition = worldPosition;
            _syncedOrientation = worldOrientation;
            // The simulation moves dynamic bodies, so the cache only describes bodies the node drives
            _poseCacheValid = _motionType != JPH::EMotionType::Dynamic;
            wakeBodiesTouchingStaticChange(bodyInterface, previousBounds);
        }

        [[nodiscard]] JPH::AABox worldBounds(const JPH::BodyInterface& bodyInterface) const
        {
            return bodyInterface.GetTransformedShape(_bodyID).GetWorldSpaceBounds();
        }

        void wakeBodiesAround(JPH::BodyInterface& bodyInterface, JPH::AABox bounds) const
        {
            if (!bounds.IsValid())
            {
                return;
            }

            // Resting contacts sit just outside the bounds, within the collision margin
            constexpr F32 contactPadding = 0.05f;
            bounds.ExpandBy(JPH::Vec3::sReplicate(contactPadding));

            _wakeScratch->clear();
            BodyIDCollector collector(*_wakeScratch);
            _physicsSystem->GetBroadPhaseQuery().CollideAABox(bounds,
                                                              collector,
                                                              _physicsSystem->GetDefaultBroadPhaseLayerFilter(Layers::NON_MOVING),
                                                              _physicsSystem->GetDefaultLayerFilter(Layers::NON_MOVING));
            if (!_wakeScratch->empty())
            {
                bodyInterface.ActivateBodies(_wakeScratch->data(), to_I32(_wakeScratch->size()));
            }
        }

        /// Jolt does not wake sleeping bodies resting on a static body that is moved or reshaped,
        /// so wake every moving body around both the old and the new bounds
        void wakeBodiesTouchingStaticChange(JPH::BodyInterface& bodyInterface, const JPH::AABox& previousBounds) const
        {
            if (_motionType != JPH::EMotionType::Static || !_inWorld)
            {
                return;
            }

            JPH::AABox affectedBounds = previousBounds;
            affectedBounds.Encapsulate(worldBounds(bodyInterface));
            wakeBodiesAround(bodyInterface, affectedBounds);
        }

    public:
        /// Jolt does not wake sleeping bodies a newly added static body now overlaps or should support
        void wakeBodiesTouchingAddedStatic(JPH::BodyInterface& bodyInterface) const
        {
            if (_motionType == JPH::EMotionType::Static && _inWorld)
            {
                wakeBodiesAround(bodyInterface, worldBounds(bodyInterface));
            }
        }

    private:

        /// Write-back keeps an awake body and its node in agreement, so a mismatch here means the node, a scene
        /// parent, or a simulated ancestor moved since. A node or scene edit wins: the body is teleported and woken,
        /// which also covers sleeping bodies that write-back never visits. Motion of a simulated ancestor is not an
        /// edit: the body stays and the node is re-based onto it instead.
        void pushNodeEditToDynamicBody(JPH::BodyInterface& bodyInterface, TransformComponent& tComp, const TransformValues& nodeWorld)
        {
            constexpr F32 rotationTolerance = 1e-5f;

            const U64 previouslySeenGeneration = _seenGeneration;
            _seenGeneration = *_writeBackGeneration;

            // An authored local change wins outright: the tolerance below only absorbs float round-trip noise and would
            // swallow small edits far from the origin
            const TransformValues localNow = PendingLocalTransform(tComp);
            const bool localEdited = _syncRecorded &&
                                     (!(localNow._translation == _localAtSync._translation) ||
                                      !(localNow._orientation == _localAtSync._orientation));
            if (!localEdited)
            {
                JPH::RVec3 bodyPosition;
                JPH::Quat bodyRotation;
                bodyInterface.GetPositionAndRotation(_bodyID, bodyPosition, bodyRotation);
                const float3 bodyWorldPosition = fromJoltVec3(bodyPosition);

                if (IsSamePose(nodeWorld._translation, nodeWorld._orientation,
                               bodyWorldPosition, fromJoltQuat(bodyRotation),
                               PositionTolerance(bodyWorldPosition), rotationTolerance))
                {
                    recordSyncState(tComp);
                    _metrics->noteSyncMatched();
                    return;
                }

                if (AncestorMovedBySimulation(*getParent().parentSGN(), previouslySeenGeneration))
                {
                    writeBodyPoseToNode(bodyInterface, tComp);
                    _metrics->noteSyncRebased();
                    return;
                }
            }

            bodyInterface.SetPositionAndRotation(_bodyID, toJoltVec3(nodeWorld._translation), toJoltQuat(nodeWorld._orientation), JPH::EActivation::Activate);
            recordSyncState(tComp);
            _metrics->noteSyncTeleported();
        }

        /// Rebuilds the collider when the node's world scale or its primitive's local bounds change.
        /// A degenerate result suspends the body (see updateWorldMembership) instead of keeping a stale collider.
        void pushNodeShape(JPH::BodyInterface& bodyInterface, const float3& worldScale)
        {
            const SceneGraphNode* node = getParent().parentSGN();
            const BoundingBox localBounds = node->getNode().getBounds();
            if (worldScale == _syncedScale && localBounds == _shapeBounds)
            {
                return;
            }

            // Recorded even when no shape can be built, so a degenerate node is not retried every frame
            _syncedScale = worldScale;
            _shapeBounds = localBounds;

            const JPH::ShapeRefC shape = _meshShape != nullptr
                ? ScaleStaticMesh(*_meshShape.GetPtr(), worldScale)
                : CreateShapeForNode(*node, localBounds, worldScale);
            _shapeSuspended = shape == nullptr;
            if (_shapeSuspended)
            {
                return;
            }

            const JPH::AABox previousBounds = worldBounds(bodyInterface);
            const bool activate = _inWorld && _motionType != JPH::EMotionType::Static;
            bodyInterface.SetShape(_bodyID, shape.GetPtr(), true, activate ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
            wakeBodiesTouchingStaticChange(bodyInterface, previousBounds);
        }

    private:
        TransformValues _localAtSync;
        TransformValues _parentWorldAtSync;
        JPH::ShapeRefC _meshShape;
        BoundingBox _shapeBounds;
        quatf _syncedOrientation;
        float3 _syncedPosition;
        float3 _syncedScale;
        PhysicsAPIWrapper* _metrics = nullptr;
        JPH::PhysicsSystem* _physicsSystem = nullptr;
        JPH::BodyIDVector* _wakeScratch = nullptr;
        const U64* _writeBackGeneration = nullptr;
        /// Write-back generation in which the simulation last moved this node
        U64 _movedGeneration = 0u;
        /// Write-back generation current at this body's last sync; ancestors moved after it explain inherited motion
        U64 _seenGeneration = 0u;
        JPH::BodyID _bodyID;
        PhysicsGroup _group = PhysicsGroup::GROUP_STATIC;
        JPH::EMotionType _motionType = JPH::EMotionType::Static;
        bool _inWorld = true;
        bool _sceneActive = true;
        bool _shapeSuspended = false;
        bool _poseCacheValid = true;
        bool _syncRecorded = false;
    };

    PhysicsJolt::PhysicsJolt( PlatformContext& context )
        : PhysicsAPIWrapper(context)
    {
    }

    PhysicsJolt::~PhysicsJolt() = default;

    ErrorCode PhysicsJolt::initPhysicsAPI( [[maybe_unused]] const F32 simSpeed )
    {
        JPH::Trace = TraceImpl;
        JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = AssertFailedImpl);

        JPH::RegisterDefaultAllocator();

        // Create a factory, this class is responsible for creating instances of classes based on their name or hash and is mainly used for deserialization of saved data.
        // It is not directly used in this example but still required.
        _factory = std::make_unique<JPH::Factory>();
        JPH::Factory::sInstance = _factory.get();

        JPH::RegisterTypes();

        Configuration::Physics& physicsConfig = context().config().physics;
        _maxBodies = ClampCapacity("maxBodies", physicsConfig.maxBodies);
        _maxBodyPairs = ClampCapacity("maxBodyPairs", physicsConfig.maxBodyPairs);
        _maxContactConstraints = ClampCapacity("maxContactConstraints", physicsConfig.maxContactConstraints);
        _tempAllocatorMiB = 10u;
        _allocator = std::make_unique<JPH::TempAllocatorImpl>(Bytes::Mega(_tempAllocatorMiB));

        // hardware_concurrency() may return 0; never underflow the worker count.
        const U32 hwThreads = std::max(2u, std::thread::hardware_concurrency());
        _threadPool = std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs,
                                                                 JPH::cMaxPhysicsBarriers,
                                                                 to_I32(hwThreads - 1u));

        _physicsSystem = std::make_unique<JPH::PhysicsSystem>();

        _physicsSystem->Init(_maxBodies, cNumBodyMutexes, _maxBodyPairs, _maxContactConstraints, broad_phase_layer_interface, object_vs_broadphase_layer_filter, object_vs_object_layer_filter);

        _physicsSystem->SetBodyActivationListener(&body_activation_listener);

        _physicsSystem->SetContactListener(&contact_listener);

        // Per-scene settings replace this default as each scene becomes active
        applySceneSettings(PhysicsSceneSettings{});

        return ErrorCode::NO_ERR;
    }

    void PhysicsJolt::applySceneSettings(const PhysicsSceneSettings& settings)
    {
        if (_physicsSystem == nullptr)
        {
            return;
        }

        _sceneSettings = SanitizePhysicsSceneSettings(settings);

        _physicsSystem->SetGravity(JPH::Vec3(_sceneSettings._gravity.x, _sceneSettings._gravity.y, _sceneSettings._gravity.z));

        JPH::PhysicsSettings joltSettings = _physicsSystem->GetPhysicsSettings();
        joltSettings.mNumVelocitySteps = _sceneSettings._velocitySteps;
        joltSettings.mNumPositionSteps = _sceneSettings._positionSteps;
        _physicsSystem->SetPhysicsSettings(joltSettings);
    }

    bool PhysicsJolt::closePhysicsAPI()
    {
        _debugRenderer.reset();
        _physicsSystem.reset();
        _threadPool.reset();
        _allocator.reset();
        JPH::UnregisterTypes();
        _factory.reset();
        JPH::Factory::sInstance = nullptr;
        _capacityWarned = false;

        return true;
    }

    /// Process results
    void PhysicsJolt::frameStartedInternal(const U64 deltaTimeGameUS )
    {
        const F32 deltaTimeSec = Time::MicrosecondsToSeconds<F32>(deltaTimeGameUS);
        const I32 collisionSteps = CollisionStepsFor(deltaTimeSec, _sceneSettings._collisionStepsPerSecond);

        // Rebuilding the broad phase tree is only worthwhile after bodies were added
        if (_broadPhaseDirty)
        {
            _physicsSystem->OptimizeBroadPhase();
            _broadPhaseDirty = false;
        }

        _physicsSystem->Update(deltaTimeSec, collisionSteps, _allocator.get(), _threadPool.get());
    }

    void PhysicsJolt::frameEndedInternal([[maybe_unused]] const U64 deltaTimeGameUS )
    {
        if (_physicsSystem == nullptr)
        {
            return;
        }

        ++_writeBackGeneration;

        _physicsSystem->GetActiveBodies(JPH::EBodyType::RigidBody, _activeBodies);

        // Bodies active last tick but not now went to sleep during this step; their final pose still needs writing
        _writeBackBodies = _activeBodies;
        _writeBackBodies.insert(_writeBackBodies.end(), _previousActiveBodies.begin(), _previousActiveBodies.end());
        std::sort(_writeBackBodies.begin(), _writeBackBodies.end());
        _writeBackBodies.erase(std::unique(_writeBackBodies.begin(), _writeBackBodies.end()), _writeBackBodies.end());
        std::swap(_previousActiveBodies, _activeBodies);

        // The simulation step has completed by now, so nothing else touches the bodies
        const JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterfaceNoLock();

        _writeBackOrder.clear();
        for (const JPH::BodyID& bodyID : _writeBackBodies)
        {
            // Only the simulation owns dynamic bodies; kinematic and the rest are deferred
            if (bodyInterface.GetMotionType(bodyID) != JPH::EMotionType::Dynamic)
            {
                continue;
            }

            auto* asset = reinterpret_cast<PhysicsAssetJolt*>(bodyInterface.GetUserData(bodyID));
            if (asset == nullptr || !asset->isValid())
            {
                continue;
            }

            _writeBackOrder.push_back({ asset, bodyID, SceneDepth(*asset->getParent().parentSGN()) });
        }

        // Parents first, so each child converts against its parent's already written-back pose.
        // The body ID tie-break keeps the order deterministic without stable_sort's temporary buffer.
        std::sort(_writeBackOrder.begin(), _writeBackOrder.end(), [](const WriteBackEntry& lhs, const WriteBackEntry& rhs) noexcept
        {
            return lhs._depth != rhs._depth ? lhs._depth < rhs._depth : lhs._bodyID < rhs._bodyID;
        });

        for (const WriteBackEntry& entry : _writeBackOrder)
        {
            static_cast<PhysicsAssetJolt*>(entry._asset)->writeBack(bodyInterface);
        }
    }

    void PhysicsJolt::idle()
    {
    }

    bool PhysicsJolt::initPhysicsScene([[maybe_unused]] Scene& scene )
    {
       return true;
    }

    bool PhysicsJolt::destroyPhysicsScene([[maybe_unused]] const Scene& scene )
    {
        return true;
    }

    PhysicsBodyCounts PhysicsJolt::bodyCounts() const
    {
        if (_physicsSystem == nullptr)
        {
            return {};
        }

        return PhysicsBodyCounts
        {
            ._bodies = _physicsSystem->GetNumBodies(),
            ._activeBodies = _physicsSystem->GetNumActiveBodies(JPH::EBodyType::RigidBody),
            ._bodyCap = _maxBodies,
            ._pairCap = _maxBodyPairs,
            ._contactCap = _maxContactConstraints,
            ._tempAllocatorMiB = _tempAllocatorMiB
        };
    }

    void PhysicsJolt::debugDraw(const float3& cameraPosition, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut)
    {
        if (_physicsSystem == nullptr)
        {
            return;
        }
        if (!_debugRenderer)
        {
            _debugRenderer = std::make_unique<JoltDebugRenderer>(context().gfx());
        }
        _debugRenderer->draw(*_physicsSystem, cameraPosition, bufferInOut, memCmdInOut);
    }

    bool PhysicsJolt::supportsRigidActor(const SceneGraphNode* node) const
    {
        if (node == nullptr)
        {
            return false;
        }

        switch (node->handle()._type)
        {
            case SceneNodeType::TYPE_SPHERE_3D:
            case SceneNodeType::TYPE_BOX_3D:
            case SceneNodeType::TYPE_QUAD_3D:
                return true;
            case SceneNodeType::TYPE_SUBMESH:
            {
                const auto* body = node->get<RigidBodyComponent>();
                const auto& mesh = node->getNode<SubMesh>();
                return body != nullptr && body->staticMeshColliderEnabled() &&
                       body->physicsCollisionGroup() == PhysicsGroup::GROUP_STATIC &&
                       mesh.boneCount() == 0u && node->instanceCount() == 1u &&
                       !RigidBodyComponent::Attorney::meshGeometryRejected(*body);
            }
            default:
                return false;
        }
    }

    PhysicsAsset* PhysicsJolt::createRigidActor(SceneGraphNode* node, RigidBodyComponent& parentComp )
    {
        if (!supportsRigidActor(node) || _physicsSystem == nullptr)
        {
            return nullptr;
        }

        // Checked before any shape is built, so nodes past the capacity cost no allocations while they wait
        if (_physicsSystem->GetNumBodies() >= _physicsSystem->GetMaxBodies())
        {
            if (!_capacityWarned)
            {
                Console::warnfn("PhysicsJolt: body capacity [ {} ] reached; [ {} ] and further nodes get no collider until bodies are freed",
                                _physicsSystem->GetMaxBodies(), node->name().c_str());
                _capacityWarned = true;
            }
            return nullptr;
        }
        // Re-armed once there is room again, so the next time the capacity is reached is logged too
        _capacityWarned = false;

        const TransformComponent* tComp = node->get<TransformComponent>();
        if (tComp == nullptr)
        {
            return nullptr;
        }

        // Bodies are created at frame start, possibly before TransformSystem has resolved this node's
        // world transform for the first time, so compose it from the pending local values instead
        const TransformValues worldTransform = PendingWorldTransform(*tComp);
        const BoundingBox localBounds = node->getNode().getBounds();

        const bool staticMesh = node->handle()._type == SceneNodeType::TYPE_SUBMESH;
        JPH::ShapeRefC meshShape;
        JPH::ShapeRefC shape;
        if (staticMesh)
        {
            const float3& scale = worldTransform._scale;
            if (!IsFinite(scale) || JPH::ScaleHelpers::IsZeroScale(JPH::Vec3(scale.x, scale.y, scale.z)))
            {
                return nullptr;
            }
            meshShape = CookStaticMesh(node->getNode<SubMesh>());
            if (meshShape == nullptr)
            {
                Console::warnfn("PhysicsJolt: invalid collision mesh on submesh [ {} ]", node->name().c_str());
                RigidBodyComponent::Attorney::rejectMeshGeometry(parentComp);
                return nullptr;
            }
            shape = ScaleStaticMesh(*meshShape.GetPtr(), scale);
        }
        else
        {
            shape = CreateShapeForNode(*node, localBounds, worldTransform._scale);
        }
        if (shape == nullptr)
        {
            return nullptr;
        }

        JPH::BodyCreationSettings settings(shape.GetPtr(),
                                           toJoltVec3(worldTransform._translation),
                                           toJoltQuat(worldTransform._orientation),
                                           JPH::EMotionType::Static,
                                           Layers::NON_MOVING);
        // Static bodies keep mass properties around so they can be switched to dynamic later
        settings.mAllowDynamicOrKinematic = !staticMesh;

        JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
        const JPH::BodyID bodyID = bodyInterface.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (bodyID.IsInvalid())
        {
            return nullptr;
        }

        _broadPhaseDirty = true;

        auto* asset = new PhysicsAssetJolt(parentComp, *this, *_physicsSystem, _wakeScratch, _writeBackGeneration, bodyID, worldTransform, localBounds, MOV(meshShape));
        bodyInterface.SetUserData(bodyID, reinterpret_cast<JPH::uint64>(asset));
        asset->physicsCollisionGroup(parentComp.physicsCollisionGroup());
        asset->wakeBodiesTouchingAddedStatic(bodyInterface);

        return asset;
    }

    PhysicsQueryStatus PhysicsJolt::intersect(const Ray& intersectionRay, const float2 range, vector<SGNRayResult>& intersectionsOut, PhysicsRayQueryScratch& scratch ) const
    {
        intersectionsOut.clear();
        JoltRayQueryScratch& storage = RayQueryStorage<JoltRayQueryScratch>(scratch);
        storage._rayHits.clear();
        storage._originBodies.clear();
        if (_physicsSystem == nullptr)
        {
            return PhysicsQueryStatus::UNAVAILABLE;
        }

        CastRay(*_physicsSystem, intersectionRay, range, storage, [&](const JPH::BodyID& bodyID, const RayResult& hit)
        {
            const JPH::BodyLockRead lock(_physicsSystem->GetBodyLockInterface(), bodyID);
            if (!lock.Succeeded())
            {
                return;
            }
            const auto* asset = reinterpret_cast<const PhysicsAssetJolt*>(lock.GetBody().GetUserData());
            if (asset == nullptr || !asset->isInWorld())
            {
                return;
            }
            const SceneGraphNode* node = asset->getParent().parentSGN();
            if (node != nullptr)
            {
                intersectionsOut.push_back({ node->getGUID(), hit.dist, hit.inside, node->name().c_str() });
            }
        });
        return PhysicsQueryStatus::EXECUTED;
    }

#if defined(ENABLE_UNIT_TESTING)
    bool PhysicsJoltRayTestAccess::intersectSpheres(PhysicsJolt& backend, const vector<float3>& centers, const F32 radius,
                                                    const Ray& ray, const float2 range, PhysicsRayQueryScratch& scratch,
                                                    vector<SGNRayResult>& hitsOut)
    {
        hitsOut.clear();
        JoltRayQueryScratch& storage = PhysicsJolt::RayQueryStorage<JoltRayQueryScratch>(scratch);
        if (backend._physicsSystem == nullptr || radius <= 0.f)
        {
            storage._rayHits.clear();
            storage._originBodies.clear();
            return false;
        }

        JPH::BodyInterface& bodies = backend._physicsSystem->GetBodyInterface();
        const JPH::ShapeRefC shape = new JPH::SphereShape(radius);
        vector<JPH::BodyID> bodyIDs;
        SCOPE_EXIT
        {
            for (const JPH::BodyID bodyID : bodyIDs)
            {
                bodies.RemoveBody(bodyID);
                bodies.DestroyBody(bodyID);
            }
        };
        for (const float3& center : centers)
        {
            const JPH::BodyCreationSettings settings(shape.GetPtr(), toJoltVec3(center), JPH::Quat::sIdentity(),
                                                      JPH::EMotionType::Static, Layers::NON_MOVING);
            const JPH::BodyID bodyID = bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
            if (bodyID.IsInvalid())
            {
                return false;
            }
            bodyIDs.push_back(bodyID);
        }

        CastRay(*backend._physicsSystem, ray, range, storage, [&](const JPH::BodyID& hitID, const RayResult& hit)
        {
            const auto it = std::find(bodyIDs.begin(), bodyIDs.end(), hitID);
            if (it != bodyIDs.end())
            {
                hitsOut.push_back({ to_I64(it - bodyIDs.begin()), hit.dist, hit.inside, nullptr });
            }
        });
        return true;
    }

    bool PhysicsJoltRayTestAccess::intersectSphere(PhysicsJolt& backend, const float3& center, const F32 radius,
                                                   const Ray& ray, const float2 range, PhysicsRayQueryScratch& scratch,
                                                   RayResult& result)
    {
        result = {};
        vector<SGNRayResult> hits;
        if (!intersectSpheres(backend, { center }, radius, ray, range, scratch, hits))
        {
            return false;
        }
        for (const SGNRayResult& hit : hits)
        {
            if (!result.hit || hit.dist < result.dist)
            {
                result = RayResult{ true, hit.inside, hit.dist };
            }
        }
        return true;
    }

    bool PhysicsJoltRayTestAccess::intersectPartitionedMesh(PhysicsJolt& backend, const Ray& ray, RayResult& result, F32& restingHeight)
    {
        const vector<VertexBuffer::Vertex> vertices
        {
            { ._position = { 0.f, 0.f, 0.f } },
            { ._position = { 0.f, 0.f, 2.f } },
            { ._position = { 2.f, 0.f, 0.f } },
            { ._position = { 2.f, 0.f, 2.f } }
        };
        const vector<U32> indices{ 1u, 3u, 2u, 0u, 1u, 2u };
        const JPH::ShapeRefC mesh = CookStaticMesh(vertices, indices, 3u, 3u);
        if (mesh == nullptr)
        {
            return false;
        }
        const JPH::ShapeRefC shape = ScaleStaticMesh(*mesh.GetPtr(), { -2.f, 1.f, 3.f });
        if (shape == nullptr)
        {
            return false;
        }

        const JPH::BodyCreationSettings settings(shape.GetPtr(), JPH::RVec3(10.f, 4.f, 10.f),
                                                 JPH::Quat::sRotation(JPH::Vec3::sAxisY(), JPH::JPH_PI / 2.f),
                                                 JPH::EMotionType::Static, Layers::NON_MOVING);
        auto& bodies = backend._physicsSystem->GetBodyInterface();
        const JPH::BodyID id = bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (id.IsInvalid())
        {
            return false;
        }
        SCOPE_EXIT
        {
            bodies.RemoveBody(id);
            bodies.DestroyBody(id);
        };

        result = {};
        JoltRayQueryScratch storage;
        CastRay(*backend._physicsSystem, ray, { 0.f, 10.f }, storage,
                      [&](const JPH::BodyID hitID, const RayResult& hit)
        {
            if (hitID == id)
            {
                result = hit;
            }
        });

        const JPH::ShapeRefC sphere = new JPH::SphereShape(0.25f);
        const JPH::BodyCreationSettings falling(sphere.GetPtr(), toJoltVec3(ray._origin.xyz),
                                                JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, Layers::MOVING);
        const JPH::BodyID fallingID = bodies.CreateAndAddBody(falling, JPH::EActivation::Activate);
        if (fallingID.IsInvalid())
        {
            return false;
        }
        SCOPE_EXIT
        {
            bodies.RemoveBody(fallingID);
            bodies.DestroyBody(fallingID);
        };

        for (U32 tick = 0u; tick < 120u; ++tick)
        {
            backend.frameStartedInternal(16'666u);
        }
        restingHeight = to_F32(bodies.GetPosition(fallingID).GetY());
        return true;
    }

    PhysicsJoltRayTestAccess::ScratchStats PhysicsJoltRayTestAccess::scratchStats([[maybe_unused]] PhysicsJolt& backend, PhysicsRayQueryScratch& scratch)
    {
        const JoltRayQueryScratch& storage = PhysicsJolt::RayQueryStorage<JoltRayQueryScratch>(scratch);
        return ScratchStats
        {
            storage._rayHits.data(), storage._rayHits.size(), storage._rayHits.capacity(),
            storage._originBodies.data(), storage._originBodies.size(), storage._originBodies.capacity()
        };
    }

    PhysicsSceneSettings PhysicsJoltRayTestAccess::worldSettings(PhysicsJolt& backend)
    {
        PhysicsSceneSettings settings = backend._sceneSettings;
        if (backend._physicsSystem != nullptr)
        {
            const JPH::Vec3 gravity = backend._physicsSystem->GetGravity();
            settings._gravity = float3{ gravity.GetX(), gravity.GetY(), gravity.GetZ() };
            const JPH::PhysicsSettings joltSettings = backend._physicsSystem->GetPhysicsSettings();
            settings._velocitySteps = to_U32(joltSettings.mNumVelocitySteps);
            settings._positionSteps = to_U32(joltSettings.mNumPositionSteps);
        }
        return settings;
    }

    F32 PhysicsJoltRayTestAccess::stepFallingSphereVelocityY(PhysicsJolt& backend, const U64 simulatedStepUS)
    {
        if (backend._physicsSystem == nullptr)
        {
            return 0.f;
        }

        JPH::BodyInterface& bodies = backend._physicsSystem->GetBodyInterface();
        const JPH::ShapeRefC shape = new JPH::SphereShape(0.5f);
        const JPH::BodyCreationSettings settings(shape.GetPtr(), JPH::RVec3::sZero(), JPH::Quat::sIdentity(),
                                                  JPH::EMotionType::Dynamic, Layers::MOVING);
        const JPH::BodyID bodyID = bodies.CreateAndAddBody(settings, JPH::EActivation::Activate);
        if (bodyID.IsInvalid())
        {
            return 0.f;
        }
        SCOPE_EXIT
        {
            bodies.RemoveBody(bodyID);
            bodies.DestroyBody(bodyID);
        };

        backend.frameStartedInternal(simulatedStepUS);
        return bodies.GetLinearVelocity(bodyID).GetY();
    }
#endif

};
