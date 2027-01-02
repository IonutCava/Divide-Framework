#include "Headers/Jolt.h"
#include "Headers/JoltLayers.h"
#include "Headers/JoltRagdoll.h"
#include "Headers/JoltRayTest.h"
#include "ECS/Components/Headers/BoundsComponent.h"

#include "Physics/Headers/PXDevice.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Platform/Headers/PlatformRuntime.h"

// Disable common warnings triggered by Jolt, you can use JPH_SUPPRESS_WARNING_PUSH / JPH_SUPPRESS_WARNING_POP to store and restore the warning state
JPH_SUPPRESS_WARNING_PUSH
#include <Jolt/RegisterTypes.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsUpdateContext.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/ScaleHelpers.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyManager.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Renderer/DebugRendererSimple.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollidePointResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/TransformedShape.h>
#include <Jolt/Physics/StateRecorder.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/ConfigurationString.h>
JPH_SUPPRESS_WARNING_POP

#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Headers/PlatformRuntime.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Graphs/Headers/SceneNode.h"
#include "Physics/Headers/CollisionGeometry.h"
#include "Geometry/Shapes/Headers/Object3DTriangleList.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/CharacterControllerComponent.h"
#include "ECS/Systems/Headers/TransformHierarchy.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Core/Math/Headers/MathVectors.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/IMPrimitive.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Utility/Headers/Localization.h"

#if defined(ENABLE_UNIT_TESTING)
#include <ECS/ComponentManager.h>
#include <ECS/Engine.h>
#include <ECS/EntityManager.h>

namespace
{
    struct TickPoseHarnessEntity final : ECS::Entity<TickPoseHarnessEntity>
    {
    };
}
#endif

static void TraceImpl(const char* inFMT, ...)
{
    va_list list;
    va_start(list, inFMT);
    char buffer[2048];
    vsnprintf(buffer, sizeof(buffer) - 1, inFMT, list);
    va_end(list);

    Divide::Console::printfn( LOCALE_STR( "LOG_PHYSICS_JOLTPHYSICS" ), buffer );
}

#ifdef JPH_ENABLE_ASSERTS

static bool AssertFailedImpl(const char* inExpression, const char* inMessage, const char* inFile, JPH::uint inLine)
{
    DIVIDE_UNEXPECTED_CALL_MSG(Divide::Util::StringFormat("[{}:{}] : ( {} ) - {}", inFile, inLine, inExpression, (inMessage != nullptr ? inMessage : "")).c_str());
}

#endif // JPH_ENABLE_ASSERTS

namespace Divide
{

    namespace
    {
        /// The rigid body component of the body's node asks for the collider to be drawn
        [[nodiscard]] bool ShowsCollider( const JPH::Body& body );
    }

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
            descriptor._shaderProgramHandle = gfx.imShaders()->imOverlayShaderNoTexture();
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

        class ColliderDrawFilter final : public JPH::BodyDrawFilter
        {
        public:
            ColliderDrawFilter( JoltDebugRenderer& renderer, const bool allColliders ) : _renderer( renderer ), _allColliders( allColliders ) {}

            bool ShouldDraw(const JPH::Body& body) const override
            {
                if ( !_allColliders && !ShowsCollider( body ) )
                {
                    return false;
                }

                const JPH::Shape* shape = body.GetShape();
                if (shape->GetSubType() == JPH::EShapeSubType::Scaled)
                {
                    shape = static_cast<const JPH::ScaledShape*>(shape)->GetInnerShape();
                }
                if (shape->GetSubType() == JPH::EShapeSubType::HeightField &&
                    static_cast<const JPH::HeightFieldShape*>(shape)->GetSampleCount() > Config::Physics::MAX_TERRAIN_WIREFRAME_SIDE)
                {
                    _renderer.DrawWireBox(body.GetWorldSpaceBounds(), JPH::Color::sWhite);
                    return false;
                }
                return true;
            }

        private:
            JoltDebugRenderer& _renderer;
            bool _allColliders = false;
        };

        void draw( JPH::PhysicsSystem& physics, const JoltFluidVolumes& fluidVolumes, const float3& cameraPosition, const bool allColliders,
                   GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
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
            const ColliderDrawFilter filter( *this, allColliders );
            physics.DrawBodies(settings, this, &filter);
            fluidVolumes.forEachActive( [this, allColliders]( const float3& min, const float3& max, const bool shown )
            {
                if ( allColliders || shown )
                {
                    DrawWireBox( JPH::AABox( JPH::Vec3( min.x, min.y, min.z ), JPH::Vec3( max.x, max.y, max.z ) ), JPH::Color::sBlue );
                }
            } );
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

    /// Class that determines if two object layers can collide
    class ObjectLayerPairFilterImpl : public JPH::ObjectLayerPairFilter
    {
    public:
        virtual bool ShouldCollide(JPH::ObjectLayer inObject1, JPH::ObjectLayer inObject2) const override
        {
            switch (inObject1)
            {
            case Layers::NON_MOVING:
                return inObject2 != Layers::NON_MOVING;
            case Layers::MOVING:
                return inObject2 != Layers::NON_BLOCKING;
            case Layers::NON_BLOCKING:
                return inObject2 == Layers::NON_MOVING;
            default:
                JPH_ASSERT(false);
                return false;
            }
        }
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
            mObjectToBroadPhase[Layers::NON_BLOCKING] = BroadPhaseLayers::NON_BLOCKING;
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
            case (JPH::BroadPhaseLayer::Type)BroadPhaseLayers::NON_BLOCKING:		return "NON_BLOCKING";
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
                return inLayer2 != BroadPhaseLayers::NON_MOVING;
            case Layers::MOVING:
                return inLayer2 != BroadPhaseLayers::NON_BLOCKING;
            case Layers::NON_BLOCKING:
                return inLayer2 == BroadPhaseLayers::NON_MOVING;
            default:
                JPH_ASSERT(false);
                return false;
            }
        }
    };

    class JoltShapeCache final
    {
    public:
        struct Key
        {
            U64 _hi = 0u;
            U64 _lo = 0u;
            [[nodiscard]] bool operator==(const Key&) const noexcept = default;
        };

        struct Counters
        {
            U32 _cooks = 0u;
            U32 _memoryHits = 0u;
            U32 _diskHits = 0u;
            U32 _diskWrites = 0u;
            U32 _diskRejects = 0u;
        };

        /// Bump when the cooking code or its settings change in a way that alters the cooked shape
        static constexpr U32 COOKING_REVISION = 1u;
        static constexpr U32 FORMAT_VERSION = 1u;

        /// Derives a content-addressed key. The signature covers the cache format, cooking revision and Jolt version and build configuration.
        class KeyBuilder
        {
        public:
            explicit KeyBuilder(const JPH::EShapeSubType subType) noexcept
                : _key{ JPH::HashBytes(&Signature(), sizeof(U64), 0x9E3779B97F4A7C15ull),
                        JPH::HashBytes(&Signature(), sizeof(U64), 0xC2B2AE3D27D4EB4Full) }
            {
                add(&subType, sizeof(subType));
            }

            void add(const void* data, const size_t size) noexcept
            {
                _key._hi = JPH::HashBytes(data, to_U32(size), _key._hi);
                _key._lo = JPH::HashBytes(data, to_U32(size), _key._lo ^ 0xFF51AFD7ED558CCDull);
            }

            [[nodiscard]] Key finish() const noexcept
            {
                return _key;
            }

        private:
            Key _key;
        };

        static const U64& Signature() noexcept
        {
            static const U64 signature = []() noexcept
            {
                const char* configuration = JPH::GetConfigurationString();
                const U64 joltVersion = []() noexcept
                {
                    using namespace JPH;
                    return static_cast<U64>(JPH_VERSION_ID);
                }();
                const U64 fields[]
                {
                    FORMAT_VERSION,
                    COOKING_REVISION,
                    joltVersion,
                    sizeof(JPH::Real),
                    sizeof(void*)
                };
                const U64 configurationHash = JPH::HashBytes(configuration, to_U32(std::strlen(configuration)));
                return JPH::HashBytes(fields, sizeof(fields), configurationHash);
            }();
            return signature;
        }

        void configure(ResourcePath directory, const bool enabled)
        {
            _directory = MOV(directory);
            _enabled = enabled;
        }

        [[nodiscard]] const Counters& counters() const noexcept { return _counters; }
        [[nodiscard]] size_t memoryEntries() const noexcept { return _shapes.size(); }

        /// Entries still referenced by a body keep their shape; the rest can be recooked or restored from disk later
        void releaseUnused()
        {
            vector<Key> unused;
            for (const auto& entry : _shapes)
            {
                if (entry.second->GetRefCount() == 1u)
                {
                    unused.push_back(entry.first);
                }
            }
            for (const Key& key : unused)
            {
                _shapes.erase(key);
            }
        }

        template<typename CookFn>
        [[nodiscard]] JPH::ShapeRefC acquire(const Key& key, const JPH::EShapeSubType expectedSubType, CookFn&& cook, const U32 heightfieldSide = 0u)
        {
            if (!_enabled)
            {
                ++_counters._cooks;
                return cook();
            }

            if (const auto it = _shapes.find(key); it != _shapes.end())
            {
                ++_counters._memoryHits;
                return it->second;
            }

            if (JPH::ShapeRefC restored = restoreFromDisk(key, expectedSubType, heightfieldSide); restored != nullptr)
            {
                ++_counters._diskHits;
                _shapes[key] = restored;
                return restored;
            }

            JPH::ShapeRefC cooked = cook();
            if (cooked == nullptr)
            {
                return cooked;
            }

            ++_counters._cooks;
            _shapes[key] = cooked;
            saveToDisk(key, *cooked.GetPtr());
            return cooked;
        }

    private:
        struct FileHeader
        {
            U32 _magic = 0u;
            U32 _formatVersion = 0u;
            U64 _signature = 0u;
            U64 _keyHi = 0u;
            U64 _keyLo = 0u;
            U64 _payloadSize = 0u;
            U64 _payloadChecksum = 0u;
        };

        static_assert(sizeof(FileHeader) == 48u);
        static_assert(offsetof(FileHeader, _formatVersion) == 4u && offsetof(FileHeader, _payloadChecksum) == 40u);
        static_assert(std::is_trivially_copyable_v<FileHeader>);

        static constexpr U32 FILE_MAGIC = 0x4353484Au;
        static constexpr U64 MAX_PAYLOAD_BYTES = 256ull * 1024ull * 1024ull;

        struct KeyHash
        {
            [[nodiscard]] size_t operator()(const Key& key) const noexcept
            {
                return to_size(key._lo ^ (key._hi * 0x9E3779B97F4A7C15ull));
            }
        };

        class MemoryStreamOut final : public JPH::StreamOut
        {
        public:
            void WriteBytes(const void* data, const size_t size) override
            {
                if (size == 0u || data == nullptr)
                {
                    return;
                }
                const U8* bytes = static_cast<const U8*>(data);
                _bytes.insert(_bytes.end(), bytes, bytes + size);
            }

            [[nodiscard]] bool IsFailed() const override { return false; }
            [[nodiscard]] const vector<U8>& bytes() const noexcept { return _bytes; }

        private:
            vector<U8> _bytes;
        };

        class MemoryStreamIn final : public JPH::StreamIn
        {
        public:
            MemoryStreamIn(const U8* data, const size_t size) noexcept : _data(data), _size(size) {}

            void ReadBytes(void* data, const size_t size) override
            {
                if (_overrun || size > _size - _position)
                {
                    _overrun = true;
                    return;
                }
                if (size == 0u)
                {
                    return;
                }
                if (data == nullptr || _data == nullptr)
                {
                    _overrun = true;
                    return;
                }
                std::memcpy(data, _data + _position, size);
                _position += size;
            }

            [[nodiscard]] bool IsEOF() const override { return _overrun; }
            [[nodiscard]] bool IsFailed() const override { return _overrun; }
            [[nodiscard]] bool fullyConsumed() const noexcept { return !_overrun && _position == _size; }

        private:
            const U8* _data = nullptr;
            size_t _size = 0u;
            size_t _position = 0u;
            bool _overrun = false;
        };

        [[nodiscard]] ResourcePath filePath(const Key& key) const
        {
            char name[48];
            std::snprintf(name, sizeof(name), "%016llx%016llx.jshape",
                          static_cast<unsigned long long>(key._hi), static_cast<unsigned long long>(key._lo));
            return _directory / name;
        }

        JPH::ShapeRefC rejectFile(const ResourcePath& path, const char* reason)
        {
            ++_counters._diskRejects;
            Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_IGNORING_COLLISION_SHAPE_CACHE_FILE" ),
                            path.fileSystemPath().filename().string().c_str(), reason);
            return {};
        }

        JPH::ShapeRefC restoreFromDisk(const Key& key, const JPH::EShapeSubType expectedSubType, const U32 heightfieldSide)
        {
            if (_directory.empty())
            {
                return {};
            }

            const ResourcePath path = filePath(key);
            U64 cacheFileSize = 0u;
            if (fileSize(path, cacheFileSize) != FileError::NONE)
            {
                return {};
            }
            if (cacheFileSize < sizeof(FileHeader))
            {
                return rejectFile(path, "file is truncated");
            }

            FILE* file = std::fopen(path.string().c_str(), "rb");
            if (file == nullptr)
            {
                return {};
            }
            SCOPE_EXIT { std::fclose(file); };

            FileHeader header;
            if (std::fread(&header, sizeof(header), 1u, file) != 1u)
            {
                return rejectFile(path, "header could not be read");
            }
            if (header._magic != FILE_MAGIC)
            {
                return rejectFile(path, "unrecognized file");
            }
            if (header._formatVersion != FORMAT_VERSION)
            {
                return rejectFile(path, "unsupported cache format version");
            }
            if (header._signature != Signature())
            {
                return rejectFile(path, "written by a different Jolt version or build configuration");
            }
            if (header._keyHi != key._hi || header._keyLo != key._lo)
            {
                return rejectFile(path, "key mismatch");
            }
            if (header._payloadSize == 0u || header._payloadSize > MAX_PAYLOAD_BYTES ||
                header._payloadSize != cacheFileSize - sizeof(FileHeader))
            {
                return rejectFile(path, "payload size mismatch");
            }

            vector<U8> payload(to_size(header._payloadSize));
            if (std::fread(payload.data(), 1u, payload.size(), file) != payload.size())
            {
                return rejectFile(path, "payload could not be read");
            }
            if (JPH::HashBytes(payload.data(), to_U32(payload.size())) != header._payloadChecksum)
            {
                return rejectFile(path, "checksum mismatch");
            }

            MemoryStreamIn stream(payload.data(), payload.size());
            JPH::Shape::IDToShapeMap shapes;
            JPH::Shape::IDToMaterialMap materials;
            const JPH::Shape::ShapeResult result = JPH::Shape::sRestoreWithChildren(stream, shapes, materials);
            if (result.HasError() || !stream.fullyConsumed())
            {
                return rejectFile(path, "shape data could not be restored");
            }

            const JPH::Shape* shape = result.Get().GetPtr();
            if (shape == nullptr || shape->GetSubType() != expectedSubType)
            {
                return rejectFile(path, "restored shape has an unexpected type");
            }

            if (heightfieldSide != 0u)
            {
                const auto& field = static_cast<const JPH::HeightFieldShape&>(*shape);
                if (field.GetSampleCount() != heightfieldSide || field.GetBlockSize() != Config::Physics::TERRAIN_HEIGHTFIELD_BLOCK_SIZE)
                {
                    return rejectFile(path, "restored heightfield has unexpected dimensions");
                }
            }

            const JPH::AABox bounds = shape->GetLocalBounds();
            const bool finiteBounds = std::isfinite(bounds.mMin.GetX()) && std::isfinite(bounds.mMin.GetY()) && std::isfinite(bounds.mMin.GetZ()) &&
                                      std::isfinite(bounds.mMax.GetX()) && std::isfinite(bounds.mMax.GetY()) && std::isfinite(bounds.mMax.GetZ());
            if (!finiteBounds || !bounds.IsValid())
            {
                return rejectFile(path, "restored shape has invalid bounds");
            }

            return JPH::ShapeRefC(shape);
        }

        void saveToDisk(const Key& key, const JPH::Shape& shape)
        {
            if (_directory.empty())
            {
                return;
            }

            MemoryStreamOut stream;
            JPH::Shape::ShapeToIDMap shapes;
            JPH::Shape::MaterialToIDMap materials;
            shape.SaveWithChildren(stream, shapes, materials);
            const vector<U8>& payload = stream.bytes();
            if (payload.empty() || payload.size() > MAX_PAYLOAD_BYTES)
            {
                return;
            }

            FileHeader header;
            header._magic = FILE_MAGIC;
            header._formatVersion = FORMAT_VERSION;
            header._signature = Signature();
            header._keyHi = key._hi;
            header._keyLo = key._lo;
            header._payloadSize = payload.size();
            header._payloadChecksum = JPH::HashBytes(payload.data(), to_U32(payload.size()));

            const FileError createError = createDirectory(_directory);
            DIVIDE_UNUSED(createError);

            static std::atomic_uint64_t sequence = 0u;
            const ResourcePath finalPath = filePath(key);
            const ResourcePath tempPath = finalPath + (".tmp." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                                                       "." + std::to_string(sequence.fetch_add(1u, std::memory_order_relaxed)));

            bool success = false;
            if (FILE* file = std::fopen(tempPath.string().c_str(), "wb"); file != nullptr)
            {
                success = std::fwrite(&header, sizeof(header), 1u, file) == 1u &&
                          std::fwrite(payload.data(), 1u, payload.size(), file) == payload.size() &&
                          std::fflush(file) == 0 && !std::ferror(file);
                success = std::fclose(file) == 0 && success;
            }

            if (success)
            {
                success = movePath(tempPath, finalPath) == FileError::NONE;
            }

            if (!success)
            {
                const FileError removeError = deleteFile(tempPath);
                DIVIDE_UNUSED(removeError);
                if (!_writeWarned)
                {
                    Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_COULD_NOT_WRITE_COLLISION_SHAPE" ),
                                    _directory.string().c_str());
                    _writeWarned = true;
                }
                return;
            }

            ++_counters._diskWrites;
        }

        JPH::UnorderedMap<Key, JPH::ShapeRefC, KeyHash> _shapes;
        ResourcePath _directory;
        Counters _counters;
        bool _enabled = false;
        bool _writeWarned = false;
    };

    /// Attorney client that terrain body creation uses to record and query pose and geometry rejection.
    class JoltTerrainColliderGate
    {
      public:
        [[nodiscard]] static bool stillRejected(const RigidBodyComponent& body, const TerrainPoseKey& pose, const U64 heightRevision) noexcept
        {
            return RigidBodyComponent::Attorney::terrainTransformStillRejected(body, pose, heightRevision);
        }
        /// Returns whether the body was already rejected before this call
        static bool rejectPose(RigidBodyComponent& body, const TerrainPoseKey& pose, const U64 heightRevision)
        {
            return RigidBodyComponent::Attorney::setTerrainTransformRejected(body, true, pose, heightRevision);
        }
        static void acceptPose(RigidBodyComponent& body)
        {
            auto wasRejected = RigidBodyComponent::Attorney::setTerrainTransformRejected(body, false);
            DIVIDE_UNUSED(wasRejected);
        }
        static void rejectGeometry(RigidBodyComponent& body) noexcept
        {
            RigidBodyComponent::Attorney::rejectGeometry( body );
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
                Console::errorfn(LOCALE_STR( "ERROR_PHYSICS_PHYSICSJOLT_PHYSICS_VALUE_OUTSIDE_CLAMPING" ),
                                 settingName, capacity, Config::Physics::MIN_CAPACITY, Config::Physics::MAX_CAPACITY, clamped);
                capacity = clamped;
            }
            return capacity;
        }

        /// Jolt reserves scratch memory for every allowed contact on each step, however few there are
        [[nodiscard]] constexpr size_t StepScratchBytes( const size_t maxBodies, const size_t maxContactConstraints ) noexcept
        {
            using CCDBody = JPH::PhysicsUpdateContext::Step::CCDBody;
            using IslandSplits = JPH::LargeIslandSplitter::Splits;

            // The constraint, its offset, its island link, its island list entry, its two large-island split entries
            // and its share of the split list, which holds one element per large island
            constexpr size_t BYTES_PER_CONTACT = JPH::ContactConstraintManager::cMaxConstraintSize +
                                                 5u * sizeof( JPH::uint32 ) +
                                                 sizeof( IslandSplits ) / JPH::LargeIslandSplitter::cLargeIslandTreshold + 1u;
            // Island lists, island statistics and split mask, when every body is an island of its own
            constexpr size_t BYTES_PER_BODY_ISLAND = 64u;
            // Dynamic bodies use continuous collision detection, which lists, maps and sorts each active one
            constexpr size_t BYTES_PER_BODY_CCD = sizeof( CCDBody ) + sizeof( JPH::int32 ) + sizeof( CCDBody* );

            const size_t required = maxContactConstraints * BYTES_PER_CONTACT +
                                    maxBodies * ( BYTES_PER_BODY_ISLAND + BYTES_PER_BODY_CCD ) +
                                    Bytes::Mega<size_t>( Config::Physics::STEP_SCRATCH_HEADROOM_MIB );

            return std::max( required, Bytes::Mega<size_t>( Config::Physics::MIN_STEP_SCRATCH_MIB ) );
        }

        static_assert( StepScratchBytes( Config::Physics::MAX_CAPACITY, Config::Physics::MAX_CAPACITY ) <= std::numeric_limits<JPH::uint>::max(),
                       "Jolt sizes its scratch memory with 32 bits" );

        BPLayerInterfaceImpl broad_phase_layer_interface;
        ObjectVsBroadPhaseLayerFilterImpl object_vs_broadphase_layer_filter;
        ObjectLayerPairFilterImpl object_vs_object_layer_filter;

        JPH::RVec3 toJoltVec3(const float3& value)
        {
            return JPH::RVec3(value._v[0], value._v[1], value._v[2]);
        }

        /// False when the ray is not finite or covers no distance
        [[nodiscard]] bool IsCastable( const Ray& ray, const float2 range )
        {
            const float3& origin    = ray._origin.xyz;
            const float3& direction = ray._direction.xyz;
            if (!std::isfinite(range.min) || !std::isfinite(range.max) ||
                !std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z) ||
                !std::isfinite(direction.x) || !std::isfinite(direction.y) || !std::isfinite(direction.z))
            {
                return false;
            }

            const bool zeroDirection = direction.x == 0.f && direction.y == 0.f && direction.z == 0.f;
            return std::max( 0.f, range.min ) < range.max && std::isfinite( Dot( direction, direction ) ) && !zeroDirection;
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

        class QueryScopeFilter final : public JPH::BroadPhaseLayerFilter
        {
        public:
            explicit QueryScopeFilter( const PhysicsQueryScope scope ) noexcept
                : _includesNonBlocking( scope == PhysicsQueryScope::WITH_NON_BLOCKING )
            {
            }

            bool ShouldCollide( const JPH::BroadPhaseLayer layer ) const override
            {
                return _includesNonBlocking || layer != BroadPhaseLayers::NON_BLOCKING;
            }

        private:
            bool _includesNonBlocking = false;
        };

        /// Clears scratch, collects every ray hit (and the bodies at the original origin when the interval
        /// starts after it) and only then reports hits, so onHit may lock bodies freely.
        template<typename OnHit>
        void CastRay( const JPH::PhysicsSystem& system,
                      const Ray& intersectionRay,
                      const float2 range,
                      JoltRayQueryScratch& scratch,
                      const OnHit& onHit,
                      const PhysicsQueryScope scope = PhysicsQueryScope::DEFAULT )
        {
            scratch._rayHits.clear();
            scratch._originBodies.clear();

            if ( !IsCastable( intersectionRay, range ) )
            {
                return;
            }

            const float3& origin = intersectionRay._origin.xyz;
            const float3& direction = intersectionRay._direction.xyz;
            const F32 start = std::max(0.f, range.min);
            const F32 length = range.max - start;
            const JPH::RRayCast ray(toJoltVec3(origin + direction * start),
                                   JPH::Vec3(direction.x, direction.y, direction.z) * length);
            const QueryScopeFilter scopeFilter( scope );
            RayHitCollector collector(scratch._rayHits);
            system.GetNarrowPhaseQuery().CastRay( ray, JPH::RayCastSettings{}, collector, scopeFilter );

            if (start > 0.f &&
                std::any_of(scratch._rayHits.begin(), scratch._rayHits.end(),
                            [](const JPH::RayCastResult& hit) { return hit.mFraction == 0.f; }))
            {
                OriginBodyCollector originCollector(scratch._originBodies);
                system.GetNarrowPhaseQuery().CollidePoint( toJoltVec3( intersectionRay._origin.xyz ), originCollector, scopeFilter );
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

        bool BuildMeshTriangles(const vector<VertexBuffer::Vertex>& vertices, const vector<U32>& sourceIndices,
                                const size_t offset, const size_t count, JPH::TriangleList& triangles)
        {
            vector<uint3> indices;
            if (!Geometry::detail::ExtractTriangleList(sourceIndices, offset, count, vertices.size(),
                                                       PrimitiveTopology::TRIANGLES, indices))
            {
                return false;
            }

            triangles.clear();
            triangles.reserve(indices.size());
            for (const uint3& triangle : indices)
            {
                const float3& a = vertices[triangle.x]._position;
                const float3& b = vertices[triangle.y]._position;
                const float3& c = vertices[triangle.z]._position;
                if (!IsFinite(a) || !IsFinite(b) || !IsFinite(c))
                {
                    return false;
                }
                triangles.emplace_back(JPH::Float3(a.x, a.y, a.z), JPH::Float3(b.x, b.y, b.z), JPH::Float3(c.x, c.y, c.z));
            }
            return true;
        }

        JPH::ShapeRefC CookMeshTriangles(const JPH::TriangleList& triangles)
        {
            const auto result = JPH::MeshShapeSettings(triangles).Create();
            return result.IsValid() ? JPH::ShapeRefC(result.Get().GetPtr()) : JPH::ShapeRefC{};
        }

        JPH::ShapeRefC CookStaticMesh(const vector<VertexBuffer::Vertex>& vertices, const vector<U32>& sourceIndices,
                                      const size_t offset, const size_t count)
        {
            JPH::TriangleList triangles;
            return BuildMeshTriangles(vertices, sourceIndices, offset, count, triangles)
                ? CookMeshTriangles(triangles)
                : JPH::ShapeRefC{};
        }

        JPH::ShapeRefC AcquireStaticMesh(JoltShapeCache* cache, const vector<VertexBuffer::Vertex>& vertices, const vector<U32>& sourceIndices,
                                         const size_t offset, const size_t count)
        {
            JPH::TriangleList triangles;
            if (!BuildMeshTriangles(vertices, sourceIndices, offset, count, triangles))
            {
                return {};
            }
            if (cache == nullptr)
            {
                return CookMeshTriangles(triangles);
            }

            JoltShapeCache::KeyBuilder builder(JPH::EShapeSubType::Mesh);
            const U64 triangleCount = triangles.size();
            builder.add(&triangleCount, sizeof(triangleCount));
            for (const JPH::Triangle& triangle : triangles)
            {
                builder.add(triangle.mV, sizeof(triangle.mV));
            }
            return cache->acquire(builder.finish(), JPH::EShapeSubType::Mesh, [&]() { return CookMeshTriangles(triangles); });
        }

        JPH::ShapeRefC CookStaticMesh( JoltShapeCache* cache, const CollisionGeometry& mesh )
        {
            if ( mesh._vertices == nullptr )
            {
                return {};
            }

            return AcquireStaticMesh( cache, *mesh._vertices, *mesh._indices, mesh._indexOffset, mesh._indexCount );
        }

        bool BuildHullPoints(const vector<VertexBuffer::Vertex>& vertices, const vector<U32>& sourceIndices,
                             const size_t offset, const size_t count, vector<float3>& pointsOut)
        {
            vector<uint3> indices;
            if (!Geometry::detail::ExtractTriangleList(sourceIndices, offset, count, vertices.size(),
                                                       PrimitiveTopology::TRIANGLES, indices))
            {
                return false;
            }

            vector<float3> points;
            points.reserve(indices.size() * 3u);
            for (const uint3& triangle : indices)
            {
                const float3& a = vertices[triangle.x]._position;
                const float3& b = vertices[triangle.y]._position;
                const float3& c = vertices[triangle.z]._position;
                if (!IsFinite(a) || !IsFinite(b) || !IsFinite(c))
                {
                    return false;
                }
                points.push_back(a);
                points.push_back(b);
                points.push_back(c);
            }

            std::sort(points.begin(), points.end(), [](const float3& lhs, const float3& rhs)
            {
                if (lhs.x != rhs.x) return lhs.x < rhs.x;
                if (lhs.y != rhs.y) return lhs.y < rhs.y;
                return lhs.z < rhs.z;
            });
            points.erase(std::unique(points.begin(), points.end(), [](const float3& lhs, const float3& rhs)
            {
                return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z;
            }), points.end());
            if (points.size() < 4u)
            {
                return false;
            }

            const float3& origin = points[0];
            const float3& axisPoint = points[1];
            const D64 axisX = to_D64(axisPoint.x) - to_D64(origin.x);
            const D64 axisY = to_D64(axisPoint.y) - to_D64(origin.y);
            const D64 axisZ = to_D64(axisPoint.z) - to_D64(origin.z);
            D64 normalX = 0.0;
            D64 normalY = 0.0;
            D64 normalZ = 0.0;
            bool hasNonCollinearPoint = false;
            for (size_t i = 2u; i < points.size(); ++i)
            {
                const D64 offsetX = to_D64(points[i].x) - to_D64(origin.x);
                const D64 offsetY = to_D64(points[i].y) - to_D64(origin.y);
                const D64 offsetZ = to_D64(points[i].z) - to_D64(origin.z);
                normalX = axisY * offsetZ - axisZ * offsetY;
                normalY = axisZ * offsetX - axisX * offsetZ;
                normalZ = axisX * offsetY - axisY * offsetX;
                hasNonCollinearPoint = normalX != 0.0 || normalY != 0.0 || normalZ != 0.0;
                if (hasNonCollinearPoint)
                {
                    break;
                }
            }
            if (!hasNonCollinearPoint)
            {
                return false;
            }

            // Jolt can create a thin hull from planar points; static submesh hulls require volume.
            const bool hasVolume = std::any_of(points.begin() + 2, points.end(), [&](const float3& point)
            {
                const D64 offsetX = to_D64(point.x) - to_D64(origin.x);
                const D64 offsetY = to_D64(point.y) - to_D64(origin.y);
                const D64 offsetZ = to_D64(point.z) - to_D64(origin.z);
                return normalX * offsetX + normalY * offsetY + normalZ * offsetZ != 0.0;
            });
            if (!hasVolume)
            {
                return false;
            }

            pointsOut = MOV(points);
            return true;
        }

        JPH::ShapeRefC CookHullPoints(const vector<float3>& points)
        {
            JPH::Array<JPH::Vec3> joltPoints;
            joltPoints.reserve(points.size());
            for (const float3& point : points)
            {
                joltPoints.emplace_back(point.x, point.y, point.z);
            }

            const auto result = JPH::ConvexHullShapeSettings(joltPoints).Create();
            return result.IsValid() ? JPH::ShapeRefC(result.Get().GetPtr()) : JPH::ShapeRefC{};
        }

        JPH::ShapeRefC CookStaticConvexHull(const vector<VertexBuffer::Vertex>& vertices, const vector<U32>& sourceIndices,
                                            const size_t offset, const size_t count)
        {
            vector<float3> points;
            return BuildHullPoints(vertices, sourceIndices, offset, count, points)
                ? CookHullPoints(points)
                : JPH::ShapeRefC{};
        }

        JPH::ShapeRefC AcquireStaticConvexHull(JoltShapeCache* cache, const vector<VertexBuffer::Vertex>& vertices, const vector<U32>& sourceIndices,
                                               const size_t offset, const size_t count)
        {
            vector<float3> points;
            if (!BuildHullPoints(vertices, sourceIndices, offset, count, points))
            {
                return {};
            }
            if (cache == nullptr)
            {
                return CookHullPoints(points);
            }

            JoltShapeCache::KeyBuilder builder(JPH::EShapeSubType::ConvexHull);
            const U64 pointCount = points.size();
            builder.add(&pointCount, sizeof(pointCount));
            for (const float3& point : points)
            {
                const F32 coordinates[3]{ point.x, point.y, point.z };
                builder.add(coordinates, sizeof(coordinates));
            }
            return cache->acquire(builder.finish(), JPH::EShapeSubType::ConvexHull, [&]() { return CookHullPoints(points); });
        }

        JPH::ShapeRefC CookStaticConvexHull( JoltShapeCache* cache, const CollisionGeometry& mesh )
        {
            if ( mesh._vertices == nullptr )
            {
                return {};
            }

            return AcquireStaticConvexHull( cache, *mesh._vertices, *mesh._indices, mesh._indexOffset, mesh._indexCount );
        }

        JPH::ShapeRefC AcquireTerrainHeightfield(JoltShapeCache* cache, const vector<VertexBuffer::Vertex>& vertices,
                                                 const vec2<U16> dimensions)
        {
            using namespace Config::Physics;
            const U32 width = dimensions.x;
            const U32 depth = dimensions.y;
            if (width < 2u || depth < 2u || std::max(width, depth) > MAX_TERRAIN_HEIGHTFIELD_SIDE ||
                vertices.size() != to_size(width) * depth)
            {
                return {};
            }

            const U32 blockSize = TERRAIN_HEIGHTFIELD_BLOCK_SIZE;
            const U32 bitsPerSample = TERRAIN_HEIGHTFIELD_SAMPLE_BITS;
            const U32 side = std::max(2u * blockSize, ((std::max(width, depth) + blockSize - 1u) / blockSize) * blockSize);
            const float3& first = vertices.front()._position;
            const float3& last = vertices.back()._position;
            const F32 stepX = (last.x - first.x) / to_F32(width - 1u);
            const F32 stepZ = (last.z - first.z) / to_F32(depth - 1u);
            if (!std::isfinite(stepX) || !std::isfinite(stepZ) || stepX <= 0.f || stepZ <= 0.f)
            {
                return {};
            }

            JoltShapeCache::KeyBuilder key(JPH::EShapeSubType::HeightField);
            const U32 layout[] = { width, depth, side, blockSize, bitsPerSample };
            const F32 grid[] = { first.x, first.z, stepX, stepZ };
            key.add(layout, sizeof(layout));
            key.add(grid, sizeof(grid));
            std::array<F32, 256u> heights;
            size_t count = 0u;
            F32 minHeight = F32_MAX;
            F32 maxHeight = -F32_MAX;
            for (U32 z = 0u; z < depth; ++z)
            {
                const F32 expectedZ = first.z + to_F32(z) * stepZ;
                for (U32 x = 0u; x < width; ++x)
                {
                    const float3& point = vertices[to_size(z) * width + x]._position;
                    if (!IsFinite(point) || point.y == JPH::HeightFieldShapeConstants::cNoCollisionValue ||
                        std::abs(point.x - (first.x + to_F32(x) * stepX)) > TERRAIN_HEIGHTFIELD_GRID_TOLERANCE ||
                        std::abs(point.z - expectedZ) > TERRAIN_HEIGHTFIELD_GRID_TOLERANCE)
                    {
                        return {};
                    }

                    minHeight = std::min(minHeight, point.y);
                    maxHeight = std::max(maxHeight, point.y);
                    heights[count++] = point.y;
                    if (count == heights.size())
                    {
                        key.add(heights.data(), sizeof(heights));
                        count = 0u;
                    }
                }
            }
            if (!std::isfinite(maxHeight - minHeight))
            {
                return {};
            }
            if (count != 0u)
            {
                key.add(heights.data(), count * sizeof(F32));
            }

            const auto cook = [&]() -> JPH::ShapeRefC
            {
                JPH::HeightFieldShapeSettings settings;
                settings.mSampleCount = side;
                settings.mBlockSize = blockSize;
                settings.mBitsPerSample = bitsPerSample;
                settings.mOffset = JPH::Vec3(first.x, 0.f, first.z);
                settings.mScale = JPH::Vec3(stepX, 1.f, stepZ);
                settings.mHeightSamples.resize(to_size(side) * side);
                for (U32 z = 0u; z < side; ++z)
                {
                    F32* row = settings.mHeightSamples.data() + to_size(z) * side;
                    const U32 rowWidth = z < depth ? width : 0u;
                    for (U32 x = 0u; x < rowWidth; ++x)
                    {
                        row[x] = vertices[to_size(z) * width + x]._position.y;
                    }
                    std::fill(row + rowWidth, row + side, JPH::HeightFieldShapeConstants::cNoCollisionValue);
                }

                const auto result = settings.Create();
                return result.IsValid() ? JPH::ShapeRefC(result.Get().GetPtr()) : JPH::ShapeRefC{};
            };
            return cache != nullptr ? cache->acquire(key.finish(), JPH::EShapeSubType::HeightField, cook, side) : cook();
        }

        [[nodiscard]] bool TerrainPoseBasicsValid(const TransformValues& world, JPH::Quat& rotationOut, JPH::Vec3& scaleOut)
        {
            const auto& q = world._orientation;
            rotationOut = JPH::Quat(q.X(), q.Y(), q.Z(), q.W());
            const F32 lengthSq = rotationOut.LengthSq();
            const float3& scale = world._scale;
            scaleOut = JPH::Vec3(scale.x, scale.y, scale.z);
            return IsFinite(world._translation) && std::isfinite(lengthSq) && lengthSq > 1e-12f &&
                   IsFinite(scale) && scale.x > 0.f && scale.y > 0.f && scale.z > 0.f &&
                   !JPH::ScaleHelpers::IsZeroScale(scaleOut);
        }

        [[nodiscard]] TerrainPoseKey PackTerrainPoseKey(const TransformValues& world) noexcept
        {
            const auto& q = world._orientation;
            const float3& t = world._translation;
            const float3& s = world._scale;
            return { q.X(), q.Y(), q.Z(), q.W(), t.x, t.y, t.z, s.x, s.y, s.z };
        }

        [[nodiscard]] bool IsFiniteAABox(const JPH::AABox& bounds)
        {
            return std::isfinite(bounds.mMin.GetX()) && std::isfinite(bounds.mMin.GetY()) && std::isfinite(bounds.mMin.GetZ()) &&
                   std::isfinite(bounds.mMax.GetX()) && std::isfinite(bounds.mMax.GetY()) && std::isfinite(bounds.mMax.GetZ());
        }

        /// True when the pose keeps the cooked collider's world bounds finite (includes heightfield padding).
        bool IsValidTerrainPose(const TransformValues& world, const JPH::Shape& shape)
        {
            JPH::Quat rotation;
            JPH::Vec3 joltScale;
            if (!TerrainPoseBasicsValid(world, rotation, joltScale))
            {
                return false;
            }

            const JPH::Mat44 transform = JPH::Mat44::sRotationTranslation(rotation.Normalized(), toJoltVec3(world._translation));
            return IsFiniteAABox(shape.GetWorldSpaceBounds(transform, joltScale));
        }

        /// Scene-box overload for callers that do not have a cooked shape yet.
        bool IsValidTerrainPose(const TransformValues& world, const BoundingBox& localBounds)
        {
            JPH::Quat rotation;
            JPH::Vec3 joltScale;
            if (!TerrainPoseBasicsValid(world, rotation, joltScale))
            {
                return false;
            }

            const float3& min = localBounds._min;
            const float3& max = localBounds._max;
            const float3 corners[8] = {
                { min.x, min.y, min.z }, { max.x, min.y, min.z }, { min.x, max.y, min.z }, { max.x, max.y, min.z },
                { min.x, min.y, max.z }, { max.x, min.y, max.z }, { min.x, max.y, max.z }, { max.x, max.y, max.z }
            };
            const float3& scale = world._scale;
            for (const float3& corner : corners)
            {
                const float3 scaled{ corner.x * scale.x, corner.y * scale.y, corner.z * scale.z };
                if (!IsFinite(scaled) || !IsFinite(world._translation + (world._orientation * scaled)))
                {
                    return false;
                }
            }
            return true;
        }

        enum class TerrainCreateResult : U8
        {
            READY = 0u,
            SKIPPED,
            POSE_REJECTED,
            POSE_STILL_REJECTED,
            GEOMETRY_REJECTED
        };

        /// Gates terrain body creation. The cheap pose checks run before acquire() cooks or scans the heightfield, and a pose
        /// rejected at the same pending transform and height revision is skipped until either changes.
        template<typename AcquireFn>
        [[nodiscard]] TerrainCreateResult PrepareTerrainCollider(RigidBodyComponent& parentComp, const TransformValues& world,
                                                                 const U64 heightRevision, JPH::ShapeRefC& cookedOut, AcquireFn&& acquire)
        {
            const TerrainPoseKey poseKey = PackTerrainPoseKey(world);
            if (JoltTerrainColliderGate::stillRejected(parentComp, poseKey, heightRevision))
            {
                return TerrainCreateResult::SKIPPED;
            }

            const auto rejectPose = [&]()
            {
                return JoltTerrainColliderGate::rejectPose(parentComp, poseKey, heightRevision)
                    ? TerrainCreateResult::POSE_STILL_REJECTED
                    : TerrainCreateResult::POSE_REJECTED;
            };

            JPH::Quat rotation;
            JPH::Vec3 joltScale;
            if (!TerrainPoseBasicsValid(world, rotation, joltScale))
            {
                return rejectPose();
            }

            cookedOut = acquire();
            if (cookedOut == nullptr)
            {
                JoltTerrainColliderGate::rejectGeometry(parentComp);
                return TerrainCreateResult::GEOMETRY_REJECTED;
            }

            if (!IsValidTerrainPose(world, *cookedOut.GetPtr()))
            {
                cookedOut = nullptr;
                return rejectPose();
            }

            JoltTerrainColliderGate::acceptPose(parentComp);
            return TerrainCreateResult::READY;
        }

        /// Suspended terrain stays out of the world on scene reactivation until frame-start syncShapeFromSceneNode refreshes it.
        [[nodiscard]] bool TerrainMayRejoinBeforeFrameStart(const bool terrainPoseSuspended, const bool poseValid) noexcept
        {
            return !terrainPoseSuspended && poseValid;
        }

        /// In-world order for a terrain shape/pose update. Shape-then-pose is the default; pose-then-shape
        /// avoids publishing the new scale at the old translation; detach updates while removed from the broadphase
        /// when both in-world intermediates would overflow.
        enum class TerrainSyncOrder : U8
        {
            ShapeThenPose = 0u,
            PoseThenShape,
            DetachUpdate
        };

        /// shapeAfterUpdate is the cooked field that pushNodeShape will install.
        /// shapeOnBody is the cooked field still wrapped on the body until that push (same pointer when unchanged).
        [[nodiscard]] TerrainSyncOrder ChooseTerrainSyncOrder(const TransformValues& current,
                                                              const TransformValues& target,
                                                              const JPH::Shape& shapeOnBody,
                                                              const JPH::Shape& shapeAfterUpdate)
        {
            TransformValues currentWithTargetScale = current;
            currentWithTargetScale._scale = target._scale;
            // ShapeThenPose installs the new field at the current translation first.
            if (IsValidTerrainPose(currentWithTargetScale, shapeAfterUpdate))
            {
                return TerrainSyncOrder::ShapeThenPose;
            }

            TransformValues targetWithCurrentScale = target;
            targetWithCurrentScale._scale = current._scale;
            // PoseThenShape moves the body first, so the intermediate still uses the field already on the body.
            if (IsValidTerrainPose(targetWithCurrentScale, shapeOnBody))
            {
                return TerrainSyncOrder::PoseThenShape;
            }

            return TerrainSyncOrder::DetachUpdate;
        }

        [[nodiscard]] TerrainSyncOrder ChooseTerrainSyncOrder(const TransformValues& current,
                                                              const TransformValues& target,
                                                              const BoundingBox& localBounds)
        {
            TransformValues currentWithTargetScale = current;
            currentWithTargetScale._scale = target._scale;
            if (IsValidTerrainPose(currentWithTargetScale, localBounds))
            {
                return TerrainSyncOrder::ShapeThenPose;
            }

            TransformValues targetWithCurrentScale = target;
            targetWithCurrentScale._scale = current._scale;
            if (IsValidTerrainPose(targetWithCurrentScale, localBounds))
            {
                return TerrainSyncOrder::PoseThenShape;
            }

            return TerrainSyncOrder::DetachUpdate;
        }

        [[nodiscard]] JPH::ShapeSettings::ShapeResult CookManualColliders( const std::span<const ManualCollider> colliders )
        {
            JPH::StaticCompoundShapeSettings settings;
            settings.mSubShapes.reserve( colliders.size() );
            for ( const ManualCollider& collider : colliders )
            {
                settings.AddShape( toJoltVec3( collider._centre ), JPH::Quat::sIdentity(),
                                   new JPH::CapsuleShape( collider._halfCylinderHeight, collider._radius ) );
            }
            return settings.Create();
        }

        JPH::ShapeRefC ScaleStaticShape(const JPH::Shape& shape, const float3& scale)
        {
            const JPH::Vec3 joltScale(scale.x, scale.y, scale.z);
            if (!IsFinite(scale) || !shape.IsValidScale(joltScale))
            {
                return {};
            }

            const JPH::AABox local = shape.GetLocalBounds();
            const JPH::Vec3 scaledMin = local.mMin * joltScale;
            const JPH::Vec3 scaledMax = local.mMax * joltScale;
            if (!std::isfinite(scaledMin.GetX()) || !std::isfinite(scaledMin.GetY()) || !std::isfinite(scaledMin.GetZ()) ||
                !std::isfinite(scaledMax.GetX()) || !std::isfinite(scaledMax.GetY()) || !std::isfinite(scaledMax.GetZ()))
            {
                return {};
            }
            return new JPH::ScaledShape(&shape, joltScale);
        }

        const char* SubmeshColliderName(const StaticSubmeshCollider collider) noexcept
        {
            switch (collider)
            {
                case StaticSubmeshCollider::TRIANGLE_MESH: return "triangle mesh";
                case StaticSubmeshCollider::CONVEX_HULL: return "convex hull";
                default: return "unknown";
            }
        }

        JPH::ShapeRefC CreatePrimitiveShape( const CollisionGeometry& geometry, const float3& scale )
        {
            if ( geometry._shape != CollisionShape::SPHERE && geometry._shape != CollisionShape::BOX )
            {
                return nullptr;
            }

            const float3 halfExtent = geometry._bounds.getHalfExtent();
            const bool isSphere = geometry._shape == CollisionShape::SPHERE;
            const F32 radius = isSphere ? ScaledSphereRadius(halfExtent, scale) : 0.f;
            if (isSphere && radius <= 0.001f)
            {
                return nullptr;
            }

            JPH::ShapeRefC shape;
            if (isSphere)
            {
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
            // shape offset so that it lines up with the rendered geometry
            constexpr F32 minShapeOffset = 0.001f;
            float3 shapeOffset;
            if (ScaledShapeOffset(geometry._bounds.getCenter(), scale, minShapeOffset, shapeOffset))
            {
                shape = new JPH::RotatedTranslatedShape(toJoltVec3(shapeOffset), JPH::Quat::sIdentity(), shape);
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
#if defined(ENABLE_UNIT_TESTING)
        friend class PhysicsJoltRayTestAccess;
#endif
    public:
        PhysicsAssetJolt(RigidBodyComponent& parent, PhysicsAPIWrapper& metrics, JPH::PhysicsSystem& physicsSystem, JPH::BodyIDVector& wakeScratch, const U64& writeBackGeneration, const JPH::BodyID bodyID, const TransformValues& worldTransform, const BoundingBox& localBounds, JPH::ShapeRefC cookedStaticShape, JoltShapeCache* shapeCache = nullptr, const U64 cookedHeightRevision = 0u) noexcept
            : PhysicsAsset(parent)
            , _localAtSync()
            , _parentWorldAtSync()
            , _cookedStaticShape(MOV(cookedStaticShape))
            , _shapeBounds(localBounds)
            , _syncedOrientation(worldTransform._orientation)
            , _syncedPosition(worldTransform._translation)
            , _syncedScale(worldTransform._scale)
            , _metrics(&metrics)
            , _physicsSystem(&physicsSystem)
            , _wakeScratch(&wakeScratch)
            , _writeBackGeneration(&writeBackGeneration)
            , _shapeCache(shapeCache)
            , _seenGeneration(writeBackGeneration)
            , _cookedHeightRevision(cookedHeightRevision)
            , _bodyID(bodyID)
            , _terrainCollider(_cookedStaticShape != nullptr && _cookedStaticShape->GetSubType() == JPH::EShapeSubType::HeightField)
            , _worldSpaceCollider( !parent.manualColliders().empty() )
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

        void physicsCollisionGroup( const PhysicsGroup group ) override
        {
            const bool changesBlocking = acceptsCollisionGroup( group ) &&
                                       _inWorld &&
                                       ( _group == PhysicsGroup::GROUP_NON_BLOCKING ) != ( group == PhysicsGroup::GROUP_NON_BLOCKING );
            if ( !changesBlocking )
            {
                assignCollisionGroup( group );
                return;
            }

            JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
            JPH::AABox bounds = worldBounds( bodyInterface );
            assignCollisionGroup( group );
            if ( _inWorld )
            {
                // Sleeping bodies that rested on this one lost it, or now overlap it
                bounds.Encapsulate( worldBounds( bodyInterface ) );
                wakeBodiesAround( bodyInterface, bounds );
            }
        }

        [[nodiscard]] bool acceptsCollisionGroup( const PhysicsGroup group ) const
        {
            return isValid() && ( !( _terrainCollider || _worldSpaceCollider ) || group == PhysicsGroup::GROUP_STATIC );
        }

        /// Leaves neighbours asleep, so on its own it suits only a body that is being created
        void assignCollisionGroup( const PhysicsGroup group )
        {
            if ( !acceptsCollisionGroup( group ) )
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
                case PhysicsGroup::GROUP_NON_BLOCKING:
                {
                    // The node may have moved since the last sync; the simulation owns the body from here on.
                    // Pending values, because the resolved world transform can still be a frame behind here.
                    TransformValues nodeWorld{};
                    if ( pendingNodeWorld( nodeWorld ) )
                    {
                        pushNodeTransform( bodyInterface, JPH::EActivation::DontActivate, nodeWorld );
                        recordSyncState();
                    }
                    // Ragdoll and vehicle bodies are simulated as plain dynamic bodies for now
                    bodyInterface.SetObjectLayer( _bodyID, group == PhysicsGroup::GROUP_NON_BLOCKING ? Layers::NON_BLOCKING : Layers::MOVING );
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
            if ( _worldSpaceCollider || !isValid() || _group == PhysicsGroup::GROUP_IGNORE || !_sceneActive )
            {
                return;
            }

            TransformValues world{};
#if defined(ENABLE_UNIT_TESTING)
            if (_testPoseActive)
            {
                world = _testPendingWorld;
            }
            else
#endif
            {
                const TransformComponent* tComp = getParent().parentSGN() != nullptr
                    ? getParent().parentSGN()->get<TransformComponent>()
                    : nullptr;
                if (tComp == nullptr)
                {
                    return;
                }
                // Pending values: the resolved world transform can be a tick behind at frame start
                world = PendingWorldTransform(*tComp);
            }

            JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
            if (_terrainCollider)
            {
                // Apply height revision before pose rejection so a shrinking reload is not blocked by the old padded field.
                const JPH::ShapeRefC previousCooked = _cookedStaticShape;
                if (!ensureCookedTerrainShape())
                {
                    _syncedScale = world._scale;
                    _shapeBounds = getParent().parentSGN() != nullptr
                        ? getParent().parentSGN()->getNode().getBounds()
                        : BoundingBox{};
                    _shapeSuspended = true;
                    updateWorldMembership(bodyInterface);
                    return;
                }

                // Target pose is judged against the field that will remain after this sync.
                if (suspendInvalidTerrainPose(bodyInterface, world))
                {
                    return;
                }

                TransformValues current{};
                current._translation = _syncedPosition;
                current._orientation = _syncedOrientation;
                current._scale = _syncedScale;
                const JPH::Shape& shapeAfterUpdate = *_cookedStaticShape.GetPtr();
                const JPH::Shape& shapeOnBody = previousCooked != nullptr
                    ? *previousCooked.GetPtr()
                    : shapeAfterUpdate;
                switch (ChooseTerrainSyncOrder(current, world, shapeOnBody, shapeAfterUpdate))
                {
                    case TerrainSyncOrder::ShapeThenPose:
                    {
                        pushNodeShape(bodyInterface, world._scale);
                        if (!_shapeSuspended)
                        {
                            pushNodeTransform(bodyInterface, JPH::EActivation::DontActivate, world);
                        }
                    } break;
                    case TerrainSyncOrder::PoseThenShape:
                    {
                        pushNodeTransform(bodyInterface, JPH::EActivation::DontActivate, world);
                        pushNodeShape(bodyInterface, world._scale);
                    } break;
                    case TerrainSyncOrder::DetachUpdate:
                    {
                        // Both in-world intermediates overflow; refresh while absent from the broadphase.
                        removeFromWorld(bodyInterface);
                        pushNodeShape(bodyInterface, world._scale);
                        if (!_shapeSuspended)
                        {
                            pushNodeTransform(bodyInterface, JPH::EActivation::DontActivate, world);
                        }
                    } break;
                    default: DIVIDE_UNEXPECTED_CALL();
                }
            }
            else
            {
                pushNodeShape(bodyInterface, world._scale);
            }
            updateWorldMembership(bodyInterface);
        }

        void syncPoseFromSceneNode(const U64 simulatedStepUS) override
        {
            if ( _worldSpaceCollider || !isValid() || _group == PhysicsGroup::GROUP_IGNORE || !_inWorld )
            {
                return;
            }

            TransformValues nodeWorld{};
#if defined(ENABLE_UNIT_TESTING)
            if (_testPoseActive)
            {
                nodeWorld = _testPendingWorld;
            }
            else
#endif
            if (!pendingNodeWorld(nodeWorld))
            {
                return;
            }

            JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
            if (_terrainCollider)
            {
                // Heightfield cooking and scale stay on the frame-start shape sync.
                // Validate the pending pose against the scale already on the body: the pending scale is not applied yet.
                TransformValues poseAtAppliedScale = nodeWorld;
                poseAtAppliedScale._scale = _syncedScale;
                if (!suspendInvalidTerrainPose(bodyInterface, poseAtAppliedScale))
                {
                    pushNodeTransform(bodyInterface, JPH::EActivation::DontActivate, nodeWorld);
                }
                return;
            }

            if (_motionType == JPH::EMotionType::Dynamic)
            {
                pushNodeEditToDynamicBody( bodyInterface, nodeWorld );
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
            if ( !hasSceneNode() )
            {
                return;
            }

            const bool ancestorSimulated = ancestorMovedBySimulation( _seenGeneration );

            if (!_syncRecorded)
            {
                if ( writeBodyPoseToNode( bodyInterface ) )
                {
                    _movedGeneration = *_writeBackGeneration;
                }
                return;
            }

            const TransformValues localNow = pendingLocal();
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

            if ( writeBodyPoseToNode( bodyInterface ) )
            {
                _movedGeneration = *_writeBackGeneration;
            }
        }

        /// Scene-graph depth; write-back runs parents first
        [[nodiscard]] U32 writeBackDepth() const
        {
#if defined(ENABLE_UNIT_TESTING)
            if (_testNode._active)
            {
                U32 depth = 0u;
                for ( const PhysicsAssetJolt* ancestor = _testNode._parent; ancestor != nullptr;
                      ancestor                         = ancestor->_testNode._parent )
                {
                    ++depth;
                }
                return depth;
            }
#endif
            return SceneDepth( *getParent().parentSGN() );
        }

        [[nodiscard]] bool isValid() const noexcept { return _physicsSystem != nullptr && !_bodyID.IsInvalid(); }
        [[nodiscard]] bool isInWorld() const noexcept override { return isValid() && _inWorld; }
        [[nodiscard]] U32 dynamicBodyHandle() const noexcept override
        {
            return isInWorld() && _motionType == JPH::EMotionType::Dynamic ? _bodyID.GetIndexAndSequenceNumber() : U32_MAX;
        }

        void resetSimulationState() override
        {
            if ( _worldSpaceCollider || !isValid() )
            {
                return;
            }

            if ( _terrainCollider )
            {
                // The validated sync suspends an invalid restored pose instead of moving the heightfield to it
                syncShapeFromSceneNode();
                return;
            }

            TransformValues nodeWorld{};
            if ( !pendingNodeWorld( nodeWorld ) )
            {
                return;
            }

            _movedGeneration = 0u;
            _seenGeneration  = *_writeBackGeneration;

            JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
            const bool          dynamic       = _motionType == JPH::EMotionType::Dynamic;
            _poseCacheValid                   = false;
            pushNodeTransform( bodyInterface,
                               dynamic && _inWorld ? JPH::EActivation::Activate : JPH::EActivation::DontActivate,
                               nodeWorld );
            if ( _motionType != JPH::EMotionType::Static )
            {
                bodyInterface.SetLinearAndAngularVelocity( _bodyID, JPH::Vec3::sZero(), JPH::Vec3::sZero() );
            }
            if ( _group != PhysicsGroup::GROUP_IGNORE && _sceneActive && getParent().parentSGN() != nullptr )
            {
                pushNodeShape( bodyInterface, nodeWorld._scale );
                updateWorldMembership( bodyInterface );
            }
            recordSyncState();
        }

    private:
        [[nodiscard]] bool hasSceneNode() const
        {
#if defined(ENABLE_UNIT_TESTING)
            if (_testNode._active)
            {
                return true;
            }
#endif
            const SceneGraphNode* node = getParent().parentSGN();
            return node != nullptr && node->get<TransformComponent>() != nullptr;
        }

        [[nodiscard]] bool pendingNodeWorld(TransformValues& worldOut) const
        {
#if defined(ENABLE_UNIT_TESTING)
            if (_testNode._active)
            {
                const TransformValues parentWorld = testParentWorld();
                worldOut = ComposeWorldTransform(_testNode._local, &parentWorld, false);
                return true;
            }
#endif
            const SceneGraphNode* node = getParent().parentSGN();
            const TransformComponent* tComp = node != nullptr ? node->get<TransformComponent>() : nullptr;
            if (tComp == nullptr)
            {
                return false;
            }
            worldOut = PendingWorldTransform(*tComp);
            return true;
        }

        /// Local transform including edits not yet picked up by TransformSystem; only valid while hasSceneNode()
        [[nodiscard]] TransformValues pendingLocal() const
        {
#if defined(ENABLE_UNIT_TESTING)
            if (_testNode._active)
            {
                return _testNode._local;
            }
#endif
            return PendingLocalTransform(*getParent().parentSGN()->get<TransformComponent>());
        }

        [[nodiscard]] TransformValues pendingParentWorld() const
        {
#if defined(ENABLE_UNIT_TESTING)
            if (_testNode._active)
            {
                return testParentWorld();
            }
#endif
            if (const SceneGraphNode* parentNode = getParent().parentSGN()->parent())
            {
                if (const TransformComponent* parentComp = parentNode->get<TransformComponent>())
                {
                    return PendingWorldTransform(*parentComp);
                }
            }
            return TransformValues{};
        }

        [[nodiscard]] bool ancestorMovedBySimulation(const U64 sinceGeneration) const
        {
#if defined(ENABLE_UNIT_TESTING)
            if (_testNode._active)
            {
                for (const PhysicsAssetJolt* ancestor = _testNode._parent; ancestor != nullptr; ancestor = ancestor->_testNode._parent)
                {
                    if (ancestor->_movedGeneration > sinceGeneration)
                    {
                        return true;
                    }
                }
                return false;
            }
#endif
            return AncestorMovedBySimulation(*getParent().parentSGN(), sinceGeneration);
        }

        /// What the physics side last saw of (or wrote to) the node, so later scene edits can be told apart
        void recordSyncState()
        {
            _localAtSync = pendingLocal();
            _parentWorldAtSync = pendingParentWorld();
            _syncRecorded = true;
        }

        /// Converts the body's world pose into the node's local space against the parent's pending world transform
        /// (the inverse of ComposeWorldTransform, so the rotation mode is honoured). Scale is left untouched, which
        /// keeps pushNodeShape from treating the write as an edit.
        bool writeBodyPoseToNode(const JPH::BodyInterface& bodyInterface)
        {
            JPH::RVec3 bodyPosition;
            JPH::Quat bodyRotation;
            bodyInterface.GetPositionAndRotation(_bodyID, bodyPosition, bodyRotation);

            bool hasParent = getParent().parentSGN() != nullptr && getParent().parentSGN()->parent() != nullptr;
            bool useLocalRotations = false;
            float3 worldScale{ 1.f, 1.f, 1.f };
#if defined(ENABLE_UNIT_TESTING)
            if (_testNode._active)
            {
                hasParent = true;
                const TransformValues testParent = testParentWorld();
                worldScale = ComposeWorldTransform(_testNode._local, &testParent, false)._scale;
            }
            else
#endif
            {
                const TransformComponent* tComp = getParent().parentSGN()->get<TransformComponent>();
                useLocalRotations = tComp->rotationMode() == TransformComponent::RotationMode::LOCAL;
                worldScale = tComp->getWorldScale();
            }

            const TransformValues bodyWorld
            {
                ._orientation = fromJoltQuat(bodyRotation),
                ._translation = fromJoltVec3(bodyPosition),
                ._scale = worldScale
            };

            const TransformValues parentWorld = pendingParentWorld();

            TransformValues local;
            if (!TryReparentTransform(bodyWorld, nullptr, hasParent ? &parentWorld : nullptr, useLocalRotations, local))
            {
                _metrics->noteWriteBackReparentFail();
                return false;
            }

#if defined(ENABLE_UNIT_TESTING)
            if (_testNode._active)
            {
                _testNode._local._translation = local._translation;
                _testNode._local._orientation = local._orientation;
            }
            else
#endif
            {
                TransformComponent* tComp = getParent().parentSGN()->get<TransformComponent>();
                tComp->setPosition(local._translation);
                tComp->setRotation(local._orientation);
            }
            recordSyncState();
            _metrics->noteWriteBackApplied();
            return true;
        }

        /// True when this terrain pose cannot be used and the collider has been taken out of the world.
        /// A body left outside the world rejoins from the frame-start membership update, not from the tick.
        bool suspendInvalidTerrainPose(JPH::BodyInterface& bodyInterface, const TransformValues& world)
        {
            if (!_terrainCollider)
            {
                return false;
            }

            const bool poseValid = _cookedStaticShape != nullptr
                ? IsValidTerrainPose(world, *_cookedStaticShape.GetPtr())
                : IsValidTerrainPose(world,
#if defined(ENABLE_UNIT_TESTING)
                                     _testPoseActive ? _testLocalBounds :
#endif
                                     getParent().parentSGN()->getNode().getBounds());
            if (poseValid)
            {
                _terrainPoseSuspended = false;
                return false;
            }

            if (!_terrainPoseSuspended)
            {
                const char* nodeName = getParent().parentSGN() != nullptr
                    ? getParent().parentSGN()->name().c_str()
                    : "tick-pose-test";
                Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_SUSPENDING_TERRAIN_COLLIDER_WITH_INVALI" ), nodeName);
                _terrainPoseSuspended = true;
            }
            removeFromWorld(bodyInterface);
            return true;
        }

        /// Recooks the heightfield when terrain height data changes or disappears. False when no usable collider remains.
        [[nodiscard]] bool ensureCookedTerrainShape()
        {
            if (!_terrainCollider)
            {
                return true;
            }

#if defined(ENABLE_UNIT_TESTING)
            // Harness injects clear/reload without a heightfield node.
            if (_testClearHeightData)
            {
                if (_cookedStaticShape != nullptr)
                {
                    _cookedStaticShape = nullptr;
                    _cookedShapeDirty = true;
                }
                return false;
            }
            if (_testReloadHeightData)
            {
                _testReloadHeightData = false;
                ++_cookedHeightRevision;
                _cookedStaticShape = AcquireTerrainHeightfield(_shapeCache, _testReloadVertices, _testReloadDimensions);
                _cookedShapeDirty = true;
                return _cookedStaticShape != nullptr;
            }
#endif

            const SceneGraphNode* node = getParent().parentSGN();
            const CollisionGeometry geometry = node != nullptr ? node->getNode().collisionGeometry() : CollisionGeometry{};
            if ( geometry._shape != CollisionShape::HEIGHTFIELD )
            {
#if defined(ENABLE_UNIT_TESTING)
                return _cookedStaticShape != nullptr;
#else
                return false;
#endif
            }

            const U64 revision = geometry._revision;
            if ( geometry._vertices == nullptr )
            {
                if (_cookedStaticShape != nullptr)
                {
                    _cookedStaticShape = nullptr;
                    _cookedShapeDirty = true;
                }
                _cookedHeightRevision = revision;
                return false;
            }

            if (_cookedStaticShape != nullptr && revision == _cookedHeightRevision)
            {
                return true;
            }

            _cookedStaticShape = AcquireTerrainHeightfield( _shapeCache, *geometry._vertices, geometry._gridSize );
            _cookedHeightRevision = revision;
            _cookedShapeDirty = true;
            return _cookedStaticShape != nullptr;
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
            if ( const TransformComponent* tComp = getParent().parentSGN()->get<TransformComponent>(); !_worldSpaceCollider && tComp != nullptr )
            {
                const TransformValues nodeWorld = PendingWorldTransform(*tComp);
                if (_terrainCollider)
                {
                    if (!ensureCookedTerrainShape())
                    {
                        return;
                    }
                    // A repaired pose after a tick suspension still waits for frame-start syncShapeFromSceneNode.
                    if (!TerrainMayRejoinBeforeFrameStart(_terrainPoseSuspended,
                                                          IsValidTerrainPose(nodeWorld, *_cookedStaticShape.GetPtr())))
                    {
                        return;
                    }
                }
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

            // Bodies sleeping on this one lost their support; nothing rests on a non-blocking one
            if ( _group != PhysicsGroup::GROUP_NON_BLOCKING )
            {
                wakeBodiesAround( bodyInterface, previousBounds );
            }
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
        void pushNodeEditToDynamicBody(JPH::BodyInterface& bodyInterface, const TransformValues& nodeWorld)
        {
            constexpr F32 rotationTolerance = 1e-5f;

            const U64 previouslySeenGeneration = _seenGeneration;
            _seenGeneration = *_writeBackGeneration;

            // An authored local change wins outright: the tolerance below only absorbs float round-trip noise and would
            // swallow small edits far from the origin
            const TransformValues localNow = pendingLocal();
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
                    recordSyncState();
                    _metrics->noteSyncMatched();
                    return;
                }

                if (ancestorMovedBySimulation(previouslySeenGeneration))
                {
                    writeBodyPoseToNode(bodyInterface);
                    _metrics->noteSyncRebased();
                    return;
                }
            }

            bodyInterface.SetPositionAndRotation(_bodyID, toJoltVec3(nodeWorld._translation), toJoltQuat(nodeWorld._orientation), JPH::EActivation::Activate);
            recordSyncState();
            _metrics->noteSyncTeleported();
        }

        /// Rebuilds the collider when the node's world scale, primitive bounds, or terrain height data change.
        /// A degenerate result suspends the body (see updateWorldMembership) instead of keeping a stale collider.
        void pushNodeShape(JPH::BodyInterface& bodyInterface, const float3& worldScale)
        {
            const SceneGraphNode* node = getParent().parentSGN();
            const BoundingBox localBounds = node != nullptr ? node->getNode().getBounds() : BoundingBox{};
            const bool heightReady = !_terrainCollider || ensureCookedTerrainShape();
            // ensureCookedTerrainShape may have already replaced the cooked field on this call or an
            // earlier frame-start step; _cookedShapeDirty keeps that rebuild from early-outing here.
            const bool cookedChanged = _cookedShapeDirty || (_terrainCollider && !heightReady);
            _cookedShapeDirty = false;
            if (!cookedChanged && worldScale == _syncedScale && localBounds == _shapeBounds)
            {
                return;
            }

            // Recorded even when no shape can be built, so a degenerate node is not retried every frame
            _syncedScale = worldScale;
            _shapeBounds = localBounds;

            if (_terrainCollider && !heightReady)
            {
                _shapeSuspended = true;
                return;
            }

            const JPH::ShapeRefC shape = _cookedStaticShape != nullptr
                ? ScaleStaticShape(*_cookedStaticShape.GetPtr(), worldScale)
                : CreatePrimitiveShape( node->getNode().collisionGeometry(), worldScale );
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
        JPH::ShapeRefC _cookedStaticShape;
        BoundingBox _shapeBounds;
        quatf _syncedOrientation;
        float3 _syncedPosition;
        float3 _syncedScale;
        PhysicsAPIWrapper* _metrics = nullptr;
        JPH::PhysicsSystem* _physicsSystem = nullptr;
        JPH::BodyIDVector* _wakeScratch = nullptr;
        const U64* _writeBackGeneration = nullptr;
        JoltShapeCache* _shapeCache = nullptr;
        /// Write-back generation in which the simulation last moved this node
        U64 _movedGeneration = 0u;
        /// Write-back generation current at this body's last sync; ancestors moved after it explain inherited motion
        U64 _seenGeneration = 0u;
        U64 _cookedHeightRevision = 0u;
        JPH::BodyID _bodyID;
        PhysicsGroup _group = PhysicsGroup::GROUP_STATIC;
        JPH::EMotionType _motionType = JPH::EMotionType::Static;
        bool _inWorld = true;
        bool _sceneActive = true;
        bool _shapeSuspended = false;
        bool _poseCacheValid = true;
        bool _syncRecorded = false;
        bool _cookedShapeDirty = false;
        const bool _terrainCollider;
        const bool _worldSpaceCollider;
        bool _terrainPoseSuspended = false;
#if defined(ENABLE_UNIT_TESTING)
        /// Stands in for the scene node in tests: the node's local pose under a fixed parent world pose or under another test body's node
        struct TestNode
        {
            TransformValues   _local{};
            TransformValues   _parentWorld{};
            PhysicsAssetJolt* _parent = nullptr;
            bool              _active = false;
        };
        TestNode _testNode;

        [[nodiscard]] TransformValues testParentWorld() const
        {
            if ( _testNode._parent == nullptr )
            {
                return _testNode._parentWorld;
            }
            TransformValues parentWorld{};
            return _testNode._parent->pendingNodeWorld( parentWorld ) ? parentWorld : TransformValues{};
        }

        bool _testPoseActive = false;
        bool _testClearHeightData = false;
        bool _testReloadHeightData = false;
        TransformValues _testPendingWorld{};
        BoundingBox _testLocalBounds{};
        vector<VertexBuffer::Vertex> _testReloadVertices;
        vec2<U16> _testReloadDimensions{};
#endif
    };

    /// Fluid nodes own a buoyancy volume instead of a body, so they use no body capacity and are invisible to queries
    class PhysicsFluidVolumeJolt final : public PhysicsAsset
    {
    public:
        PhysicsFluidVolumeJolt(RigidBodyComponent& parent, JoltFluidVolumes& volumes)
            : PhysicsAsset(parent)
            , _volumes(volumes)
            , _slot(volumes.acquire())
            , _ignored(parent.physicsCollisionGroup() == PhysicsGroup::GROUP_IGNORE)
        {
            _volumes.setActive(_slot, !_ignored);
            syncShapeFromSceneNode();
        }

        ~PhysicsFluidVolumeJolt() override
        {
            _volumes.release(_slot);
        }

        void syncShapeFromSceneNode() override
        {
            const SceneGraphNode* node = getParent().parentSGN();
            if (node == nullptr)
            {
                return;
            }

            const CollisionGeometry geometry = node->getNode().collisionGeometry();
            if ( geometry._fluid == nullptr )
            {
                return;
            }

            PhysicsFluidSettings settings = *geometry._fluid;
            const bool corrected = SanitizePhysicsFluidSettings(settings);
            if (corrected && !_settingsWarned)
            {
                Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_FLUID_VOLUME_HAS_OUT_RANGE_BUOYANCY" ), node->name().c_str());
            }
            _settingsWarned = corrected;
            _volumes.setShown( _slot, getParent().showCollider() );

            const BoundsComponent* bounds = node->get<BoundsComponent>();
            auto valid = _volumes.update(_slot, bounds != nullptr ? bounds->getBoundingBox() : BoundingBox(VECTOR3_ZERO, VECTOR3_ZERO), settings);
            DIVIDE_UNUSED(valid);
        }

        void sceneActive(const bool state) override
        {
            _sceneActive = state;
            _volumes.setActive(_slot, _sceneActive && !_ignored);
        }

        void physicsCollisionGroup(const PhysicsGroup group) override
        {
            _ignored = group == PhysicsGroup::GROUP_IGNORE;
            _volumes.setActive(_slot, _sceneActive && !_ignored);
        }

    private:
        JoltFluidVolumes& _volumes;
        U32 _slot = 0u;
        bool _ignored = false;
        bool _sceneActive = true;
        bool _settingsWarned = false;
    };

    namespace
    {
        /// Tags a character's address in Jolt user data; body assets are 8-byte aligned, so their low bit is always clear
        constexpr JPH::uint64 CHARACTER_USER_DATA_TAG = 1u;

        [[nodiscard]] JPH::uint64 CharacterUserData(const PhysicsCharacterJolt* character) noexcept
        {
            return reinterpret_cast<JPH::uint64>(character) | CHARACTER_USER_DATA_TAG;
        }

        [[nodiscard]] PhysicsCharacterJolt* CharacterFromUserData(const JPH::uint64 userData) noexcept
        {
            return (userData & CHARACTER_USER_DATA_TAG) != 0u ? reinterpret_cast<PhysicsCharacterJolt*>(userData & ~CHARACTER_USER_DATA_TAG) : nullptr;
        }

        [[nodiscard]] PhysicsAssetJolt* AssetFromUserData(const JPH::uint64 userData) noexcept
        {
            return (userData & CHARACTER_USER_DATA_TAG) == 0u ? reinterpret_cast<PhysicsAssetJolt*>(userData) : nullptr;
        }

        /// The scene node a body in the world belongs to, or null when it has none
        [[nodiscard]] const SceneGraphNode* NodeFromUserData(JPH::uint64 userData);

        /// Lets a character pass through the nodes its component ignores
        class CharacterBodyFilter final : public JPH::BodyFilter
        {
        public:
            explicit CharacterBodyFilter(const CharacterControllerComponent& controller) noexcept
                : _controller(controller)
            {
            }

            [[nodiscard]] bool ShouldCollideLocked(const JPH::Body& body) const override
            {
                const std::span<const I64> ignored = _controller.ignoredNodes();
                if (ignored.empty())
                {
                    return true;
                }

                const SceneGraphNode* node = NodeFromUserData(body.GetUserData());
                return node == nullptr || std::find(ignored.begin(), ignored.end(), node->getGUID()) == ignored.end();
            }

        private:
            const CharacterControllerComponent& _controller;
        };

        /// Writes Jolt state into fixed storage. Fails, instead of growing, when it does not fit; nothing reads it back while saving.
        class CharacterStateWriter final : public JPH::StateRecorder
        {
        public:
            explicit CharacterStateWriter(const std::span<Byte> storage) noexcept
                : _storage(storage)
            {
            }

            void WriteBytes(const void* data, const size_t byteCount) override
            {
                if (_failed || byteCount > _storage.size() - _size)
                {
                    _failed = true;
                    return;
                }
                std::memcpy(_storage.data() + _size, data, byteCount);
                _size += byteCount;
            }

            void ReadBytes([[maybe_unused]] void* dataOut, [[maybe_unused]] const size_t byteCount) override { _failed = true; }
            [[nodiscard]] bool IsEOF() const override { return false; }
            [[nodiscard]] bool IsFailed() const override { return _failed; }
            [[nodiscard]] size_t size() const noexcept { return _size; }

        private:
            std::span<Byte> _storage;
            size_t _size = 0u;
            bool _failed = false;
        };

        /// Bump when the bytes PhysicsCharacterJolt::saveState writes change meaning or order
        constexpr U64 CHARACTER_CONTACT_REVISION = 1u;

        /// Jolt decides the layout of its own part, so its version belongs to it
        [[nodiscard]] U64 CharacterContactLayout() noexcept
        {
            using namespace JPH;
            return static_cast<U64>(JPH_VERSION_ID) ^ (CHARACTER_CONTACT_REVISION << 56u);
        }

        [[nodiscard]] U64 CharacterContactChecksum(const PhysicsCharacterContacts& contacts) noexcept
        {
            return JPH::HashBytes(contacts._bytes.data(), contacts._byteCount);
        }

        /// Reads back what CharacterStateWriter wrote. Reads past the end give zeros.
        class CharacterStateReader final : public JPH::StateRecorder
        {
        public:
            explicit CharacterStateReader(const std::span<const Byte> storage) noexcept
                : _storage(storage)
            {
            }

            void ReadBytes(void* dataOut, const size_t byteCount) override
            {
                if (_failed || byteCount > _storage.size() - _offset)
                {
                    _failed = true;
                    std::memset(dataOut, 0, byteCount);
                    return;
                }
                std::memcpy(dataOut, _storage.data() + _offset, byteCount);
                _offset += byteCount;
            }

            void WriteBytes([[maybe_unused]] const void* data, [[maybe_unused]] const size_t byteCount) override { _failed = true; }
            [[nodiscard]] bool IsEOF() const override { return _failed; }
            [[nodiscard]] bool IsFailed() const override { return _failed; }
            [[nodiscard]] bool isComplete() const noexcept { return !_failed && _offset == _storage.size(); }

        private:
            std::span<const Byte> _storage;
            size_t _offset = 0u;
            bool _failed = false;
        };

        /// Lets a restore put back a ground state that a new contact search would judge differently, such as mid-way up a stair step
        class RestorableCharacter final : public JPH::CharacterVirtual
        {
        public:
            using JPH::CharacterVirtual::CharacterVirtual;

            void ground(const EGroundState state, const JPH::Vec3Arg normal) noexcept
            {
                mGroundState  = state;
                mGroundNormal = normal;
            }
        };

        /// Upright shape with its bottom at the origin, so the character's position is its feet. fraction scales it about its centre.
        [[nodiscard]] JPH::ShapeRefC CreateCharacterShape(const PhysicsCharacterSettings& settings, const F32 fraction)
        {
            const F32 radius = settings._radius * fraction;
            const F32 halfHeight = settings._height * fraction * 0.5f;
            const F32 convexRadius = std::min(JPH::cDefaultConvexRadius, 0.5f * std::min(radius, halfHeight));

            JPH::ShapeRefC core;
            switch (settings._shape)
            {
                case CharacterShape::CYLINDER:
                    core = new JPH::CylinderShape(halfHeight, radius, convexRadius);
                    break;
                case CharacterShape::BOX:
                    core = new JPH::BoxShape(JPH::Vec3(radius, halfHeight, radius), convexRadius);
                    break;
                case CharacterShape::CAPSULE:
                case CharacterShape::COUNT:
                default:
                {
                    const F32 halfCylinder = halfHeight - radius;
                    core = halfCylinder > 0.f ? JPH::ShapeRefC(new JPH::CapsuleShape(halfCylinder, radius)) : JPH::ShapeRefC(new JPH::SphereShape(radius));
                } break;
            }

            return new JPH::RotatedTranslatedShape(JPH::Vec3(0.f, settings._height * 0.5f, 0.f), JPH::Quat::sIdentity(), core);
        }

        /// Contacts below this plane (character space) support the character: the bottom cap of a capsule, the lower part otherwise
        [[nodiscard]] JPH::Plane CharacterSupportingVolume(const PhysicsCharacterSettings& settings) noexcept
        {
            return JPH::Plane(JPH::Vec3::sAxisY(), -std::min(settings._radius, settings._height * 0.5f));
        }

        [[nodiscard]] bool SameCharacterShape(const PhysicsCharacterSettings& lhs, const PhysicsCharacterSettings& rhs) noexcept
        {
            return lhs._shape == rhs._shape && lhs._radius == rhs._radius && lhs._height == rhs._height;
        }

        /// Only boxes turn with the node, and only around the up axis
        [[nodiscard]] JPH::Quat CharacterRotation(const PhysicsCharacterSettings& settings, const quatf& nodeOrientation)
        {
            if (settings._shape != CharacterShape::BOX)
            {
                return JPH::Quat::sIdentity();
            }

            JPH::Vec3 forward = toJoltQuat(nodeOrientation).RotateAxisZ();
            forward.SetY(0.f);
            if (forward.LengthSq() < 1e-8f)
            {
                return JPH::Quat::sIdentity();
            }
            return JPH::Quat::sRotation(JPH::Vec3::sAxisY(), std::atan2(forward.GetX(), forward.GetZ()));
        }

        [[nodiscard]] CharacterGroundState ToGroundState(const JPH::CharacterBase::EGroundState state) noexcept
        {
            switch (state)
            {
                case JPH::CharacterBase::EGroundState::OnGround: return CharacterGroundState::ON_GROUND;
                case JPH::CharacterBase::EGroundState::OnSteepGround: return CharacterGroundState::ON_STEEP_GROUND;
                case JPH::CharacterBase::EGroundState::NotSupported: return CharacterGroundState::NOT_SUPPORTED;
                case JPH::CharacterBase::EGroundState::InAir:
                default: return CharacterGroundState::IN_AIR;
            }
        }

        [[nodiscard]] JPH::CharacterBase::EGroundState ToJoltGroundState(const CharacterGroundState state) noexcept
        {
            switch (state)
            {
                case CharacterGroundState::ON_GROUND: return JPH::CharacterBase::EGroundState::OnGround;
                case CharacterGroundState::ON_STEEP_GROUND: return JPH::CharacterBase::EGroundState::OnSteepGround;
                case CharacterGroundState::NOT_SUPPORTED: return JPH::CharacterBase::EGroundState::NotSupported;
                case CharacterGroundState::IN_AIR:
                case CharacterGroundState::COUNT:
                default: return JPH::CharacterBase::EGroundState::InAir;
            }
        }
    }

    /// Kinematic character: a JPH::CharacterVirtual moved by sweeps, plus an optional kinematic inner body on the MOVING layer that
    /// gives it presence for ray queries and other bodies. The backend updates it before each PhysicsSystem::Update, unless the
    /// game steps it.
    class PhysicsCharacterJolt final : public PhysicsCharacter
    {
    public:
        /// settings must be sanitized; settingsCorrected says whether sanitizing changed them (already logged)
        PhysicsCharacterJolt(CharacterControllerComponent& parent, PhysicsJolt& backend, const PhysicsCharacterSettings& settings,
                             const bool settingsCorrected, const float3& feet, const quatf& nodeOrientation)
            : PhysicsCharacter(parent)
            , _backend(backend)
            , _bodyFilter(parent)
            , _settings(settings)
            , _requestedSettings(settings)
            , _lastPosition(feet)
            , _hasInnerBody(parent.innerBody())
            , _settingsWarned(settingsCorrected)
        {
            // The last accepted shape survives deactivation; the requested one is fit-checked after creation
            const PhysicsCharacterSettings* accepted = acceptedShape();
            const bool restoreAccepted = accepted != nullptr && !SameCharacterShape(*accepted, settings);
            if (restoreAccepted)
            {
                _settings._shape = accepted->_shape;
                _settings._radius = accepted->_radius;
                _settings._height = accepted->_height;
            }

            JPH::CharacterVirtualSettings characterSettings;
            const PreparedShape& shape = preparedShape(_settings);
            characterSettings.mShape = shape._outer;
            characterSettings.mInnerBodyShape = shape._inner;
            characterSettings.mInnerBodyLayer = Layers::MOVING;
            characterSettings.mUp = JPH::Vec3::sAxisY();
            characterSettings.mMaxSlopeAngle = JPH::DegreesToRadians(settings._maxSlopeDegrees);
            characterSettings.mSupportingVolume = CharacterSupportingVolume(_settings);
            characterSettings.mMass = settings._mass;
            characterSettings.mMaxStrength = settings._pushStrength;

            _character = new RestorableCharacter(&characterSettings, toJoltVec3(feet), CharacterRotation(_settings, nodeOrientation),
                                                 CharacterUserData(this), _backend._physicsSystem.get());
            _backend._characters.push_back(this);
            _backend._broadPhaseDirty = true;
            refreshContacts();

            bool rejected = false;
            if (restoreAccepted)
            {
                if (tryInstallShape(settings, &nodeOrientation))
                {
                    _settings._shape = settings._shape;
                    _settings._radius = settings._radius;
                    _settings._height = settings._height;
                    _character->SetSupportingVolume(CharacterSupportingVolume(_settings));
                }
                else
                {
                    rejected = true;
                }
            }
            publishShapeChangeRejected(rejected);
            publishAcceptedShape(_settings);
            publishCurrentState(requestedVelocity());
        }

        ~PhysicsCharacterJolt() override
        {
            // Destroying the character removes its inner body from the world
            _character = nullptr;
            const auto it = std::find(_backend._characters.begin(), _backend._characters.end(), this);
            if (it != _backend._characters.end())
            {
                _backend._characters.erase(it);
            }
        }

        void syncSettings() override
        {
            assertOutsideStep();

            PhysicsCharacterSettings requested = getParent().settings();
            const bool corrected = SanitizePhysicsCharacterSettings(requested);
            if (corrected && !_settingsWarned)
            {
                Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_CHARACTER_HAS_OUT_RANGE_CONTROLLER" ), nodeName());
            }
            _settingsWarned = corrected;
            applySettings(requested);
        }

        void syncPoseFromSceneNode() override
        {
#if defined(ENABLE_UNIT_TESTING)
            if (_testNode._active)
            {
                const TransformValues parentWorld = _testNode.parentWorld();
                const TransformValues world = ComposeWorldTransform(_testNode._local, &parentWorld, false);
                if (syncPose(world._translation, world._orientation))
                {
                    ++_testNode._teleports;
                }
                return;
            }
#endif
            const SceneGraphNode* node = getParent().parentSGN();
            const TransformComponent* tComp = node != nullptr ? node->get<TransformComponent>() : nullptr;
            if (tComp == nullptr)
            {
                return;
            }

            const TransformValues world = PendingWorldTransform(*tComp);
            auto teleported = syncPose(world._translation, world._orientation);
            DIVIDE_UNUSED(teleported);
        }

        /// The physics tick's sequence for this character alone, with the settings sync that otherwise runs at frame start
        void step(const U64 simulatedStepUS) override
        {
            PROFILE_SCOPE_AUTO(Profiler::Category::Physics);

            const bool measure = RenderSmokeTest::PerfModeRequested();
            const auto stepStart = measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

            syncSettings();
            syncPoseFromSceneNode();
            update(Time::MicrosecondsToSeconds<F32>(simulatedStepUS), _backend._physicsSystem->GetGravity());
            writeBack();

            if (measure) [[unlikely]]
            {
                _backend.noteStepUS(to_U64(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - stepStart).count()));
            }
        }

        void saveState(PhysicsCharacterState& stateOut) const override
        {
            assertOutsideStep();

            stateOut._position        = _lastPosition;
            stateOut._velocity        = requestedVelocity();
            stateOut._groundNormal    = getParent().groundNormal();
            stateOut._settings        = getParent().settings();
            stateOut._appliedSettings = _settings;

            stateOut._groundState     = getParent().groundState();
            stateOut._shapeChangeRejected = getParent().shapeChangeRejected();

            PhysicsCharacterContacts& contacts = stateOut._contacts;
            CharacterStateWriter writer(contacts._bytes);
            _character->SaveState(writer);
            writer.Write(_movedByNode);
            if (writer.IsFailed())
            {
                contacts = {};
                _backend.reportContactOverflow(nodeName());
                return;
            }

            // Equal characters give equal states, whatever stateOut held before
            std::fill(contacts._bytes.begin() + writer.size(), contacts._bytes.end(), Byte{ 0u });
            contacts._byteCount = to_U32(writer.size());
            contacts._worldID   = _backend._worldID;
            contacts._layout    = CharacterContactLayout();
            contacts._checksum  = CharacterContactChecksum(contacts);
        }

        bool restoreState(const PhysicsCharacterState& state) override
        {
            assertOutsideStep();

            if (!IsFinite(state._position) || !IsFinite(state._velocity) || !IsFinite(state._groundNormal) || state._groundState >= CharacterGroundState::COUNT)
            {
                return false;
            }

            PhysicsCharacterSettings requested = state._settings;
            PhysicsCharacterSettings applied = state._appliedSettings;
            const bool requestCorrected = SanitizePhysicsCharacterSettings(requested);
            const bool appliedCorrected = SanitizePhysicsCharacterSettings(applied);
            DIVIDE_UNUSED(requestCorrected);
            DIVIDE_UNUSED(appliedCorrected);

            // The character already stood there with this shape, so no fit check
            const bool installed = installShape(preparedShape(applied), FLT_MAX);
            DIVIDE_UNUSED(installed);
            _settings = applied;
            // The next sync sees any other request as new
            _requestedSettings = applied;
            applyTuning();

            const bool hasContacts = restoreContacts(state._contacts);
            if (!hasContacts)
            {
                _character->SetLinearVelocity(JPH::Vec3(state._velocity.x, state._velocity.y, state._velocity.z));
                _movedByNode = false;
            }

            // Moves the inner body too, which RestoreState leaves behind
            _character->SetPosition(toJoltVec3(state._position));
            _lastPosition = state._position;
            if (!hasContacts)
            {
                refreshContacts();
                _character->ground(ToJoltGroundState(state._groundState), JPH::Vec3(state._groundNormal.x, state._groundNormal.y, state._groundNormal.z));
            }

            restoreRequest(state._velocity, requested);
            publishShapeChangeRejected(state._shapeChangeRejected);
            publishAcceptedShape(_settings);
            publishCurrentState(state._velocity);
            writeBack();
            return true;
        }

        [[nodiscard]] bool hasInnerBody() const noexcept override { return _hasInnerBody; }

        void resetSimulationState() override
        {
            TransformValues world{};
            bool hasPose = false;
#if defined(ENABLE_UNIT_TESTING)
            if (_testNode._active)
            {
                const TransformValues parentWorld = _testNode.parentWorld();
                world                             = ComposeWorldTransform( _testNode._local, &parentWorld, false );
                hasPose                           = true;
            }
            else
#endif
            {
                const SceneGraphNode*     node  = getParent().parentSGN();
                const TransformComponent* tComp = node != nullptr ? node->get<TransformComponent>() : nullptr;
                if ( tComp != nullptr )
                {
                    world   = PendingWorldTransform( *tComp );
                    hasPose = true;
                }
            }

            if ( hasPose && IsFinite( world._translation ) )
            {
                _character->SetRotation( CharacterRotation( _settings, world._orientation ) );
                _character->SetPosition( toJoltVec3( world._translation ) );
                _lastPosition = world._translation;
                // The node already holds this position; writing it back would only add round-trip noise
                _writtenPosition = world._translation;
            }

            _character->SetLinearVelocity( JPH::Vec3::sZero() );
            _movedByNode = false;
            refreshContacts();
            publishState( float3{}, CharacterGroundState::IN_AIR, float3{}, float3{}, 0.f );
        }

        /// Applies sanitized settings. A shape the world has no room for is rejected and tried again at every later sync
        /// until it fits or the request changes, so a blocked stand-up completes once the way is clear.
        void applySettings(const PhysicsCharacterSettings& requested)
        {
            if (requested == _requestedSettings && SameCharacterShape(requested, _settings))
            {
                publishShapeChangeRejected(false); // a restored state can bring a rejection with it
                return;
            }
            _requestedSettings = requested;

            PhysicsCharacterSettings next = requested;
            if (!SameCharacterShape(requested, _settings))
            {
                quatf orientation;
                const bool orientationKnown = pendingNodeOrientation(orientation);
                if (tryInstallShape(requested, orientationKnown ? &orientation : nullptr))
                {
                    publishShapeChangeRejected(false);
                }
                else
                {
                    next._shape = _settings._shape;
                    next._radius = _settings._radius;
                    next._height = _settings._height;
                    publishShapeChangeRejected(true);
                }
            }
            else
            {
                publishShapeChangeRejected(false);
            }

            _settings = next;
            publishAcceptedShape(_settings);
            applyTuning();
        }

        /// The node's pending world orientation, so a candidate shape is checked at the yaw it will have
        [[nodiscard]] bool pendingNodeOrientation(quatf& orientationOut) const
        {
#if defined(ENABLE_UNIT_TESTING)
            if (_testNode._active)
            {
                const TransformValues parentWorld = _testNode.parentWorld();
                orientationOut = ComposeWorldTransform(_testNode._local, &parentWorld, false)._orientation;
                return true;
            }
#endif
            const SceneGraphNode* node = getParent().parentSGN();
            const TransformComponent* tComp = node != nullptr ? node->get<TransformComponent>() : nullptr;
            if (tComp == nullptr)
            {
                return false;
            }
            orientationOut = PendingWorldTransform(*tComp)._orientation;
            return true;
        }

        /// Installs the shape when the world has room for it at the given yaw; otherwise shape, rotation and inner body stay as they were
        [[nodiscard]] bool tryInstallShape(const PhysicsCharacterSettings& requested, const quatf* nodeOrientation)
        {
            const JPH::Quat previousRotation = _character->GetRotation();
            if (nodeOrientation != nullptr)
            {
                _character->SetRotation(CharacterRotation(requested, *nodeOrientation));
            }

            const F32 maxPenetration = 1.5f * _backend._physicsSystem->GetPhysicsSettings().mPenetrationSlop;
            if (!installShape(preparedShape(requested), maxPenetration))
            {
                _character->SetRotation(previousRotation);
                return false;
            }
            return true;
        }

        /// Teleports to feet when it differs from where the controller last left the character. Returns true on a teleport.
        bool syncPose(const float3& feet, const quatf& nodeOrientation)
        {
            const JPH::Quat rotation = CharacterRotation(_settings, nodeOrientation);
            if (!rotation.IsClose(_character->GetRotation()))
            {
                _character->SetRotation(rotation);
            }

            if (!IsFinite(feet))
            {
                return false;
            }

            const float3 delta = feet - _lastPosition;
            const F32 tolerance = PositionTolerance(feet);
            if (delta.x * delta.x + delta.y * delta.y + delta.z * delta.z <= tolerance * tolerance)
            {
                return false;
            }

            _character->SetPosition(toJoltVec3(feet));
            _lastPosition = feet;
            _movedByNode = true;
            refreshContacts();
            return true;
        }

        /// One simulated step, before PhysicsSystem::Update
        void update(const F32 deltaTimeSec, const JPH::Vec3 sceneGravity)
        {
            using EGroundState = JPH::CharacterBase::EGroundState;

            // Bodies moved by pose sync since the last step; the cached ground velocity predates them
            _character->UpdateGroundVelocity();

            const EGroundState ground = _character->GetGroundState();
            const bool onGround = ground == EGroundState::OnGround;
            const bool steep = ground == EGroundState::OnSteepGround;
            const bool holdsPosition = onGround || (steep && !_settings._slideOnSteep);
            // A node moved this tick (with a moving parent, for example) has already been carried; adding the ground's
            // velocity as well would move the character twice
            const JPH::Vec3 carriedVelocity = (onGround || steep) && !_movedByNode ? _character->GetGroundVelocity() : JPH::Vec3::sZero();
            const JPH::Vec3 gravity = sceneGravity * _settings._gravityScale;

            const float3& requested = requestedVelocity();
            JPH::Vec3 velocity(requested.x, requested.y, requested.z);
            const bool leavesGround = velocity.GetY() >= Config::Physics::CHARACTER_LEAVE_GROUND_SPEED;
            if (holdsPosition && !leavesGround)
            {
                velocity.SetY(0.f);
            }
            velocity += carriedVelocity;
            if (steep)
            {
                velocity = _character->CancelVelocityTowardsSteepSlopes(velocity);
            }
            if (onGround && !leavesGround)
            {
                // Only the part of gravity that presses into walkable ground: the part along the slope would make a
                // character standing still creep downhill
                const JPH::Vec3 groundNormal = _character->GetGroundNormal();
                velocity += groundNormal * (gravity.Dot(groundNormal) * deltaTimeSec);
            }
            else if (!(steep && !_settings._slideOnSteep))
            {
                velocity += gravity * deltaTimeSec;
            }
            _character->SetLinearVelocity(velocity);

            const JPH::RVec3 positionBefore = _character->GetPosition();

            JPH::CharacterVirtual::ExtendedUpdateSettings updateSettings;
            updateSettings.mStickToFloorStepDown = JPH::Vec3(0.f, -_settings._floorStickDistance, 0.f);
            updateSettings.mWalkStairsStepUp = JPH::Vec3(0.f, _settings._stepHeight, 0.f);
            _character->ExtendedUpdate(deltaTimeSec,                                                             //inDeltaTime
                                       gravity,                                                                  //inGravity
                                       updateSettings,                                                           //inSettings
                                       _backend._physicsSystem->GetDefaultBroadPhaseLayerFilter(Layers::MOVING), //inBroadPhaseLayerFilter
                                       _backend._physicsSystem->GetDefaultLayerFilter(Layers::MOVING),           //inObjectLayerFilter
                                       _bodyFilter,                                                              //inBodyFilter
                                       {},                                                                       //inShapeFilter
                                       *_backend._allocator);                                                    //inAllocator

            _lastPosition = fromJoltVec3(_character->GetPosition());

            // What the collision sweep actually achieved, not what was asked for. The teleport that preceded this step is
            // excluded because the step starts from the teleported position.
            float3 resolved = requested;
            if (deltaTimeSec > 0.f)
            {
                const JPH::Vec3 achieved = JPH::Vec3(_character->GetPosition() - positionBefore) / deltaTimeSec - carriedVelocity;
                resolved = float3(achieved.GetX(), achieved.GetY(), achieved.GetZ());

                // Floor snaps and stair steps move the character vertically without it moving; only a jump or a fall is vertical motion
                const EGroundState groundAfter = _character->GetGroundState();
                const bool heldAfter = groundAfter == EGroundState::OnGround || (groundAfter == EGroundState::OnSteepGround && !_settings._slideOnSteep);
                if (heldAfter && !leavesGround)
                {
                    resolved.y = 0.f;
                }
            }
            publishCurrentState(resolved);
            _movedByNode = false;
        }

        /// Scene-graph depth of the node, so write-back can run parents first
        [[nodiscard]] U32 writeBackDepth() const
        {
#if defined(ENABLE_UNIT_TESTING)
            if (_testNode._active)
            {
                return _testNode._depth;
            }
#endif
            const SceneGraphNode* node = getParent().parentSGN();
            return node != nullptr ? SceneDepth(*node) : 0u;
        }

        /// Writes the character's position into its node; rotation and scale stay the node's
        void writeBack()
        {
#if defined(ENABLE_UNIT_TESTING)
            if (_testNode._active)
            {
                const TransformValues parentWorld = _testNode.parentWorld();
                TransformValues world = ComposeWorldTransform(_testNode._local, &parentWorld, false);
                if (writtenAndInSync(world._translation))
                {
                    return;
                }
                world._translation = _lastPosition;
                TransformValues local;
                if (TryReparentTransform(world, nullptr, &parentWorld, false, local))
                {
                    _testNode._local._translation = local._translation;
                    _writtenPosition = _lastPosition;
                }
                return;
            }
#endif
            SceneGraphNode* node = getParent().parentSGN();
            TransformComponent* tComp = node != nullptr ? node->get<TransformComponent>() : nullptr;
            if (tComp == nullptr)
            {
                return;
            }

            TransformValues world = PendingWorldTransform(*tComp);
            // A moved parent changes the node's world position even when the character stood still
            if (writtenAndInSync(world._translation))
            {
                return;
            }
            world._translation = _lastPosition;

            const SceneGraphNode* parentNode = node->parent();
            const TransformComponent* parentTransform = parentNode != nullptr ? parentNode->get<TransformComponent>() : nullptr;
            const TransformValues parentWorld = parentTransform != nullptr ? PendingWorldTransform(*parentTransform) : TransformValues{};

            TransformValues local;
            if (TryReparentTransform(world, nullptr, parentTransform != nullptr ? &parentWorld : nullptr,
                                     tComp->rotationMode() == TransformComponent::RotationMode::LOCAL, local))
            {
                tComp->setPosition(local._translation);
                _writtenPosition = _lastPosition;
            }
        }

#if defined(ENABLE_UNIT_TESTING)
        /// Stands in for the scene node in tests: a parent world pose (or another stand-in as the parent) and the node's local pose under it
        struct TestNode
        {
            TransformValues _parentWorld{};
            TransformValues _local{};
            const TestNode* _parentNode = nullptr;
            U32 _depth = 0u;
            U32 _teleports = 0u;
            bool _active = false;

            [[nodiscard]] TransformValues parentWorld() const
            {
                if (_parentNode == nullptr)
                {
                    return _parentWorld;
                }
                const TransformValues grandparentWorld = _parentNode->parentWorld();
                return ComposeWorldTransform(_parentNode->_local, &grandparentWorld, false);
            }
        };
        TestNode _testNode;

        [[nodiscard]] float3 joltPosition() const
        {
            return fromJoltVec3( _character->GetPosition() );
        }
#endif

        [[nodiscard]] bool isSupported() const noexcept { return _character->IsSupported(); }

        /// Explosion push: the speed change an impulse at the character's centre gives it, capped at maxSpeedChange
        [[nodiscard]] bool applyRadialImpulse(const JPH::RVec3Arg centre, const F32 radius, const F32 peakImpulse, const F32 maxSpeedChange)
        {
            const JPH::RVec3 bodyCentre = _character->GetPosition() + JPH::Vec3(0.f, _settings._height * 0.5f, 0.f);
            const JPH::Vec3 offset = JPH::Vec3(bodyCentre - centre);
            const F32 distance = offset.Length();
            if (distance >= radius)
            {
                return false;
            }

            const JPH::Vec3 direction = distance > 1e-4f ? offset / distance : JPH::Vec3::sAxisY();
            const F32 speedChange = std::min(peakImpulse * (1.f - distance / radius) / _settings._mass, maxSpeedChange);
            CharacterControllerComponent& component = getParent();
            component.velocity(component.velocity() + fromJoltVec3(JPH::RVec3(direction * speedChange)));
            return true;
        }
        [[nodiscard]] JPH::BodyID innerBodyID() const noexcept { return _character->GetInnerBodyID(); }
        [[nodiscard]] const float3& position() const noexcept { return _lastPosition; }

    private:
        /// A physics step moves the bodies a character sweeps against, and other threads take part in it
        void assertOutsideStep() const
        {
            DIVIDE_ASSERT(Runtime::isMainThread(), "PhysicsCharacterJolt: characters belong to the game thread");
            DIVIDE_ASSERT(!_backend.isStepping(), "PhysicsCharacterJolt: a character cannot be changed inside the physics step");
        }

        [[nodiscard]] const char* nodeName() const noexcept
        {
            const SceneGraphNode* node = getParent().parentSGN();
            return node != nullptr ? node->name().c_str() : "unnamed";
        }

        /// False when the contacts have to be searched for again. Jolt trusts what it reads, down to the number of contacts it
        /// makes room for, so nothing reaches it unless this very world wrote it and it is unchanged.
        [[nodiscard]] bool restoreContacts(const PhysicsCharacterContacts& contacts)
        {
            if (contacts._byteCount == 0u)
            {
                return false;
            }

            if (contacts._byteCount > contacts._bytes.size() ||
                contacts._worldID != _backend._worldID ||
                contacts._layout != CharacterContactLayout() ||
                contacts._checksum != CharacterContactChecksum(contacts))
            {
                _backend.reportContactReject(nodeName());
                return false;
            }

            CharacterStateReader reader(std::span<const Byte>(contacts._bytes.data(), contacts._byteCount));
            _character->RestoreState(reader);
            reader.Read(_movedByNode);
            if (!reader.isComplete())
            {
                _backend.reportContactReject(nodeName());
                return false;
            }

            // A body may have left the world since. Its contact would hold the character to something that is gone.
            const JPH::BodyLockInterfaceNoLock& bodies = _backend._physicsSystem->GetBodyLockInterfaceNoLock();
            const auto isGone = [&bodies](const JPH::BodyID& bodyID) { return !bodyID.IsInvalid() && bodies.TryGetBody(bodyID) == nullptr; };
            if (isGone(_character->GetGroundBodyID()))
            {
                return false;
            }
            for (const JPH::CharacterContact& contact : _character->GetActiveContacts())
            {
                if (isGone(contact.mBodyB))
                {
                    return false;
                }
            }
            return true;
        }

        /// Collision shapes built for one shape and size
        struct PreparedShape
        {
            JPH::ShapeRefC _outer;
            /// Null without an inner body
            JPH::ShapeRefC _inner;
            /// Only the shape fields matter
            PhysicsCharacterSettings _settings{};
        };

        /// Keeps the last few shapes, so moving between them during a step, or retrying a blocked one, does not allocate.
        /// The result is valid until the next call.
        [[nodiscard]] const PreparedShape& preparedShape(const PhysicsCharacterSettings& settings)
        {
            for (const PreparedShape& shape : _preparedShapes)
            {
                if (shape._outer != nullptr && SameCharacterShape(shape._settings, settings))
                {
                    return shape;
                }
            }

            PreparedShape& shape = _preparedShapes[_nextPreparedShape];
            _nextPreparedShape = to_U8((_nextPreparedShape + 1u) % _preparedShapes.size());
            shape._outer    = CreateCharacterShape(settings, 1.f);
            shape._inner    = _hasInnerBody ? CreateCharacterShape(settings, Config::Physics::CHARACTER_INNER_BODY_FRACTION) : JPH::ShapeRefC{};
            shape._settings = settings;
            return shape;
        }

        /// False, changing nothing, when the shape would overlap the world by more than maxPenetration. FLT_MAX skips the check.
        [[nodiscard]] bool installShape(const PreparedShape& shape, const F32 maxPenetration)
        {
            if (!_character->SetShape(shape._outer.GetPtr(),                                                    //inShape
                                      maxPenetration,                                                           //inMaxPenetrationDepth
                                      _backend._physicsSystem->GetDefaultBroadPhaseLayerFilter(Layers::MOVING), //inBroadPhaseLayerFilter
                                      _backend._physicsSystem->GetDefaultLayerFilter(Layers::MOVING),           //inObjectLayerFilter
                                      _bodyFilter,                                                              //inBodyFilter
                                      {},                                                                       //inShapeFilter
                                      *_backend._allocator))                                                    //inAllocator
            {
                return false;
            }

            if (_hasInnerBody)
            {
                _character->SetInnerBodyShape(shape._inner.GetPtr());
            }
            return true;
        }

        /// Hands the settings in effect to Jolt, apart from the shape itself
        void applyTuning()
        {
            _character->SetMaxSlopeAngle(JPH::DegreesToRadians(_settings._maxSlopeDegrees));
            _character->SetSupportingVolume(CharacterSupportingVolume(_settings));
            _character->SetMass(_settings._mass);
            _character->SetMaxStrength(_settings._pushStrength);
        }

        /// Nothing to write: the node already holds what was last written and still sits at the character's feet
        [[nodiscard]] bool writtenAndInSync(const float3& nodeWorldPosition) const noexcept
        {
            if (_writtenPosition != _lastPosition)
            {
                return false;
            }
            const float3 delta = nodeWorldPosition - _lastPosition;
            const F32 tolerance = PositionTolerance(_lastPosition);
            return delta.x * delta.x + delta.y * delta.y + delta.z * delta.z <= tolerance * tolerance;
        }

        void refreshContacts()
        {
            _character->RefreshContacts(_backend._physicsSystem->GetDefaultBroadPhaseLayerFilter(Layers::MOVING),
                                        _backend._physicsSystem->GetDefaultLayerFilter(Layers::MOVING),
                                        _bodyFilter, {}, *_backend._allocator);
        }

        void publishCurrentState(const float3& velocity) const
        {
            const bool supported = _character->IsSupported();
            const JPH::Vec3 groundVelocity = supported ? _character->GetGroundVelocity() : JPH::Vec3::sZero();
            const JPH::Vec3 normal = supported ? _character->GetGroundNormal() : JPH::Vec3::sZero();
            publishState(velocity,
                         ToGroundState(_character->GetGroundState()),
                         float3(normal.GetX(), normal.GetY(), normal.GetZ()),
                         float3(groundVelocity.GetX(), groundVelocity.GetY(), groundVelocity.GetZ()),
                         _backend._fluidVolumes.submergedFraction(_lastPosition, _settings._height));
        }

        PhysicsJolt& _backend;
        std::array<PreparedShape, Config::Physics::CHARACTER_SHAPE_CACHE_SIZE> _preparedShapes{};
        CharacterBodyFilter _bodyFilter;
        JPH::Ref<RestorableCharacter> _character;
        /// Settings in effect; the shape fields lag the request while a shape change is rejected
        PhysicsCharacterSettings _settings;
        /// Last sanitized request; its shape differs from _settings only while the shape is rejected
        PhysicsCharacterSettings _requestedSettings;
        /// Where the controller last left the character, in world space
        float3 _lastPosition;
        /// The position last written into the node
        float3 _writtenPosition{ F32_MAX, F32_MAX, F32_MAX };
        U8 _nextPreparedShape = 0u; // the one replaced next
        bool _hasInnerBody = true;
        bool _settingsWarned = false;
        /// The node teleported the character since the last update
        bool _movedByNode = false;
    };

    namespace
    {
        const SceneGraphNode* NodeFromUserData(const JPH::uint64 userData)
        {
            if (const PhysicsCharacterJolt* character = CharacterFromUserData(userData))
            {
                return character->getParent().parentSGN();
            }

            const PhysicsAssetJolt* asset = AssetFromUserData(userData);
            return asset != nullptr && asset->isInWorld() ? asset->getParent().parentSGN() : nullptr;
        }
    }

    PhysicsJolt::PhysicsJolt( PlatformContext& context )
        : PhysicsAPIWrapper(context)
    {
    }

    PhysicsJolt::~PhysicsJolt()
    {
        static_cast<void>(closePhysicsAPI());
    }

    ErrorCode PhysicsJolt::initPhysicsAPI( [[maybe_unused]] const F32 simSpeed )
    {
        if ( _physicsSystem != nullptr )
        {
            // Live ragdolls must let go of the old world before a new one replaces it
            const bool closed = closePhysicsAPI();
            DIVIDE_UNUSED( closed );
        }

        JPH::Trace = TraceImpl;
        JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = AssertFailedImpl);

        JPH::RegisterDefaultAllocator();

        // Create a factory, this class is responsible for creating instances of classes based on their name or hash and is mainly used for deserialization of saved data.
        // It is not directly used here but still required.
        _factory = std::make_unique<JPH::Factory>();
        JPH::Factory::sInstance = _factory.get();

        JPH::RegisterTypes();
        _shapeCache = std::make_unique<JoltShapeCache>();
        Configuration::Physics& physicsConfig = context().config().physics;
        _maxBodies = ClampCapacity("maxBodies", physicsConfig.maxBodies);
        _maxBodyPairs = ClampCapacity("maxBodyPairs", physicsConfig.maxBodyPairs);
        _maxContactConstraints = ClampCapacity("maxContactConstraints", physicsConfig.maxContactConstraints);
        const size_t scratchBytes = StepScratchBytes( _maxBodies, _maxContactConstraints );
        _tempAllocatorMiB = to_U32( scratchBytes / Bytes::Mega<size_t>( 1u ) );
        // Joints and characters have no configured limit. If they outgrow the block, the heap takes over instead of
        // Jolt aborting.
        _allocator = std::make_unique<JPH::TempAllocatorImplWithMallocFallback>( to_U32( scratchBytes ) );

        // At least one worker, also on a single core
        const U32 hwThreads = std::max(2u, Runtime::logicalCoreCount());
        _threadPool = std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs,
                                                                 JPH::cMaxPhysicsBarriers,
                                                                 to_I32(hwThreads - 1u));

        _physicsSystem = std::make_unique<JPH::PhysicsSystem>();

        _physicsSystem->Init(_maxBodies, cNumBodyMutexes, _maxBodyPairs, _maxContactConstraints, broad_phase_layer_interface, object_vs_broadphase_layer_filter, object_vs_object_layer_filter);

        // Not from the engine's generator, which a game may seed alike in two processes. Nothing simulated reads it.
        std::random_device entropy;
        _worldID = (to_U64(entropy()) << 32u) | entropy();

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
        _drags.fill({});
        while ( !_ragdolls.empty() )
        {
            _ragdolls.back()->detach();
        }
        _debugRenderer.reset();
        _shapeCache.reset();
        _physicsSystem.reset();
        _threadPool.reset();
        _allocator.reset();
        if (_factory != nullptr)
        {
            JPH::UnregisterTypes();
            JPH::Factory::sInstance = nullptr;
            _factory.reset();
        }
        _capacityWarned = false;
        _contactOverflowWarned = false;
        _contactRejectWarned = false;
        _shapeCacheReleasePending = false;

        return true;
    }

    void PhysicsJolt::frameStartedInternal(const U64 deltaTimeGameUS )
    {
        if (_shapeCacheReleasePending && _shapeCache != nullptr)
        {
            _shapeCache->releaseUnused();
            _shapeCacheReleasePending = false;
        }

        const F32 deltaTimeSec = Time::MicrosecondsToSeconds<F32>(deltaTimeGameUS);
        const I32 collisionSteps = CollisionStepsFor(deltaTimeSec, _sceneSettings._collisionStepsPerSecond);

        // Rebuilding the broad phase tree is only worthwhile after bodies were added
        if (_broadPhaseDirty)
        {
            _physicsSystem->OptimizeBroadPhase();
            _broadPhaseDirty = false;
        }

        noteBuoyantBodies(_fluidVolumes.applyBuoyancy(*_physicsSystem,
                                                      _physicsSystem->GetDefaultBroadPhaseLayerFilter(Layers::NON_MOVING),
                                                      _physicsSystem->GetDefaultLayerFilter(Layers::NON_MOVING),
                                                      deltaTimeSec));

        // Characters move before the rigid-body step, so the bodies they push react within this tick
        const JPH::Vec3 gravity = _physicsSystem->GetGravity();
        for (PhysicsCharacterJolt* character : _characters)
        {
            if (!character->isSteppedOnDemand())
            {
                character->update(deltaTimeSec, gravity);
            }
        }

        applyDrags(deltaTimeSec, gravity);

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

            auto* asset = AssetFromUserData(bodyInterface.GetUserData(bodyID));
            if (asset == nullptr || !asset->isValid())
            {
                continue;
            }

            _writeBackOrder.push_back( { asset, bodyID, asset->writeBackDepth() } );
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

        // After dynamic bodies, so a character under a simulated parent converts against the parent's new pose.
        // Parents first among characters too, without changing the simulation order in _characters.
        _characterWriteBackOrder.clear();
        for (size_t i = 0u; i < _characters.size(); ++i)
        {
            _characterWriteBackOrder.push_back({ _characters[i], _characters[i]->writeBackDepth(), to_U32(i) });
        }
        std::sort(_characterWriteBackOrder.begin(), _characterWriteBackOrder.end(), [](const CharacterWriteBackEntry& lhs, const CharacterWriteBackEntry& rhs) noexcept
        {
            return lhs._depth != rhs._depth ? lhs._depth < rhs._depth : lhs._index < rhs._index;
        });
        for (const CharacterWriteBackEntry& entry : _characterWriteBackOrder)
        {
            entry._character->writeBack();
        }
    }

    void PhysicsJolt::resetSimulationState()
    {
        _activeBodies.clear();
        _previousActiveBodies.clear();
        _writeBackBodies.clear();
        _writeBackOrder.clear();
        _characterWriteBackOrder.clear();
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
        _drags.fill({});
        _shapeCacheReleasePending = _shapeCache != nullptr;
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
            ._tempAllocatorMiB = _tempAllocatorMiB,
            ._fluidVolumes = _fluidVolumes.activeCount(),
            ._characters = to_U32(_characters.size()),
            ._groundedCharacters = to_U32(std::count_if(_characters.begin(), _characters.end(), [](const PhysicsCharacterJolt* character)
            {
                return character->isSupported();
            }))
        };
    }

    namespace
    {
        [[nodiscard]] JPH::BodyID DynamicBodyOf(const SceneGraphNode& node) noexcept
        {
            const RigidBodyComponent* rigidBody = node.get<RigidBodyComponent>();
            return rigidBody != nullptr ? JPH::BodyID{ rigidBody->dynamicBodyHandle() } : JPH::BodyID{};
        }

        [[nodiscard]] bool IsDynamicInWorld(const JPH::BodyInterface& bodyInterface, const JPH::BodyID bodyID)
        {
            return !bodyID.IsInvalid() && bodyInterface.IsAdded(bodyID) && bodyInterface.GetMotionType(bodyID) == JPH::EMotionType::Dynamic;
        }

        [[nodiscard]] JPH::Vec3 ClampLength(const JPH::Vec3 value, const F32 maxLength)
        {
            const F32 lengthSq = value.LengthSq();
            return lengthSq > maxLength * maxLength ? value * (maxLength / std::sqrt(lengthSq)) : value;
        }
    }

    bool PhysicsJolt::applyImpulse(const SceneGraphNode& node, const float3& impulse, const float3& worldPoint)
    {
        if (_physicsSystem == nullptr)
        {
            return false;
        }

        return applyImpulse(DynamicBodyOf(node), impulse, worldPoint);
    }

    bool PhysicsJolt::applyImpulse(const JPH::BodyID bodyID, const float3& impulse, const float3& worldPoint)
    {
        JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
        if (!IsDynamicInWorld(bodyInterface, bodyID))
        {
            return false;
        }

        bodyInterface.AddImpulse(bodyID, JPH::Vec3(toJoltVec3(impulse)), toJoltVec3(worldPoint));
        return true;
    }

    U32 PhysicsJolt::applyRadialImpulse(const float3& centre, const F32 radius, const F32 peakImpulse, const F32 maxSpeedChange)
    {
        if (_physicsSystem == nullptr || radius <= 0.f)
        {
            return 0u;
        }

        const JPH::RVec3 joltCentre = toJoltVec3(centre);
        JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> collector;
        _physicsSystem->GetBroadPhaseQuery().CollideSphere(JPH::Vec3(joltCentre), radius, collector,
                                                           _physicsSystem->GetDefaultBroadPhaseLayerFilter(Layers::MOVING),
                                                           _physicsSystem->GetDefaultLayerFilter(Layers::MOVING));

        U32 pushed = 0u;
        JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
        for (const JPH::BodyID bodyID : collector.mHits)
        {
            if (!IsDynamicInWorld(bodyInterface, bodyID))
            {
                continue;
            }

            const JPH::Vec3 offset = JPH::Vec3(bodyInterface.GetCenterOfMassPosition(bodyID) - joltCentre);
            const F32 distance = offset.Length();
            if (distance >= radius)
            {
                continue;
            }

            F32 inverseMass = 0.f;
            {
                const JPH::BodyLockRead lock(_physicsSystem->GetBodyLockInterface(), bodyID);
                if (!lock.Succeeded())
                {
                    continue;
                }
                inverseMass = lock.GetBody().GetMotionProperties()->GetInverseMass();
            }

            const JPH::Vec3 direction = distance > 1e-4f ? offset / distance : JPH::Vec3::sAxisY();
            F32 impulse = peakImpulse * (1.f - distance / radius);
            if (inverseMass > 0.f)
            {
                impulse = std::min(impulse, maxSpeedChange / inverseMass);
            }
            bodyInterface.AddImpulse(bodyID, direction * impulse);
            ++pushed;
        }

        for (PhysicsCharacterJolt* character : _characters)
        {
            if (character->applyRadialImpulse(joltCentre, radius, peakImpulse, maxSpeedChange))
            {
                ++pushed;
            }
        }

        return pushed;
    }

    bool PhysicsJolt::setLinearVelocity(const SceneGraphNode& node, const float3& velocity)
    {
        if (_physicsSystem == nullptr)
        {
            return false;
        }

        JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
        const JPH::BodyID bodyID = DynamicBodyOf(node);
        if (!IsDynamicInWorld(bodyInterface, bodyID))
        {
            return false;
        }

        bodyInterface.SetLinearVelocity(bodyID, JPH::Vec3(toJoltVec3(velocity)));
        bodyInterface.ActivateBody(bodyID);
        return true;
    }

    bool PhysicsJolt::beginDrag(const U8 slot, const SceneGraphNode& node, const float3& worldPoint)
    {
        return beginDrag(slot, DynamicBodyOf(node), worldPoint);
    }

    bool PhysicsJolt::beginDrag(const U8 slot, const JPH::BodyID bodyID, const float3& worldPoint)
    {
        if (slot >= _drags.size())
        {
            return false;
        }

        DragSlot& drag = _drags[slot];
        drag = {};
        if (_physicsSystem == nullptr)
        {
            return false;
        }

        const JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
        if (!IsDynamicInWorld(bodyInterface, bodyID))
        {
            return false;
        }

        drag._bodyID = bodyID;
        drag._localPoint = JPH::Vec3(bodyInterface.GetCenterOfMassTransform(bodyID).InversedRotationTranslation() * toJoltVec3(worldPoint));
        drag._target = toJoltVec3(worldPoint);
        return true;
    }

    void PhysicsJolt::dragTarget(const U8 slot, const float3& target, const PhysicsDragMode mode)
    {
        if (slot < _drags.size() && !_drags[slot]._bodyID.IsInvalid())
        {
            _drags[slot]._target = toJoltVec3(target);
            _drags[slot]._mode = mode;
            _drags[slot]._hasTarget = true;
        }
    }

    void PhysicsJolt::endDrag(const U8 slot)
    {
        if (slot < _drags.size())
        {
            _drags[slot] = {};
        }
    }

    bool PhysicsJolt::dragGrabPoint(const U8 slot, float3& pointOut) const
    {
        if (slot >= _drags.size() || _physicsSystem == nullptr)
        {
            return false;
        }

        const DragSlot& drag = _drags[slot];
        const JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
        if (!IsDynamicInWorld(bodyInterface, drag._bodyID))
        {
            return false;
        }

        pointOut = fromJoltVec3(bodyInterface.GetCenterOfMassTransform(drag._bodyID) * drag._localPoint);
        return true;
    }

    void PhysicsJolt::applyDrags(const F32 deltaTimeSec, const JPH::Vec3Arg gravity)
    {
        if (deltaTimeSec <= 0.f)
        {
            return;
        }

        JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
        for (DragSlot& drag : _drags)
        {
            if (drag._bodyID.IsInvalid())
            {
                continue;
            }
            if (!IsDynamicInWorld(bodyInterface, drag._bodyID))
            {
                drag = {};
                continue;
            }
            if (!drag._hasTarget)
            {
                continue;
            }

            const JPH::BodyID bodyID = drag._bodyID;
            const JPH::RMat44 comTransform = bodyInterface.GetCenterOfMassTransform(bodyID);
            const JPH::RVec3 grabPoint = comTransform * drag._localPoint;
            const JPH::Vec3 error = JPH::Vec3(drag._target - grabPoint);
            const JPH::Vec3 gravityStep = gravity * bodyInterface.GetGravityFactor(bodyID) * deltaTimeSec;

            if (drag._mode == PhysicsDragMode::CARRY)
            {
                // Without rotation the grab point moves with the centre of mass and reaches the target in one tick
                const JPH::Vec3 velocity = ClampLength(error / deltaTimeSec - gravityStep, Config::Physics::PLAY_TOOL_MAX_CARRY_SPEED);
                bodyInterface.SetLinearAndAngularVelocity(bodyID, velocity, JPH::Vec3::sZero());
                bodyInterface.ActivateBody(bodyID);
                continue;
            }

            // Critically damped spring on the grab point, applied through the body's effective mass there (a soft point constraint)
            const F32 omega = 2.f * JPH::JPH_PI * Config::Physics::PLAY_TOOL_SPRING_FREQUENCY_HZ;
            const JPH::Vec3 pointVelocity = bodyInterface.GetPointVelocity(bodyID, grabPoint);
            const JPH::Vec3 wanted = ClampLength((error * (omega * omega) - pointVelocity * (2.f * omega)) * deltaTimeSec,
                                                 Config::Physics::PLAY_TOOL_MAX_ACCELERATION * deltaTimeSec) - gravityStep;

            const JPH::Vec3 arm = JPH::Vec3(grabPoint - comTransform.GetTranslation());
            const JPH::Mat44 armCross = JPH::Mat44::sCrossProduct(arm);
            F32 inverseMass = 0.f;
            JPH::Mat44 inverseInertia = JPH::Mat44::sZero();
            {
                const JPH::BodyLockRead lock(_physicsSystem->GetBodyLockInterface(), bodyID);
                if (!lock.Succeeded())
                {
                    continue;
                }
                inverseMass = lock.GetBody().GetMotionProperties()->GetInverseMass();
                inverseInertia = lock.GetBody().GetInverseInertia();
            }
            const JPH::Mat44 effectiveMassInverse = JPH::Mat44::sScale(inverseMass) - armCross.Multiply3x3(inverseInertia).Multiply3x3(armCross);
            const JPH::Vec3 impulse = effectiveMassInverse.Inversed3x3().Multiply3x3(wanted);

            const JPH::Vec3 angular = bodyInterface.GetAngularVelocity(bodyID);
            bodyInterface.SetAngularVelocity(bodyID, angular * std::max(0.f, 1.f - Config::Physics::PLAY_TOOL_ANGULAR_DAMPING * deltaTimeSec));
            bodyInterface.AddImpulse(bodyID, impulse, grabPoint);
        }
    }

    namespace
    {
        bool ShowsCollider( const JPH::Body& body )
        {
            const SceneGraphNode* node = nullptr;
            if ( const PhysicsCharacterJolt* character = CharacterFromUserData( body.GetUserData() ) )
            {
                node = character->getParent().parentSGN();
            }
            else if ( const PhysicsAssetJolt* asset = AssetFromUserData( body.GetUserData() ) )
            {
                node = asset->getParent().parentSGN();
            }

            const RigidBodyComponent* component = node != nullptr ? node->get<RigidBodyComponent>() : nullptr;
            return component != nullptr && component->showCollider();
        }
    }

    void PhysicsJolt::debugDraw( const float3& cameraPosition, const bool allColliders, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        if (_physicsSystem == nullptr)
        {
            return;
        }
        if (!_debugRenderer)
        {
            _debugRenderer = std::make_unique<JoltDebugRenderer>(context().gfx());
        }
        _debugRenderer->draw( *_physicsSystem, _fluidVolumes, cameraPosition, allColliders, bufferInOut, memCmdInOut );
    }

    bool PhysicsJolt::supportsRigidActor(const SceneGraphNode* node) const
    {
        if (node == nullptr)
        {
            return false;
        }

        const auto* body = node->get<RigidBodyComponent>();
        if ( body != nullptr && !body->manualColliders().empty() )
        {
            return !RigidBodyComponent::Attorney::geometryRejected( *body );
        }

        const CollisionGeometry geometry = node->getNode().collisionGeometry();
        switch ( geometry._shape )
        {
            case CollisionShape::SPHERE:
            case CollisionShape::BOX:
                return true;
            case CollisionShape::FLUID_VOLUME:
                return body != nullptr && geometry._fluid != nullptr;
            case CollisionShape::HEIGHTFIELD:
                return body != nullptr && body->physicsCollisionGroup() == PhysicsGroup::GROUP_STATIC &&
                       geometry._vertices != nullptr && !RigidBodyComponent::Attorney::geometryRejected( *body );
            case CollisionShape::MESH:
            {
                const StaticSubmeshCollider collider = body != nullptr
                    ? body->staticSubmeshCollider()
                    : StaticSubmeshCollider::NONE;
                return body != nullptr &&
                       to_U32(collider) > to_U32(StaticSubmeshCollider::NONE) &&
                       to_U32(collider) < to_U32(StaticSubmeshCollider::COUNT) &&
                       body->physicsCollisionGroup() == PhysicsGroup::GROUP_STATIC &&
                       node->instanceCount() == 1u &&
                       !RigidBodyComponent::Attorney::submeshColliderGeometryRejected(*body, collider);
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

        const std::span<const ManualCollider> manualColliders = parentComp.manualColliders();
        const CollisionGeometry geometry = node->getNode().collisionGeometry();
        if ( manualColliders.empty() && geometry._shape == CollisionShape::FLUID_VOLUME )
        {
            return new PhysicsFluidVolumeJolt(parentComp, _fluidVolumes);
        }

        // Checked before any shape is built, so nodes past the capacity cost no allocations while they wait
        if (!hasBodyCapacity(node->name().c_str()))
        {
            return nullptr;
        }

        const TransformComponent* tComp = node->get<TransformComponent>();
        if (tComp == nullptr)
        {
            return nullptr;
        }

        // Bodies are created at frame start, possibly before TransformSystem has resolved this node's
        // world transform for the first time, so compose it from the pending local values instead
        const TransformValues worldTransform = manualColliders.empty() ? PendingWorldTransform( *tComp ) : TransformValues{};
        const BoundingBox localBounds = node->getNode().getBounds();

        const bool staticMesh = geometry._shape == CollisionShape::MESH;
        const bool heightfield = geometry._shape == CollisionShape::HEIGHTFIELD;
        JPH::ShapeRefC cookedStaticShape;
        JPH::ShapeRefC shape;
        U64 cookedHeightRevision = 0u;
        if ( !manualColliders.empty() )
        {
            const auto cooked = CookManualColliders( manualColliders );
            if ( !cooked.IsValid() )
            {
                Console::warnfn( LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_CANNOT_BUILD_MANUAL_COLLIDERS" ),
                                 node->name().c_str(),
                                 cooked.GetError().c_str() );
                RigidBodyComponent::Attorney::rejectGeometry( parentComp );
                return nullptr;
            }
            cookedStaticShape = cooked.Get().GetPtr();
            shape             = cookedStaticShape;
        }
        else if (heightfield)
        {
            if (_shapeCache != nullptr)
            {
                _shapeCache->configure(Paths::g_collisionMeshCacheLocation, true);
            }
            cookedHeightRevision = geometry._revision;
            const auto start = std::chrono::steady_clock::now();
            const TerrainCreateResult prepared = PrepareTerrainCollider(parentComp, worldTransform, cookedHeightRevision, cookedStaticShape,
                                                                        [&]()
                                                                        {
                                                                            return AcquireTerrainHeightfield( _shapeCache.get(), *geometry._vertices, geometry._gridSize );
                                                                        });
            switch (prepared)
            {
                case TerrainCreateResult::READY: break;
                case TerrainCreateResult::GEOMETRY_REJECTED:
                    Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_INVALID_HEIGHTFIELD_GRID_TERRAIN" ), node->name().c_str());
                    return nullptr;
                case TerrainCreateResult::POSE_REJECTED:
                    Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_TERRAIN_COLLIDER_HAS_INVALID_TRANSFORM" ), node->name().c_str());
                    return nullptr;
                case TerrainCreateResult::SKIPPED:
                case TerrainCreateResult::POSE_STILL_REJECTED:
                default:
                    return nullptr;
            }

            const auto duration = std::chrono::duration<D64, std::milli>(std::chrono::steady_clock::now() - start);
            Console::printfn(LOCALE_STR( "LOG_PHYSICS_PHYSICSJOLT_TERRAIN_HEIGHTFIELD_READY_MS_COOKED" ),
                              node->name().c_str(), duration.count(), cookedStaticShape->GetStats().mSizeBytes);
            shape = ScaleStaticShape(*cookedStaticShape.GetPtr(), worldTransform._scale);
        }
        else if (staticMesh)
        {
            const float3& scale = worldTransform._scale;
            if (!IsFinite(scale) || JPH::ScaleHelpers::IsZeroScale(JPH::Vec3(scale.x, scale.y, scale.z)))
            {
                return nullptr;
            }

            const StaticSubmeshCollider collider = parentComp.staticSubmeshCollider();
            if (_shapeCache != nullptr)
            {
                _shapeCache->configure(Paths::g_collisionMeshCacheLocation, true);
            }
            switch (collider)
            {
                case StaticSubmeshCollider::TRIANGLE_MESH:
                    cookedStaticShape = CookStaticMesh( _shapeCache.get(), geometry );
                    break;
                case StaticSubmeshCollider::CONVEX_HULL:
                    cookedStaticShape = CookStaticConvexHull( _shapeCache.get(), geometry );
                    break;
                default:
                    break;
            }
            if (cookedStaticShape == nullptr)
            {
                const char* failureHint = collider == StaticSubmeshCollider::CONVEX_HULL
                    ? "check indices, finite positions, volume, and Jolt's 256-point limit"
                    : "check indices and finite positions";
                Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_FAILED_COOK_COLLIDER_GEOMETRY_SUBMESH" ),
                                SubmeshColliderName(collider), node->name().c_str(), failureHint);
                RigidBodyComponent::Attorney::rejectSubmeshColliderGeometry(parentComp, collider);
                return nullptr;
            }
            shape = ScaleStaticShape(*cookedStaticShape.GetPtr(), scale);
        }
        else
        {
            shape = CreatePrimitiveShape( geometry, worldTransform._scale );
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
        settings.mAllowDynamicOrKinematic = !staticMesh && !heightfield && manualColliders.empty();

        JPH::BodyInterface& bodyInterface = _physicsSystem->GetBodyInterface();
        const JPH::BodyID bodyID = bodyInterface.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (bodyID.IsInvalid())
        {
            return nullptr;
        }

        _broadPhaseDirty = true;

        auto* asset = new PhysicsAssetJolt(parentComp, *this, *_physicsSystem, _wakeScratch, _writeBackGeneration, bodyID, worldTransform, localBounds, MOV(cookedStaticShape), _shapeCache.get(), cookedHeightRevision);
        bodyInterface.SetUserData(bodyID, reinterpret_cast<JPH::uint64>(asset));
        asset->assignCollisionGroup( parentComp.physicsCollisionGroup() );
        asset->wakeBodiesTouchingAddedStatic(bodyInterface);

        return asset;
    }

    bool PhysicsJolt::hasBodyCapacity( const char* ownerName, const U32 bodyCount )
    {
        if ( _physicsSystem->GetNumBodies() + bodyCount > _physicsSystem->GetMaxBodies() )
        {
            if (!_capacityWarned)
            {
                Console::warnfn( LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_NOT_ENOUGH_FREE_BODIES" ),
                                 ownerName, bodyCount, _physicsSystem->GetNumBodies(), _physicsSystem->GetMaxBodies() );
                _capacityWarned = true;
            }
            return false;
        }
        // Re-armed once there is room again, so the next time the capacity is reached is logged too
        _capacityWarned = false;
        return true;
    }

    void PhysicsJolt::reportContactOverflow(const char* nodeName)
    {
        noteCharacterContactOverflow();
        if (!_contactOverflowWarned)
        {
            Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_CHARACTER_TOUCHES_MORE_SURFACES_THAN" ), nodeName);
            _contactOverflowWarned = true;
        }
    }

    void PhysicsJolt::reportContactReject(const char* nodeName)
    {
        noteCharacterContactReject();
        if (!_contactRejectWarned)
        {
            Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_SAVED_CONTACTS_CHARACTER_DAMAGED_OR" ), nodeName);
            _contactRejectWarned = true;
        }
    }

    PhysicsCharacter* PhysicsJolt::createCharacter(SceneGraphNode* node, CharacterControllerComponent& parentComp)
    {
        if (_physicsSystem == nullptr || node == nullptr)
        {
            return nullptr;
        }

        const TransformComponent* tComp = node->get<TransformComponent>();
        if (tComp == nullptr)
        {
            return nullptr;
        }

        const TransformValues world = PendingWorldTransform(*tComp);
        if (!IsFinite(world._translation) || (parentComp.innerBody() && !hasBodyCapacity(node->name().c_str())))
        {
            return nullptr;
        }

        PhysicsCharacterSettings settings = parentComp.settings();
        const bool corrected = SanitizePhysicsCharacterSettings(settings);
        if (corrected)
        {
            Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_CHARACTER_HAS_OUT_RANGE_CONTROLLER" ), node->name().c_str());
        }

        return new PhysicsCharacterJolt(parentComp, *this, settings, corrected, world._translation, world._orientation);
    }

    PhysicsRagdoll_uptr PhysicsJolt::createRagdoll( const PhysicsRagdollDescription& description )
    {
        if ( const char* error = FindRagdollError( description ); error != nullptr )
        {
            Console::errorfn( LOCALE_STR( "ERROR_PHYSICS_PHYSICSJOLT_CANNOT_CREATE_RAGDOLL" ), error );
            return nullptr;
        }
        if ( _physicsSystem == nullptr || !hasBodyCapacity( LOCALE_TEXT( "PHYSICS_RAGDOLL" ), to_U32( description._parts.size() ) ) )
        {
            return nullptr;
        }
        return JoltRagdoll::Create( description, *_physicsSystem, _ragdolls );
    }

    PhysicsQueryStatus PhysicsJolt::intersect( const Ray& intersectionRay,
                                               const float2 range,
                                               vector<SGNRayResult>& intersectionsOut,
                                               PhysicsRayQueryScratch& scratch,
                                               const PhysicsQueryScope scope ) const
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
            const SceneGraphNode* node = NodeFromUserData(lock.GetBody().GetUserData());
            if (node != nullptr)
            {
                intersectionsOut.push_back({ node->getGUID(), hit.dist, hit.inside, true, node->name().c_str() });
            }
        }, scope );
        return PhysicsQueryStatus::EXECUTED;
    }

    namespace
    {
        class CastBodyFilter final : public JPH::BodyFilter
        {
        public:
            explicit CastBodyFilter( const PhysicsCast& query ) noexcept
                : _query( query )
            {
            }

            [[nodiscard]] bool ShouldCollideLocked( const JPH::Body& body ) const override
            {
                const SceneGraphNode* node = NodeFromUserData( body.GetUserData() );
                return node != nullptr &&
                       includesType( body ) &&
                       std::ranges::find( _query._ignoredNodes, node->getGUID() ) == _query._ignoredNodes.end();
            }

        private:
            [[nodiscard]] bool includesType( const JPH::Body& body ) const
            {
                if ( CharacterFromUserData( body.GetUserData() ) != nullptr )
                {
                    return _query._includeCharacters;
                }

                switch ( body.GetMotionType() )
                {
                    case JPH::EMotionType::Static:    return _query._includeStatic;
                    case JPH::EMotionType::Kinematic: return _query._includeKinematic;
                    case JPH::EMotionType::Dynamic:   return _query._includeDynamic;
                    default:                          return false;
                }
            }

            const PhysicsCast& _query;
        };

        template<typename CollectorType>
        class ClosestCastCollector final : public JPH::ClosestHitCollisionCollector<CollectorType>
        {
        public:
            using BaseType   = JPH::ClosestHitCollisionCollector<CollectorType>;
            using ResultType = typename CollectorType::ResultType;

            explicit ClosestCastCollector( const PhysicsCast& query ) noexcept
                : _query( query )
            {
            }

            void OnBody( const JPH::Body& body ) override
            {
                const SceneGraphNode* node = NodeFromUserData( body.GetUserData() );
                _bodyNodeGUID              = node != nullptr ? node->getGUID() : -1;
            }

            void AddHit( const ResultType& result ) override
            {
                if constexpr ( requires { result.mIsBackFaceHit; } )
                {
                    if ( result.mIsBackFaceHit && result.mFraction > 0.f )
                    {
                        return;
                    }
                }
                if ( _query._skipAroundOrigin && result.mFraction == 0.f && isAroundOrigin() )
                {
                    return;
                }
                if ( this->HadHit() && result.GetEarlyOutFraction() >= this->mHit.GetEarlyOutFraction() )
                {
                    return;
                }
                BaseType::AddHit( result );
                _hitShape    = *this->GetContext();
                _hitNodeGUID = _bodyNodeGUID;
            }

            [[nodiscard]] const JPH::TransformedShape& hitShape() const noexcept { return _hitShape; }
            [[nodiscard]] I64 hitNodeGUID() const noexcept { return _hitNodeGUID; }

        private:
            [[nodiscard]] bool isAroundOrigin() const
            {
                JPH::AnyHitCollisionCollector<JPH::CollidePointCollector> collector;
                this->GetContext()->CollidePoint( toJoltVec3( _query._ray._origin.xyz ), collector );
                return collector.HadHit();
            }

            JPH::TransformedShape _hitShape;
            const PhysicsCast&    _query;
            I64                   _bodyNodeGUID = -1;
            I64                   _hitNodeGUID  = -1;
        };
    }

    PhysicsCastResult PhysicsJolt::castClosest( const PhysicsCast& query ) const
    {
        if ( _physicsSystem == nullptr )
        {
            return {};
        }

        PhysicsCastResult result{ ._status = PhysicsQueryStatus::EXECUTED };
        if ( !IsCastable( query._ray, query._range ) || !std::isfinite( query._radius ) || query._radius < 0.f )
        {
            return result;
        }

        const float3&                origin    = query._ray._origin.xyz;
        const float3&                direction = query._ray._direction.xyz;
        const F32                    start     = std::max( 0.f, query._range.min );
        const F32                    length    = query._range.max - start;
        const JPH::RVec3             castStart = toJoltVec3( origin + direction * start );
        const JPH::Vec3              castPath  = JPH::Vec3( direction.x, direction.y, direction.z ) * length;
        const JPH::NarrowPhaseQuery& world     = _physicsSystem->GetNarrowPhaseQuery();
        const CastBodyFilter         bodyFilter( query );
        const QueryScopeFilter       scopeFilter( query._scope );

        PhysicsCastHit hit{};
        if ( query._radius == 0.f )
        {
            ClosestCastCollector<JPH::CastRayCollector> collector( query );
            world.CastRay( JPH::RRayCast( castStart, castPath ), //inRay
                           JPH::RayCastSettings{},               //inRayCastSettings
                           collector,                            //ioCollector
                           scopeFilter,                          //inBroadPhaseLayerFilter
                           {},                                   //inObjectLayerFilter
                           bodyFilter );                         //inBodyFilter
            if ( !collector.HadHit() )
            {
                return result;
            }

            const JPH::RayCastResult& contact = collector.mHit;
            hit._nodeGUID = collector.hitNodeGUID();
            hit._distance = start + contact.mFraction * length;
            hit._position = origin + direction * hit._distance;
            if ( contact.mFraction > 0.f )
            {
                const JPH::TransformedShape& shape = collector.hitShape();
                const JPH::RVec3 position = toJoltVec3( hit._position );
                const JPH::Vec3 normal    = shape.GetWorldSpaceSurfaceNormal( contact.mSubShapeID2, position );
                hit._normal               = fromJoltVec3( JPH::RVec3( normal ) );
            }
        }
        else
        {
            JPH::SphereShape sphere( query._radius );
            sphere.SetEmbedded();
            const JPH::RShapeCast cast( &sphere, JPH::Vec3::sReplicate( 1.f ), JPH::RMat44::sTranslation( castStart ), castPath );
            // A start in contact is a hit in every direction
            JPH::ShapeCastSettings settings;
            settings.SetBackFaceMode( JPH::EBackFaceMode::CollideWithBackFaces );
            settings.mActiveEdgeMode     = JPH::EActiveEdgeMode::CollideWithAll;
            settings.mReturnDeepestPoint = true;
            ClosestCastCollector<JPH::CastShapeCollector> collector( query );
            world.CastShape( cast,         //inShapeCast
                             settings,     //inShapeCastSettings
                             castStart,    //inBaseOffset
                             collector,    //ioCollector
                             scopeFilter,  //inBroadPhaseLayerFilter
                             {},           //inObjectLayerFilter
                             bodyFilter ); //inBodyFilter
            if ( !collector.HadHit() )
            {
                return result;
            }

            const JPH::ShapeCastResult& contact = collector.mHit;
            hit._nodeGUID = collector.hitNodeGUID();
            hit._distance = start + contact.mFraction * length;
            hit._position = fromJoltVec3( castStart + contact.mContactPointOn2 );
            hit._normal   = fromJoltVec3( JPH::RVec3( -contact.mPenetrationAxis.NormalizedOr( JPH::Vec3::sZero() ) ) );
        }

        result._hit = hit;
        return result;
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
                hitsOut.push_back({ to_I64(it - bodyIDs.begin()), hit.dist, hit.inside, true, nullptr });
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
        const JPH::ShapeRefC shape = ScaleStaticShape(*mesh.GetPtr(), { -2.f, 1.f, 3.f });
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

    bool PhysicsJoltRayTestAccess::queryPartitionedConvexHull(PhysicsJolt& backend, const Ray& gapRay, const Ray& otherPartitionRay,
                                                              RayResult& hullGap, RayResult& hullOtherPartition, RayResult& meshGap)
    {
        if (backend._physicsSystem == nullptr)
        {
            return false;
        }

        vector<VertexBuffer::Vertex> vertices;
        vector<U32> indices;
        const auto appendCube = [&](const F32 minX, const F32 maxX)
        {
            const U32 vertexOffset = to_U32(vertices.size());
            vertices.push_back({ ._position = { minX, -1.f, -1.f } });
            vertices.push_back({ ._position = { maxX, -1.f, -1.f } });
            vertices.push_back({ ._position = { maxX, -1.f, 1.f } });
            vertices.push_back({ ._position = { minX, -1.f, 1.f } });
            vertices.push_back({ ._position = { minX, 1.f, -1.f } });
            vertices.push_back({ ._position = { maxX, 1.f, -1.f } });
            vertices.push_back({ ._position = { maxX, 1.f, 1.f } });
            vertices.push_back({ ._position = { minX, 1.f, 1.f } });

            static constexpr U32 cubeTriangles[]
            {
                4u, 6u, 5u, 4u, 7u, 6u, 0u, 1u, 2u, 0u, 2u, 3u,
                0u, 5u, 1u, 0u, 4u, 5u, 3u, 2u, 6u, 3u, 6u, 7u,
                0u, 3u, 7u, 0u, 7u, 4u, 1u, 5u, 6u, 1u, 6u, 2u
            };
            for (const U32 index : cubeTriangles)
            {
                indices.push_back(vertexOffset + index);
            }
        };

        appendCube(8.f, 9.f);
        const size_t selectedPartitionOffset = indices.size();
        appendCube(-3.f, -2.f);
        appendCube(2.f, 3.f);
        const size_t selectedPartitionCount = indices.size() - selectedPartitionOffset;

        const JPH::ShapeRefC hull = CookStaticConvexHull(vertices, indices, selectedPartitionOffset, selectedPartitionCount);
        const JPH::ShapeRefC mesh = CookStaticMesh(vertices, indices, selectedPartitionOffset, selectedPartitionCount);
        if (hull == nullptr || mesh == nullptr)
        {
            return false;
        }

        auto queryShape = [&](const JPH::Shape& cookedShape, const Ray& ray, RayResult& result)
        {
            const JPH::ShapeRefC scaledShape = ScaleStaticShape(cookedShape, { -2.f, 1.f, 3.f });
            if (scaledShape == nullptr)
            {
                return false;
            }

            const JPH::BodyCreationSettings settings(scaledShape.GetPtr(), JPH::RVec3(10.f, 4.f, 10.f),
                                                     JPH::Quat::sIdentity(), JPH::EMotionType::Static, Layers::NON_MOVING);
            JPH::BodyInterface& bodies = backend._physicsSystem->GetBodyInterface();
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
            CastRay(*backend._physicsSystem, ray, { 0.f, 20.f }, storage, [&](const JPH::BodyID hitID, const RayResult& hit)
            {
                if (hitID == id)
                {
                    result = hit;
                }
            });
            return true;
        };

        return queryShape(*hull.GetPtr(), gapRay, hullGap) &&
               queryShape(*hull.GetPtr(), otherPartitionRay, hullOtherPartition) &&
               queryShape(*mesh.GetPtr(), gapRay, meshGap);
    }

    PhysicsJoltRayTestAccess::TerrainProbe PhysicsJoltRayTestAccess::probeTerrain(PhysicsJolt& backend,
                                                                                const vec2<U16> dimensions,
                                                                                const F32 heightOffset,
                                                                                const bool invalidGrid)
    {
        const U32 width = dimensions.x;
        const U32 depth = dimensions.y;
        if (width < 2u || depth < 2u || std::max(width, depth) > Config::Physics::MAX_TERRAIN_HEIGHTFIELD_SIDE)
        {
            return {};
        }

        vector<VertexBuffer::Vertex> vertices(to_size(width) * depth);
        for (U32 z = 0u; z < dimensions.y; ++z)
        {
            for (U32 x = 0u; x < dimensions.x; ++x)
            {
                const F32 xf = to_F32(x);
                const F32 zf = to_F32(z);
                const F32 height = dimensions.y > 64u
                    ? std::sin(xf * 0.017f) * std::cos(zf * 0.013f) * 55.f
                    : 0.05f * xf * xf + 0.12f * zf + 0.04f * xf * zf;
                vertices[to_size(z) * dimensions.x + x]._position = { -3.f + 2.f * xf, height + heightOffset, 7.f + 3.f * zf };
            }
        }
        if (invalidGrid)
        {
            vertices[1]._position.x += 0.5f;
        }

        const JPH::ShapeRefC field = AcquireTerrainHeightfield(backend._shapeCache.get(), vertices, dimensions);
        if (field == nullptr)
        {
            return {};
        }
        const JPH::ShapeRefC shape = ScaleStaticShape(*field.GetPtr(), { 0.5f, 2.f, 1.5f });
        const JPH::RVec3 translation(10.f, 4.f, -7.f);
        const JPH::Quat rotation = JPH::Quat::sRotation(JPH::Vec3::sAxisY(), JPH::JPH_PI * 0.5f);
        const JPH::BodyCreationSettings settings(shape.GetPtr(), translation, rotation, JPH::EMotionType::Static, Layers::NON_MOVING);
        auto& bodies = backend._physicsSystem->GetBodyInterface();
        const JPH::BodyID id = bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (id.IsInvalid())
        {
            return {};
        }
        SCOPE_EXIT
        {
            bodies.RemoveBody(id);
            bodies.DestroyBody(id);
        };

        const auto castDown = [&](const F32 x, const F32 z) -> RayResult
        {
            const JPH::RVec3 origin = translation + rotation * JPH::Vec3((-3.f + 2.f * x) * 0.5f, 200.f, (7.f + 3.f * z) * 1.5f);
            Ray ray{};
            ray._origin = { to_F32(origin.GetX()), to_F32(origin.GetY()), to_F32(origin.GetZ()), 1.f };
            ray._direction = { 0.f, -1.f, 0.f, 0.f };
            RayResult result{};
            JoltRayQueryScratch scratch;
            CastRay(*backend._physicsSystem, ray, { 0.f, 400.f }, scratch, [&](const JPH::BodyID hit, const RayResult& hitResult)
            {
                if (hit == id)
                {
                    result = hitResult;
                }
            });
            return result;
        };

        const RayResult first = castDown(2.25f, 3.75f);
        const RayResult second = castDown(2.75f, 3.25f);
        return TerrainProbe{ first.hit && second.hit, castDown(to_F32(dimensions.x) - 0.5f, 3.25f).hit,
                             { 204.f - first.dist, 204.f - second.dist }, field->GetStats().mSizeBytes };
    }

    bool PhysicsJoltRayTestAccess::scalesTerrainHeightfield(PhysicsJolt& backend, const vec2<U16> dimensions, const float3& scale)
    {
        const U32 width = dimensions.x;
        const U32 depth = dimensions.y;
        if (width < 2u || depth < 2u || std::max(width, depth) > Config::Physics::MAX_TERRAIN_HEIGHTFIELD_SIDE)
        {
            return false;
        }

        vector<VertexBuffer::Vertex> vertices(to_size(width) * depth);
        for (U32 z = 0u; z < depth; ++z)
        {
            for (U32 x = 0u; x < width; ++x)
            {
                vertices[to_size(z) * width + x]._position = { -to_F32(width) * 0.5f + to_F32(x), 0.f, -to_F32(depth) * 0.5f + to_F32(z) };
            }
        }

        const JPH::ShapeRefC field = AcquireTerrainHeightfield(backend._shapeCache.get(), vertices, dimensions);
        if (field == nullptr)
        {
            return false;
        }
        return ScaleStaticShape(*field.GetPtr(), scale) != nullptr;
    }

    bool PhysicsJoltRayTestAccess::acceptsTerrainPose(const float3& translation, const float3& scale, const BoundingBox& localBounds)
    {
        TransformValues world{};
        world._translation = translation;
        world._scale = scale;
        world._orientation = quatf{};
        return IsValidTerrainPose(world, localBounds);
    }

    bool PhysicsJoltRayTestAccess::acceptsCookedTerrainPose(PhysicsJolt& backend, const vec2<U16> dimensions,
                                                            const float3& translation, const float3& scale)
    {
        const U32 width = dimensions.x;
        const U32 depth = dimensions.y;
        if (width < 2u || depth < 2u)
        {
            return false;
        }

        vector<VertexBuffer::Vertex> vertices(to_size(width) * depth);
        for (U32 z = 0u; z < depth; ++z)
        {
            for (U32 x = 0u; x < width; ++x)
            {
                vertices[to_size(z) * width + x]._position =
                {
                    -to_F32(width) * 0.5f + to_F32(x),
                    0.f,
                    -to_F32(depth) * 0.5f + to_F32(z)
                };
            }
        }

        const JPH::ShapeRefC field = AcquireTerrainHeightfield(backend._shapeCache.get(), vertices, dimensions);
        if (field == nullptr)
        {
            return false;
        }

        TransformValues world{};
        world._translation = translation;
        world._scale = scale;
        world._orientation = quatf{};
        return IsValidTerrainPose(world, *field.GetPtr());
    }

    U8 PhysicsJoltRayTestAccess::terrainSyncOrder(const float3& currentTranslation, const float3& currentScale,
                                                  const float3& targetTranslation, const float3& targetScale,
                                                  const BoundingBox& localBounds)
    {
        TransformValues current{};
        current._translation = currentTranslation;
        current._scale = currentScale;
        current._orientation = quatf{};
        TransformValues target{};
        target._translation = targetTranslation;
        target._scale = targetScale;
        target._orientation = quatf{};
        return to_U8(ChooseTerrainSyncOrder(current, target, localBounds));
    }

    bool PhysicsJoltRayTestAccess::terrainMayRejoinBeforeFrameStart(const bool terrainPoseSuspended, const bool poseValid) noexcept
    {
        return TerrainMayRejoinBeforeFrameStart(terrainPoseSuspended, poseValid);
    }

    bool PhysicsJoltRayTestAccess::driveTerrainTickPose(PhysicsJolt& backend,
                                                        const float3& appliedScale,
                                                        const float3& pendingTranslation,
                                                        const float3& pendingScale,
                                                        const BoundingBox& localBounds,
                                                        const bool expectSuspended)
    {
        if (backend._physicsSystem == nullptr)
        {
            return false;
        }

        ECS::ECSEngine engine;
        const ECS::EntityId entityId = engine.GetEntityManager()->CreateEntity<TickPoseHarnessEntity>();
        auto* rigidBody = engine.GetComponentManager()->AddComponent<RigidBodyComponent>(entityId, nullptr, backend.context());
        if (rigidBody == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        const vec2<U16> dimensions{ 64u, 64u };
        vector<VertexBuffer::Vertex> vertices(to_size(dimensions.x) * dimensions.y);
        for (U32 z = 0u; z < dimensions.y; ++z)
        {
            for (U32 x = 0u; x < dimensions.x; ++x)
            {
                vertices[to_size(z) * dimensions.x + x]._position =
                {
                    -to_F32(dimensions.x) * 0.5f + to_F32(x),
                    0.f,
                    -to_F32(dimensions.y) * 0.5f + to_F32(z)
                };
            }
        }

        const JPH::ShapeRefC field = AcquireTerrainHeightfield(backend._shapeCache.get(), vertices, dimensions);
        if (field == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        // Body stays at unit scale so Jolt's broadphase accepts it; _syncedScale is then set to the
        // applied overflow scale the tick path must validate against.
        const float3 unitScale{ 1.f, 1.f, 1.f };
        const JPH::ShapeRefC shape = ScaleStaticShape(*field.GetPtr(), unitScale);
        if (shape == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        TransformValues initialWorld{};
        initialWorld._translation = float3{};
        initialWorld._orientation = quatf{};
        initialWorld._scale = unitScale;

        JPH::BodyInterface& bodies = backend._physicsSystem->GetBodyInterface();
        const JPH::BodyCreationSettings settings(shape.GetPtr(),
                                                 toJoltVec3(initialWorld._translation),
                                                 toJoltQuat(initialWorld._orientation),
                                                 JPH::EMotionType::Static,
                                                 Layers::NON_MOVING);
        const JPH::BodyID bodyID = bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (bodyID.IsInvalid())
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        bool matches = false;
        {
            const std::unique_ptr<PhysicsAssetJolt> asset{
                new PhysicsAssetJolt(*rigidBody,
                                     backend,
                                     *backend._physicsSystem,
                                     backend._wakeScratch,
                                     backend._writeBackGeneration,
                                     bodyID,
                                     initialWorld,
                                     localBounds,
                                     field,
                                     backend._shapeCache.get())
            };
            asset->physicsCollisionGroup(PhysicsGroup::GROUP_STATIC);
            asset->_syncedScale = appliedScale;
            asset->_testLocalBounds = localBounds;
            asset->_testPendingWorld._translation = pendingTranslation;
            asset->_testPendingWorld._orientation = quatf{};
            asset->_testPendingWorld._scale = pendingScale;
            asset->_testPoseActive = true;
            asset->syncPoseFromSceneNode(0u);
            matches = expectSuspended ? !asset->isInWorld() : asset->isInWorld();
        }

        engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
        return matches;
    }

    bool PhysicsJoltRayTestAccess::tickPoseSuspendsTerrainOverflow(PhysicsJolt& backend,
                                                                   const float3& appliedScale,
                                                                   const float3& pendingTranslation,
                                                                   const float3& pendingScale,
                                                                   const BoundingBox& localBounds)
    {
        return driveTerrainTickPose(backend, appliedScale, pendingTranslation, pendingScale, localBounds, true);
    }

    bool PhysicsJoltRayTestAccess::tickPoseKeepsTerrainInWorld(PhysicsJolt& backend,
                                                               const float3& appliedScale,
                                                               const float3& pendingTranslation,
                                                               const float3& pendingScale,
                                                               const BoundingBox& localBounds)
    {
        return driveTerrainTickPose(backend, appliedScale, pendingTranslation, pendingScale, localBounds, false);
    }

    namespace
    {
        [[nodiscard]] vector<VertexBuffer::Vertex> MakeFlatTerrainVerts(const vec2<U16> dimensions, const F32 height)
        {
            vector<VertexBuffer::Vertex> vertices(to_size(dimensions.x) * dimensions.y);
            for (U32 z = 0u; z < dimensions.y; ++z)
            {
                for (U32 x = 0u; x < dimensions.x; ++x)
                {
                    vertices[to_size(z) * dimensions.x + x]._position =
                    {
                        -to_F32(dimensions.x) * 0.5f + to_F32(x),
                        height,
                        -to_F32(dimensions.y) * 0.5f + to_F32(z)
                    };
                }
            }
            return vertices;
        }

        /// Height of the first downward hit on the shape Jolt has installed on the body, or NaN on a miss.
        [[nodiscard]] F32 InstalledShapeHitHeight(const JPH::BodyInterface& bodies, const JPH::BodyID bodyID, const F32 x, const F32 z)
        {
            const JPH::TransformedShape installed = bodies.GetTransformedShape(bodyID);
            const JPH::RRayCast ray{ JPH::RVec3(x, 100.f, z), JPH::Vec3(0.f, -200.f, 0.f) };
            JPH::RayCastResult hit;
            if (!installed.CastRay(ray, hit))
            {
                return std::numeric_limits<F32>::quiet_NaN();
            }
            return to_F32(ray.GetPointOnRay(hit.mFraction).GetY());
        }

        /// The heightfield Jolt has installed on the body, looking through a ScaledShape wrapper.
        [[nodiscard]] const JPH::Shape* InstalledInnerShape(const JPH::BodyInterface& bodies, const JPH::BodyID bodyID)
        {
            const JPH::RefConst<JPH::Shape> installed = bodies.GetShape(bodyID);
            const JPH::Shape* shape = installed.GetPtr();
            if (shape != nullptr && shape->GetSubType() == JPH::EShapeSubType::Scaled)
            {
                shape = static_cast<const JPH::ScaledShape*>(shape)->GetInnerShape();
            }
            return shape;
        }

    }

    std::array<PhysicsJoltRayTestAccess::TerrainCreateGateStep, 6> PhysicsJoltRayTestAccess::probeTerrainCreateGate(PhysicsJolt& backend)
    {
        std::array<TerrainCreateGateStep, 6> steps{};

        ECS::ECSEngine engine;
        const ECS::EntityId entityId = engine.GetEntityManager()->CreateEntity<TickPoseHarnessEntity>();
        auto* rigidBody = engine.GetComponentManager()->AddComponent<RigidBodyComponent>(entityId, nullptr, backend.context());
        if (rigidBody == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return steps;
        }

        const vec2<U16> dimensions{ 64u, 64u };
        const vector<VertexBuffer::Vertex> vertices = MakeFlatTerrainVerts(dimensions, 0.f);
        U32 acquireCount = 0u;
        const auto attempt = [&](const float3& translation, const float3& scale, const U64 revision) -> TerrainCreateGateStep
        {
            TransformValues world{};
            world._translation = translation;
            world._orientation = quatf{};
            world._scale = scale;
            JPH::ShapeRefC cooked;
            const TerrainCreateResult result = PrepareTerrainCollider(*rigidBody, world, revision, cooked, [&]()
            {
                ++acquireCount;
                return AcquireTerrainHeightfield(backend._shapeCache.get(), vertices, dimensions);
            });
            return { acquireCount, to_U8(result) };
        };

        const float3 zeroScale{ 0.f, 1.f, 1.f };
        const float3 unitScale{ 1.f, 1.f, 1.f };
        const float3 overflowScale{ F32_MAX / 64.f, 1.f, 1.f };
        const float3 overflowTranslation{ 0.75f * F32_MAX, 0.f, 0.f };
        steps[0] = attempt(float3{}, zeroScale, 1u);
        steps[1] = attempt(float3{}, zeroScale, 1u);
        steps[2] = attempt(float3{}, unitScale, 1u);
        steps[3] = attempt(overflowTranslation, overflowScale, 1u);
        steps[4] = attempt(overflowTranslation, overflowScale, 1u);
        steps[5] = attempt(overflowTranslation, overflowScale, 2u);

        engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
        return steps;
    }

    bool PhysicsJoltRayTestAccess::suspendsTerrainWhenHeightDataCleared(PhysicsJolt& backend)
    {
        if (backend._physicsSystem == nullptr)
        {
            return false;
        }

        ECS::ECSEngine engine;
        const ECS::EntityId entityId = engine.GetEntityManager()->CreateEntity<TickPoseHarnessEntity>();
        auto* rigidBody = engine.GetComponentManager()->AddComponent<RigidBodyComponent>(entityId, nullptr, backend.context());
        if (rigidBody == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        const vec2<U16> dimensions{ 16u, 16u };
        const vector<VertexBuffer::Vertex> vertices = MakeFlatTerrainVerts(dimensions, 0.f);
        const JPH::ShapeRefC field = AcquireTerrainHeightfield(backend._shapeCache.get(), vertices, dimensions);
        if (field == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        const float3 unitScale{ 1.f, 1.f, 1.f };
        const JPH::ShapeRefC shape = ScaleStaticShape(*field.GetPtr(), unitScale);
        if (shape == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        TransformValues initialWorld{};
        initialWorld._scale = unitScale;
        const BoundingBox localBounds{ float3{ -8.f, 0.f, -8.f }, float3{ 8.f, 1.f, 8.f } };
        JPH::BodyInterface& bodies = backend._physicsSystem->GetBodyInterface();
        const JPH::BodyCreationSettings settings(shape.GetPtr(), JPH::RVec3::sZero(), JPH::Quat::sIdentity(),
                                                 JPH::EMotionType::Static, Layers::NON_MOVING);
        const JPH::BodyID bodyID = bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (bodyID.IsInvalid())
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        bool suspended = false;
        {
            const std::unique_ptr<PhysicsAssetJolt> asset{
                new PhysicsAssetJolt(*rigidBody,
                                     backend,
                                     *backend._physicsSystem,
                                     backend._wakeScratch,
                                     backend._writeBackGeneration,
                                     bodyID,
                                     initialWorld,
                                     localBounds,
                                     field,
                                     backend._shapeCache.get(),
                                     1u)
            };
            asset->physicsCollisionGroup(PhysicsGroup::GROUP_STATIC);
            asset->_testPendingWorld = initialWorld;
            asset->_testPoseActive = true;
            asset->_testClearHeightData = true;
            asset->syncShapeFromSceneNode();
            suspended = !asset->isInWorld() && asset->_shapeSuspended;
        }

        engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
        return suspended;
    }

    bool PhysicsJoltRayTestAccess::rebuildsTerrainShapeWhenHeightDataReloaded(PhysicsJolt& backend)
    {
        if (backend._physicsSystem == nullptr)
        {
            return false;
        }

        ECS::ECSEngine engine;
        const ECS::EntityId entityId = engine.GetEntityManager()->CreateEntity<TickPoseHarnessEntity>();
        auto* rigidBody = engine.GetComponentManager()->AddComponent<RigidBodyComponent>(entityId, nullptr, backend.context());
        if (rigidBody == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        const vec2<U16> dimensions{ 16u, 16u };
        const vector<VertexBuffer::Vertex> initialVerts = MakeFlatTerrainVerts(dimensions, 0.f);
        const JPH::ShapeRefC field = AcquireTerrainHeightfield(backend._shapeCache.get(), initialVerts, dimensions);
        if (field == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        const float3 unitScale{ 1.f, 1.f, 1.f };
        const JPH::ShapeRefC shape = ScaleStaticShape(*field.GetPtr(), unitScale);
        if (shape == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        TransformValues initialWorld{};
        initialWorld._scale = unitScale;
        const BoundingBox localBounds{ float3{ -8.f, 0.f, -8.f }, float3{ 8.f, 1.f, 8.f } };
        JPH::BodyInterface& bodies = backend._physicsSystem->GetBodyInterface();
        const JPH::BodyCreationSettings settings(shape.GetPtr(), JPH::RVec3::sZero(), JPH::Quat::sIdentity(),
                                                 JPH::EMotionType::Static, Layers::NON_MOVING);
        const JPH::BodyID bodyID = bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (bodyID.IsInvalid())
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        bool rebuilt = false;
        {
            const std::unique_ptr<PhysicsAssetJolt> asset{
                new PhysicsAssetJolt(*rigidBody,
                                     backend,
                                     *backend._physicsSystem,
                                     backend._wakeScratch,
                                     backend._writeBackGeneration,
                                     bodyID,
                                     initialWorld,
                                     localBounds,
                                     field,
                                     backend._shapeCache.get(),
                                     1u)
            };
            asset->physicsCollisionGroup(PhysicsGroup::GROUP_STATIC);
            const JPH::Shape* previousCooked = asset->_cookedStaticShape.GetPtr();
            asset->_testPendingWorld = initialWorld;
            asset->_testPoseActive = true;
            asset->_testReloadDimensions = dimensions;
            asset->_testReloadVertices = MakeFlatTerrainVerts(dimensions, 4.f);
            asset->_testReloadHeightData = true;
            asset->syncShapeFromSceneNode();
            // Same scale and pose: the probe must see the new surface on the shape Jolt installed, not only the cached one.
            const F32 hitHeight = InstalledShapeHitHeight(bodies, bodyID, 0.5f, 0.5f);
            rebuilt = asset->isInWorld() &&
                      !asset->_shapeSuspended &&
                      asset->_cookedStaticShape != nullptr &&
                      asset->_cookedStaticShape.GetPtr() != previousCooked &&
                      InstalledInnerShape(bodies, bodyID) == asset->_cookedStaticShape.GetPtr() &&
                      std::abs(hitHeight - 4.f) < 0.05f &&
                      asset->_cookedHeightRevision == 2u;
        }

        engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
        return rebuilt;
    }

    bool PhysicsJoltRayTestAccess::suspendsTerrainWhenReloadExpandsBoundsDuringPoseChange(PhysicsJolt& backend)
    {
        if (backend._physicsSystem == nullptr)
        {
            return false;
        }

        ECS::ECSEngine engine;
        const ECS::EntityId entityId = engine.GetEntityManager()->CreateEntity<TickPoseHarnessEntity>();
        auto* rigidBody = engine.GetComponentManager()->AddComponent<RigidBodyComponent>(entityId, nullptr, backend.context());
        if (rigidBody == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        const vec2<U16> initialDimensions{ 32u, 32u };
        const vec2<U16> reloadedDimensions{ 32u, 64u };
        const vector<VertexBuffer::Vertex> initialVerts = MakeFlatTerrainVerts(initialDimensions, 0.f);
        const JPH::ShapeRefC field = AcquireTerrainHeightfield(backend._shapeCache.get(), initialVerts, initialDimensions);
        if (field == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        const float3 unitScale{ 1.f, 1.f, 1.f };
        const float3 targetScale{ F32_MAX / 80.f, 1.f, 1.f };
        const float3 targetTranslation{ 0.55f * F32_MAX, 0.f, 0.f };
        // Old square field at the target pose stays finite; the padded reload at the same pose does not.
        TransformValues targetWorld{};
        targetWorld._translation = targetTranslation;
        targetWorld._orientation = quatf{};
        targetWorld._scale = targetScale;
        if (!IsValidTerrainPose(targetWorld, *field.GetPtr()) ||
            !acceptsCookedTerrainPose(backend, reloadedDimensions, float3{}, targetScale) ||
            acceptsCookedTerrainPose(backend, reloadedDimensions, targetTranslation, targetScale))
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        const JPH::ShapeRefC shape = ScaleStaticShape(*field.GetPtr(), unitScale);
        if (shape == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        TransformValues initialWorld{};
        initialWorld._scale = unitScale;
        const BoundingBox localBounds{ float3{ -16.f, 0.f, -16.f }, float3{ 16.f, 1.f, 16.f } };
        JPH::BodyInterface& bodies = backend._physicsSystem->GetBodyInterface();
        const JPH::BodyCreationSettings settings(shape.GetPtr(), JPH::RVec3::sZero(), JPH::Quat::sIdentity(),
                                                 JPH::EMotionType::Static, Layers::NON_MOVING);
        const JPH::BodyID bodyID = bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (bodyID.IsInvalid())
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        bool suspended = false;
        {
            const std::unique_ptr<PhysicsAssetJolt> asset{
                new PhysicsAssetJolt(*rigidBody,
                                     backend,
                                     *backend._physicsSystem,
                                     backend._wakeScratch,
                                     backend._writeBackGeneration,
                                     bodyID,
                                     initialWorld,
                                     localBounds,
                                     field,
                                     backend._shapeCache.get(),
                                     1u)
            };
            asset->physicsCollisionGroup(PhysicsGroup::GROUP_STATIC);
            asset->_testPendingWorld._translation = targetTranslation;
            asset->_testPendingWorld._orientation = quatf{};
            asset->_testPendingWorld._scale = targetScale;
            asset->_testPoseActive = true;
            asset->_testReloadDimensions = reloadedDimensions;
            asset->_testReloadVertices = MakeFlatTerrainVerts(reloadedDimensions, 0.f);
            asset->_testReloadHeightData = true;
            asset->syncShapeFromSceneNode();
            suspended = !asset->isInWorld() && asset->_terrainPoseSuspended;
        }

        engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
        return suspended;
    }

    bool PhysicsJoltRayTestAccess::keepsTerrainWhenReloadShrinksBoundsDuringPoseChange(PhysicsJolt& backend)
    {
        if (backend._physicsSystem == nullptr)
        {
            return false;
        }

        ECS::ECSEngine engine;
        const ECS::EntityId entityId = engine.GetEntityManager()->CreateEntity<TickPoseHarnessEntity>();
        auto* rigidBody = engine.GetComponentManager()->AddComponent<RigidBodyComponent>(entityId, nullptr, backend.context());
        if (rigidBody == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        const vec2<U16> initialDimensions{ 32u, 64u };
        const vec2<U16> reloadedDimensions{ 32u, 32u };
        const vector<VertexBuffer::Vertex> initialVerts = MakeFlatTerrainVerts(initialDimensions, 0.f);
        const JPH::ShapeRefC field = AcquireTerrainHeightfield(backend._shapeCache.get(), initialVerts, initialDimensions);
        if (field == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        const float3 unitScale{ 1.f, 1.f, 1.f };
        const float3 targetScale{ F32_MAX / 80.f, 1.f, 1.f };
        const float3 targetTranslation{ 0.55f * F32_MAX, 0.f, 0.f };
        TransformValues targetWorld{};
        targetWorld._translation = targetTranslation;
        targetWorld._orientation = quatf{};
        targetWorld._scale = targetScale;
        // Padded initial field rejects the target; the smaller replacement accepts it.
        if (IsValidTerrainPose(targetWorld, *field.GetPtr()) ||
            !acceptsCookedTerrainPose(backend, reloadedDimensions, targetTranslation, targetScale))
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        // Stay at unit scale in the world so Jolt accepts the body; target scale is applied during sync.
        const JPH::ShapeRefC shape = ScaleStaticShape(*field.GetPtr(), unitScale);
        if (shape == nullptr)
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        TransformValues initialWorld{};
        initialWorld._scale = unitScale;
        const BoundingBox localBounds{ float3{ -16.f, 0.f, -32.f }, float3{ 16.f, 1.f, 32.f } };
        JPH::BodyInterface& bodies = backend._physicsSystem->GetBodyInterface();
        const JPH::BodyCreationSettings settings(shape.GetPtr(), JPH::RVec3::sZero(), JPH::Quat::sIdentity(),
                                                 JPH::EMotionType::Static, Layers::NON_MOVING);
        const JPH::BodyID bodyID = bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (bodyID.IsInvalid())
        {
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
            return false;
        }

        bool kept = false;
        {
            const std::unique_ptr<PhysicsAssetJolt> asset{
                new PhysicsAssetJolt(*rigidBody,
                                     backend,
                                     *backend._physicsSystem,
                                     backend._wakeScratch,
                                     backend._writeBackGeneration,
                                     bodyID,
                                     initialWorld,
                                     localBounds,
                                     field,
                                     backend._shapeCache.get(),
                                     1u)
            };
            asset->physicsCollisionGroup(PhysicsGroup::GROUP_STATIC);
            asset->_testPendingWorld = targetWorld;
            asset->_testPoseActive = true;
            asset->_testReloadDimensions = reloadedDimensions;
            asset->_testReloadVertices = MakeFlatTerrainVerts(reloadedDimensions, 0.f);
            asset->_testReloadHeightData = true;
            asset->syncShapeFromSceneNode();
            kept = asset->isInWorld() &&
                   !asset->_terrainPoseSuspended &&
                   !asset->_shapeSuspended &&
                   asset->_cookedStaticShape != nullptr &&
                   asset->_cookedStaticShape.GetPtr() != field.GetPtr() &&
                   InstalledInnerShape(bodies, bodyID) == asset->_cookedStaticShape.GetPtr() &&
                   asset->_cookedHeightRevision == 2u;
        }

        engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
        return kept;
    }

    PhysicsJoltRayTestAccess::DragProbe PhysicsJoltRayTestAccess::probePlayToolDrags(PhysicsJolt& backend)
    {
        constexpr U64 tickUS = 16667u;
        const JPH::ShapeRefC box = new JPH::BoxShape(JPH::Vec3::sReplicate(0.5f), 0.f);
        auto& bodies = backend._physicsSystem->GetBodyInterface();

        const auto createBody = [&](const JPH::EMotionType motion, const JPH::RVec3 position)
        {
            JPH::BodyCreationSettings settings(box.GetPtr(), position, JPH::Quat::sIdentity(), motion,
                                               motion == JPH::EMotionType::Static ? Layers::NON_MOVING : Layers::MOVING);
            settings.mLinearDamping = 0.f;
            return bodies.CreateAndAddBody(settings, JPH::EActivation::Activate);
        };
        const auto grabPoint = [&](const U8 slot)
        {
            float3 point{};
            return backend.dragGrabPoint(slot, point) ? point : float3{ F32_MAX, F32_MAX, F32_MAX };
        };

        DragProbe result{};
        const JPH::BodyID dynamicID = createBody(JPH::EMotionType::Dynamic, JPH::RVec3(0.f, 10.f, 0.f));
        const JPH::BodyID staticID = createBody(JPH::EMotionType::Static, JPH::RVec3(20.f, 0.f, 0.f));
        const JPH::BodyID kinematicID = createBody(JPH::EMotionType::Kinematic, JPH::RVec3(-20.f, 0.f, 0.f));
        SCOPE_EXIT
        {
            backend._drags.fill({});
            for (const JPH::BodyID id : { dynamicID, staticID, kinematicID })
            {
                if (!id.IsInvalid())
                {
                    if (bodies.IsAdded(id))
                    {
                        bodies.RemoveBody(id);
                    }
                    bodies.DestroyBody(id);
                }
            }
        };
        if (dynamicID.IsInvalid() || staticID.IsInvalid() || kinematicID.IsInvalid())
        {
            return result;
        }

        result._refusesStatic = !backend.beginDrag(0u, staticID, float3{ 20.f, 0.5f, 0.f });
        result._refusesKinematic = !backend.beginDrag(0u, kinematicID, float3{ -20.f, 0.5f, 0.f });

        const JPH::Vec3 gravity = backend._physicsSystem->GetGravity();
        backend._physicsSystem->SetGravity(JPH::Vec3::sZero());
        if (backend.applyImpulse(dynamicID, float3{ 2000.f, 0.f, 0.f }, float3{ 0.f, 10.f, 0.f }))
        {
            result._impulseVelocity = fromJoltVec3(JPH::RVec3(bodies.GetLinearVelocity(dynamicID)));
        }
        bodies.SetLinearAndAngularVelocity(dynamicID, JPH::Vec3::sZero(), JPH::Vec3::sZero());
        bodies.SetPositionAndRotation(dynamicID, JPH::RVec3(0.f, 10.f, 0.f), JPH::Quat::sIdentity(), JPH::EActivation::Activate);
        backend._physicsSystem->SetGravity(gravity);

        // Spring: pull the top-face centre 2 m sideways and hold it there against gravity
        const float3 springTarget{ 2.f, 10.5f, 0.f };
        if (!backend.beginDrag(0u, dynamicID, float3{ 0.f, 10.5f, 0.f }))
        {
            return result;
        }
        result._springOvershoot = 0.f;
        for (U32 tick = 0u; tick < 180u; ++tick)
        {
            backend.dragTarget(0u, springTarget, PhysicsDragMode::SPRING);
            backend.frameStartedInternal(tickUS);
            result._springOvershoot = std::max(result._springOvershoot, grabPoint(0u).x - springTarget.x);
        }
        result._springError = grabPoint(0u).distance(springTarget);

        // Carry: the grab point reaches a target 0.4 m away in one tick, and the body keeps its velocity on release
        const float3 carryTarget = grabPoint(0u) + float3{ 0.f, 0.f, 0.4f };
        backend.dragTarget(0u, carryTarget, PhysicsDragMode::CARRY);
        backend.frameStartedInternal(tickUS);
        result._carryError = grabPoint(0u).distance(carryTarget);
        backend.endDrag(0u);
        backend.frameStartedInternal(tickUS);
        result._carryReleaseSpeed = bodies.GetLinearVelocity(dynamicID).Length();

        if (backend.beginDrag(1u, dynamicID, fromJoltVec3(bodies.GetCenterOfMassPosition(dynamicID))))
        {
            bodies.RemoveBody(dynamicID);
            backend.frameStartedInternal(tickUS);
            float3 point{};
            result._endsWhenRemoved = !backend.dragGrabPoint(1u, point) && backend._drags[1]._bodyID.IsInvalid();
        }

        result._valid = true;
        return result;
    }

    PhysicsJoltRayTestAccess::RadialImpulseProbe PhysicsJoltRayTestAccess::probeRadialImpulse(PhysicsJolt& backend)
    {
        const JPH::ShapeRefC box = new JPH::BoxShape(JPH::Vec3::sReplicate(0.5f), 0.f);
        auto& bodies = backend._physicsSystem->GetBodyInterface();

        const auto createBody = [&](const JPH::EMotionType motion, const JPH::RVec3 position)
        {
            JPH::BodyCreationSettings settings(box.GetPtr(), position, JPH::Quat::sIdentity(), motion,
                                               motion == JPH::EMotionType::Static ? Layers::NON_MOVING : Layers::MOVING);
            settings.mLinearDamping = 0.f;
            return bodies.CreateAndAddBody(settings, JPH::EActivation::Activate);
        };

        RadialImpulseProbe result{};
        const JPH::BodyID nearID = createBody(JPH::EMotionType::Dynamic, JPH::RVec3(2.f, 0.f, 0.f));
        const JPH::BodyID farID = createBody(JPH::EMotionType::Dynamic, JPH::RVec3(0.f, 0.f, 6.f));
        const JPH::BodyID outsideID = createBody(JPH::EMotionType::Dynamic, JPH::RVec3(-12.f, 0.f, 0.f));
        const JPH::BodyID staticID = createBody(JPH::EMotionType::Static, JPH::RVec3(0.f, 0.f, -3.f));
        SCOPE_EXIT
        {
            for (const JPH::BodyID id : { nearID, farID, outsideID, staticID })
            {
                if (!id.IsInvalid())
                {
                    bodies.RemoveBody(id);
                    bodies.DestroyBody(id);
                }
            }
        };
        if (nearID.IsInvalid() || farID.IsInvalid() || outsideID.IsInvalid() || staticID.IsInvalid())
        {
            return result;
        }

        result._bodiesPushed = backend.applyRadialImpulse(VECTOR3_ZERO, 8.f, 20000.f, 40.f);
        const JPH::Vec3 nearVelocity = bodies.GetLinearVelocity(nearID);
        result._nearSpeed = nearVelocity.Length();
        result._pushesOutward = nearVelocity.GetX() > 0.f;
        result._farSpeed = bodies.GetLinearVelocity(farID).Length();
        result._outsideSpeed = bodies.GetLinearVelocity(outsideID).Length();

        bodies.SetLinearVelocity(nearID, JPH::Vec3::sZero());
        const U32 cappedBodies = backend.applyRadialImpulse(VECTOR3_ZERO, 8.f, 20000.f, 1.f);
        DIVIDE_UNUSED(cappedBodies);
        result._cappedSpeed = bodies.GetLinearVelocity(nearID).Length();

        result._valid = true;
        return result;
    }

    PhysicsJoltRayTestAccess::RampProbe PhysicsJoltRayTestAccess::dropSphereFromRamp(PhysicsJolt& backend)
    {
        const vec2<U16> dimensions{ 16u, 20u };
        vector<VertexBuffer::Vertex> vertices(to_size(dimensions.x) * dimensions.y);
        for (U32 z = 0u; z < dimensions.y; ++z)
        {
            for (U32 x = 0u; x < dimensions.x; ++x)
            {
                const F32 xf = to_F32(x) - 8.f;
                const F32 zf = to_F32(z) - 6.f;
                const F32 height = 0.2f * std::max(0.f, std::abs(xf) - 3.f) + 0.2f * std::max(0.f, std::abs(zf - 3.f) - 5.f);
                vertices[to_size(z) * dimensions.x + x]._position = { xf, height, zf };
            }
        }

        const JPH::ShapeRefC terrain = AcquireTerrainHeightfield(nullptr, vertices, dimensions);
        if (terrain == nullptr)
        {
            return {};
        }

        const JPH::ShapeRefC ramp = new JPH::BoxShape(JPH::Vec3(2.f, 0.01f, 1.5f), 0.01f);
        const JPH::ShapeRefC sphere = new JPH::SphereShape(0.5f);
        const JPH::BodyCreationSettings ground(terrain.GetPtr(), JPH::RVec3::sZero(), JPH::Quat::sIdentity(),
                                               JPH::EMotionType::Static, Layers::NON_MOVING);
        const JPH::BodyCreationSettings incline(ramp.GetPtr(), JPH::RVec3(0.f, 2.5f, 0.f),
                                                JPH::Quat::sRotation(JPH::Vec3::sAxisX(), JPH::JPH_PI / 6.f),
                                                JPH::EMotionType::Static, Layers::NON_MOVING);
        JPH::BodyCreationSettings falling(sphere.GetPtr(), JPH::RVec3(0.f, 5.f, -0.4f), JPH::Quat::sIdentity(),
                                          JPH::EMotionType::Dynamic, Layers::MOVING);
        falling.mMotionQuality = JPH::EMotionQuality::LinearCast;
        falling.mLinearDamping = 0.5f;
        falling.mAngularDamping = 0.5f;
        auto& world = *backend._physicsSystem;
        auto& bodies = world.GetBodyInterface();
        const JPH::BodyID terrainID = bodies.CreateAndAddBody(ground, JPH::EActivation::DontActivate);
        const JPH::BodyID rampID = bodies.CreateAndAddBody(incline, JPH::EActivation::DontActivate);
        const JPH::BodyID sphereID = bodies.CreateAndAddBody(falling, JPH::EActivation::Activate);
        SCOPE_EXIT
        {
            for (const JPH::BodyID id : { sphereID, rampID, terrainID })
            {
                if (!id.IsInvalid())
                {
                    bodies.RemoveBody(id);
                    bodies.DestroyBody(id);
                }
            }
        };
        if (terrainID.IsInvalid() || rampID.IsInvalid() || sphereID.IsInvalid())
        {
            return {};
        }

        class ContactProbe final : public JPH::ContactListener
        {
        public:
            ContactProbe(const JPH::BodyID sphere, const JPH::BodyID ramp, const JPH::BodyID terrain)
                : _sphere(sphere), _ramp(ramp), _terrain(terrain)
            {
            }

            void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold&, JPH::ContactSettings&) override
            {
                const JPH::BodyID other = a.GetID() == _sphere ? b.GetID() : b.GetID() == _sphere ? a.GetID() : JPH::BodyID{};
                if (other == _ramp)
                {
                    _rampHit.store(true, std::memory_order_relaxed);
                }
                if (other == _terrain)
                {
                    _terrainHit.store(true, std::memory_order_relaxed);
                }
            }

            std::atomic_bool _rampHit = false;
            std::atomic_bool _terrainHit = false;

        private:
            JPH::BodyID _sphere;
            JPH::BodyID _ramp;
            JPH::BodyID _terrain;
        };

        ContactProbe listener(sphereID, rampID, terrainID);
        auto* previous = world.GetContactListener();
        world.SetContactListener(&listener);
        SCOPE_EXIT { world.SetContactListener(previous); };

        RampProbe result;
        for (U32 tick = 1u; tick <= 900u; ++tick)
        {
            backend.frameStartedInternal(16'666u);
            if (result._rampContactTick == 0u && listener._rampHit.load(std::memory_order_relaxed))
            {
                result._rampContactTick = tick;
            }
            if (result._rampContactTick != 0u && result._rampExitTick == 0u && bodies.GetPosition(sphereID).GetZ() > 1.8f)
            {
                result._rampExitTick = tick;
            }
            if (result._terrainContactTick == 0u && listener._terrainHit.load(std::memory_order_relaxed))
            {
                result._terrainContactTick = tick;
            }
        }
        result._restingHeight = to_F32(bodies.GetPosition(sphereID).GetY());
        result._restingSpeed = bodies.GetLinearVelocity(sphereID).Length();
        return result;
    }

    void PhysicsJoltRayTestAccess::configureShapeCache(PhysicsJolt& backend, const ResourcePath& directory, const bool enabled)
    {
        backend._shapeCache->configure(directory, enabled);
    }

    PhysicsJoltRayTestAccess::ShapeCacheCounters PhysicsJoltRayTestAccess::shapeCacheCounters(PhysicsJolt& backend)
    {
        const JoltShapeCache::Counters& counters = backend._shapeCache->counters();
        return ShapeCacheCounters{ counters._cooks, counters._memoryHits, counters._diskHits, counters._diskWrites,
                                   counters._diskRejects, backend._shapeCache->memoryEntries() };
    }

    void PhysicsJoltRayTestAccess::releaseUnusedCachedShapes(PhysicsJolt& backend)
    {
        backend._shapeCache->releaseUnused();
    }

    PhysicsJoltRayTestAccess::ShapeCacheProbe PhysicsJoltRayTestAccess::acquireCachedCube(PhysicsJolt& backend, const bool convexHull,
                                                                                         const F32 halfSize, const float3& scale)
    {
        const vector<VertexBuffer::Vertex> vertices
        {
            { ._position = { -halfSize, -halfSize, -halfSize } },
            { ._position = {  halfSize, -halfSize, -halfSize } },
            { ._position = {  halfSize, -halfSize,  halfSize } },
            { ._position = { -halfSize, -halfSize,  halfSize } },
            { ._position = { -halfSize,  halfSize, -halfSize } },
            { ._position = {  halfSize,  halfSize, -halfSize } },
            { ._position = {  halfSize,  halfSize,  halfSize } },
            { ._position = { -halfSize,  halfSize,  halfSize } }
        };
        const vector<U32> indices
        {
            4u, 6u, 5u, 4u, 7u, 6u, 0u, 1u, 2u, 0u, 2u, 3u,
            0u, 5u, 1u, 0u, 4u, 5u, 3u, 2u, 6u, 3u, 6u, 7u,
            0u, 3u, 7u, 0u, 7u, 4u, 1u, 5u, 6u, 1u, 6u, 2u
        };

        const JPH::ShapeRefC shape = convexHull
            ? AcquireStaticConvexHull(backend._shapeCache.get(), vertices, indices, 0u, indices.size())
            : AcquireStaticMesh(backend._shapeCache.get(), vertices, indices, 0u, indices.size());
        ShapeCacheProbe probe;
        if (shape == nullptr)
        {
            return probe;
        }
        const JPH::ShapeRefC scaled = ScaleStaticShape(*shape.GetPtr(), scale);
        if (scaled == nullptr)
        {
            return probe;
        }

        const JPH::Vec3 extent = scaled->GetLocalBounds().GetSize();
        probe._valid = true;
        probe._shape = shape.GetPtr();
        probe._scaledExtents = float3{ extent.GetX(), extent.GetY(), extent.GetZ() };
        return probe;
    }

    bool PhysicsJoltRayTestAccess::rejectsDegenerateConvexHull(PhysicsJolt& backend)
    {
        if (backend._physicsSystem == nullptr)
        {
            return false;
        }

        const vector<VertexBuffer::Vertex> vertices
        {
            { ._position = { 0.f, 0.f, 0.f } },
            { ._position = { 1.f, 0.f, 0.f } },
            { ._position = { 1.f, 0.f, 1.f } },
            { ._position = { 0.f, 0.f, 1.f } }
        };
        const vector<U32> indices{ 0u, 1u, 2u, 0u, 2u, 3u };
        return CookStaticConvexHull(vertices, indices, 0u, indices.size()) == nullptr;
    }

    bool PhysicsJoltRayTestAccess::rejectsMalformedConvexHullIndices(PhysicsJolt& backend)
    {
        if (backend._physicsSystem == nullptr)
        {
            return false;
        }

        const vector<VertexBuffer::Vertex> vertices
        {
            { ._position = { 0.f, 0.f, 0.f } },
            { ._position = { 1.f, 0.f, 0.f } },
            { ._position = { 0.f, 1.f, 0.f } }
        };
        const vector<U32> indices{ 0u, 1u, 99u };
        return CookStaticConvexHull(vertices, indices, 0u, indices.size()) == nullptr;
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

    PhysicsJoltRayTestAccess::FluidProbe PhysicsJoltRayTestAccess::probeFluidVolume(PhysicsJolt& backend, const FluidProbeSetup& setup)
    {
        if (backend._physicsSystem == nullptr)
        {
            return {};
        }

        JPH::BodyInterface& bodies = backend._physicsSystem->GetBodyInterface();
        const JPH::ShapeRefC shape = new JPH::BoxShape(JPH::Vec3::sReplicate(0.5f));
        JPH::BodyCreationSettings settings(shape.GetPtr(), JPH::RVec3(setup._bodyStart.x, setup._bodyStart.y, setup._bodyStart.z),
                                           JPH::Quat::sIdentity(),
                                           setup._kinematic ? JPH::EMotionType::Kinematic : JPH::EMotionType::Dynamic,
                                           Layers::MOVING);
        settings.mLinearVelocity = JPH::Vec3(setup._bodyVelocity.x, setup._bodyVelocity.y, setup._bodyVelocity.z);
        settings.mLinearDamping = 0.f;
        settings.mAngularDamping = 0.f;
        const JPH::BodyID bodyID = bodies.CreateAndAddBody(settings, JPH::EActivation::Activate);
        if (bodyID.IsInvalid())
        {
            return {};
        }

        const U32 slot = backend._fluidVolumes.acquire();
        SCOPE_EXIT
        {
            backend._fluidVolumes.release(slot);
            bodies.RemoveBody(bodyID);
            bodies.DestroyBody(bodyID);
        };
        auto valid = backend._fluidVolumes.update(slot, BoundingBox(setup._volumeMin, setup._volumeMax), setup._fluid);
        DIVIDE_UNUSED(valid);
        backend._fluidVolumes.setActive(slot, setup._volumeActive);

        FluidProbe result;
        result._activeVolumes = backend.bodyCounts()._fluidVolumes;
        const U32 buoyantBefore = backend._perfBuoyantBodies;
        for (U32 tick = 0u; tick < setup._ticks; ++tick)
        {
            backend.frameStartedInternal(setup._tickUS);
        }
        result._asleepBeforeRaise = !bodies.IsActive(bodyID);
        if (setup._raiseSurfaceBy != 0.f)
        {
            const float3 raisedMax{ setup._volumeMax.x, setup._volumeMax.y + setup._raiseSurfaceBy, setup._volumeMax.z };
            valid = backend._fluidVolumes.update(slot, BoundingBox(setup._volumeMin, raisedMax), setup._fluid);
            DIVIDE_UNUSED(valid);
            for (U32 tick = 0u; tick < setup._ticksAfterRaise; ++tick)
            {
                backend.frameStartedInternal(setup._tickUS);
            }
        }
        result._asleep = !bodies.IsActive(bodyID);
        result._buoyantImpulses = backend._perfBuoyantBodies - buoyantBefore;

        const JPH::RVec3 position = bodies.GetPosition(bodyID);
        const JPH::Vec3 velocity = bodies.GetLinearVelocity(bodyID);
        result._finalPosition = { to_F32(position.GetX()), to_F32(position.GetY()), to_F32(position.GetZ()) };
        result._finalVelocity = { velocity.GetX(), velocity.GetY(), velocity.GetZ() };
        result._valid = true;
        return result;
    }

    PhysicsJoltRayTestAccess::CharacterProbe PhysicsJoltRayTestAccess::probeCharacter(PhysicsJolt& backend, const CharacterProbeSetup& setup)
    {
        if (backend._physicsSystem == nullptr)
        {
            return {};
        }

        JPH::BodyInterface& bodies = backend._physicsSystem->GetBodyInterface();
        vector<JPH::BodyID> boxIDs;
        U32 fluidSlot = U32_MAX;
        std::unique_ptr<SceneNode> querySceneNode;
        ECS::ECSEngine engine;
        SceneGraphNodeDescriptor queryNodeDescriptor{};
        SceneGraphNode* queryNode = nullptr;
        if (setup._nodeBackedQuery)
        {
            ResourceDescriptorBase querySceneNodeDescriptor{ "CharacterRayQuerySceneNode" };
            querySceneNode = std::make_unique<SceneNode>(querySceneNodeDescriptor, SceneNodeType::TYPE_TRANSFORM, 0u);
            queryNodeDescriptor._name = "CharacterRayQueryNode";
            queryNodeDescriptor._nodeHandle._handle = Handle<SceneNode>{ ._generation = 0u, ._index = 0u };
            queryNodeDescriptor._nodeHandle._nodePtr = querySceneNode.get();
            queryNodeDescriptor._nodeHandle._type = SceneNodeType::TYPE_TRANSFORM;
            queryNodeDescriptor._nodeHandle._deleter = [] {};
            queryNodeDescriptor._serialize = false;
        }
        const ECS::EntityId entityId = setup._nodeBackedQuery
            ? engine.GetEntityManager()->CreateEntity<SceneGraphNode>(backend.context(), nullptr, queryNodeDescriptor)
            : engine.GetEntityManager()->CreateEntity<TickPoseHarnessEntity>();
        if (setup._nodeBackedQuery)
        {
            queryNode = static_cast<SceneGraphNode*>(engine.GetEntityManager()->GetEntity(entityId));
        }
        std::unique_ptr<PhysicsCharacterJolt> character;
        SCOPE_EXIT
        {
            character.reset();
            if (fluidSlot != U32_MAX)
            {
                backend._fluidVolumes.release(fluidSlot);
            }
            for (const JPH::BodyID bodyID : boxIDs)
            {
                bodies.RemoveBody(bodyID);
                bodies.DestroyBody(bodyID);
            }
            engine.GetEntityManager()->DestroyAndRemoveEntity(entityId);
        };

        JPH::BodyID firstDynamicBox;
        JPH::BodyID firstKinematicBox;
        for (const CharacterProbeBox& box : setup._boxes)
        {
            const bool kinematic = !box._dynamic && box._velocity != float3{};
            const JPH::ObjectLayer solidLayer = box._dynamic || kinematic ? Layers::MOVING : Layers::NON_MOVING;
            const JPH::ObjectLayer layer = box._nonBlocking ? Layers::NON_BLOCKING : solidLayer;
            const JPH::ShapeRefC shape = new JPH::BoxShape(JPH::Vec3(box._halfExtents.x, box._halfExtents.y, box._halfExtents.z),
                                                           std::min(JPH::cDefaultConvexRadius, 0.5f * std::min({ box._halfExtents.x, box._halfExtents.y, box._halfExtents.z })));
            const JPH::BodyCreationSettings settings(shape.GetPtr(), JPH::RVec3(box._center.x, box._center.y, box._center.z),
                                                     JPH::Quat::sRotation(JPH::Vec3::sAxisX(), -JPH::DegreesToRadians(box._pitchDegrees)),
                                                     box._dynamic ? JPH::EMotionType::Dynamic : kinematic ? JPH::EMotionType::Kinematic : JPH::EMotionType::Static,
                                                     layer);
            const JPH::BodyID bodyID = bodies.CreateAndAddBody(settings, box._dynamic || kinematic ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
            if (bodyID.IsInvalid())
            {
                return {};
            }
            boxIDs.push_back(bodyID);
            if (box._dynamic && firstDynamicBox.IsInvalid())
            {
                firstDynamicBox = bodyID;
            }
            if (kinematic && firstKinematicBox.IsInvalid())
            {
                firstKinematicBox = bodyID;
            }
        }
        backend._physicsSystem->OptimizeBroadPhase();

        if (setup._hasFluid)
        {
            fluidSlot = backend._fluidVolumes.acquire();
            auto valid = backend._fluidVolumes.update(fluidSlot, BoundingBox(setup._fluidMin, setup._fluidMax), setup._fluid);
            DIVIDE_UNUSED(valid);
            backend._fluidVolumes.setActive(fluidSlot, true);
        }

        auto* controller = engine.GetComponentManager()->AddComponent<CharacterControllerComponent>(entityId, queryNode, backend.context());
        if (controller == nullptr)
        {
            return {};
        }
        controller->settings(setup._settings);

        CharacterProbe result;
        for (const EditorComponentField& field : controller->editorComponent().fields())
        {
            result._editorFieldNames.emplace_back(field._name.c_str());
        }
        const I32 bodiesBefore = to_I32(backend._physicsSystem->GetNumBodies());
        PhysicsCharacterSettings settings = setup._settings;
        const bool corrected = SanitizePhysicsCharacterSettings(settings);
        const quatf nodeOrientation( WORLD_Y_AXIS, Angle::to_RADIANS( Angle::DEGREES_F{ setup._nodeYawDegrees } ) );
        character = std::make_unique<PhysicsCharacterJolt>(*controller, backend, settings, corrected, setup._start, nodeOrientation);
        result._bodiesAdded = to_I32(backend._physicsSystem->GetNumBodies()) - bodiesBefore;
        result._charactersCounted = backend.bodyCounts()._characters;

        const auto toFloat3 = [](const JPH::RVec3& value)
        {
            return float3{ to_F32(value.GetX()), to_F32(value.GetY()), to_F32(value.GetZ()) };
        };
        if (!firstDynamicBox.IsInvalid())
        {
            result._dynamicBoxStart = toFloat3(bodies.GetPosition(firstDynamicBox));
        }

        if (setup._sceneNode)
        {
            character->_testNode._active = true;
            character->_testNode._local._translation = setup._start;
            character->_testNode._local._orientation = nodeOrientation;
            if (setup._parentedToKinematicBox && !firstKinematicBox.IsInvalid())
            {
                const float3 boxCenter = toFloat3(bodies.GetPosition(firstKinematicBox));
                character->_testNode._parentWorld._translation = boxCenter;
                character->_testNode._local._translation = setup._start - boxCenter;
            }
        }

        const F32 tickSeconds = Time::MicrosecondsToSeconds<F32>(setup._tickUS);
        result._maxHeight = setup._start.y;
        U32 tickIndex = 0u;
        // Frame starts sync settings; only the harness's post-change ticks need it
        bool resyncSettings = false;
        const auto runTicks = [&](const U32 ticks)
        {
            for (U32 tick = 0u; tick < ticks; ++tick, ++tickIndex)
            {
                float3 velocity = controller->velocity();
                velocity.x = setup._walkVelocity.x;
                velocity.z = setup._walkVelocity.z;
                controller->velocity(velocity);
                const bool platformMoves = tickIndex >= setup._platformMoveFromTick && tickIndex < setup._platformMoveUntilTick;
                for (size_t i = 0u; i < setup._boxes.size() && i < boxIDs.size(); ++i)
                {
                    const CharacterProbeBox& box = setup._boxes[i];
                    if (box._dynamic || box._velocity == float3{})
                    {
                        continue;
                    }
                    const float3 step = platformMoves ? box._velocity * tickSeconds : float3{};
                    const JPH::RVec3 next = bodies.GetPosition(boxIDs[i]) + JPH::Vec3(step.x, step.y, step.z);
                    bodies.MoveKinematic(boxIDs[i], next, bodies.GetRotation(boxIDs[i]), tickSeconds);
                    if (boxIDs[i] == firstKinematicBox && setup._parentedToKinematicBox)
                    {
                        character->_testNode._parentWorld._translation = toFloat3(next);
                    }
                }
                if (setup._sceneNode)
                {
                    character->syncPoseFromSceneNode();
                }
                if (resyncSettings)
                {
                    character->syncSettings();
                }
                backend.frameStartedInternal(setup._tickUS);
                if (setup._sceneNode)
                {
                    if (tickIndex == setup._parentShiftTick)
                    {
                        character->_testNode._parentWorld._translation += setup._parentShift;
                    }
                    backend.frameEndedInternal(setup._tickUS);
                }
                result._maxHeight = std::max(result._maxHeight, character->position().y);
                result._maxPublishedVerticalVelocity = std::max(result._maxPublishedVerticalVelocity, controller->velocity().y);
                if (!controller->isSupported())
                {
                    ++result._ticksUnsupported;
                }
            }
        };

        if (setup._jumpSpeed > 0.f)
        {
            controller->velocity({ 0.f, setup._jumpSpeed, 0.f });
        }
        runTicks(setup._ticks);

        if ( setup._resetToStart && setup._sceneNode )
        {
            result._positionBeforeReset    = character->position();
            result._velocityBeforeReset    = controller->velocity();
            result._groundStateBeforeReset = controller->groundState();

            const float3 startLocal                  = setup._start - character->_testNode.parentWorld()._translation;
            character->_testNode._local._translation = startLocal;
            character->resetSimulationState();
            result._positionAfterReset          = character->joltPosition();
            result._velocityAfterReset          = controller->velocity();
            result._groundStateAfterReset       = controller->groundState();
            result._groundNormalAfterReset      = controller->groundNormal();
            result._groundVelocityAfterReset    = controller->groundVelocity();
            result._submergedFractionAfterReset = controller->submergedFraction();

            const U32 teleportsBefore = character->_testNode._teleports;
            character->syncPoseFromSceneNode();
            result._teleportsAfterReset = character->_testNode._teleports - teleportsBefore;
            character->writeBack();
            result._nodeAfterReset =
                character->_testNode.parentWorld()._translation + character->_testNode._local._translation;
            result._writeBackMovedNodeAfterReset = !( character->_testNode._local._translation == startLocal );
        }

        if (setup._teleport)
        {
            if (setup._sceneNode)
            {
                const U32 teleportsBefore = character->_testNode._teleports;
                const TransformValues parentWorld = character->_testNode.parentWorld();
                character->_testNode._local._translation = setup._teleportTo - parentWorld._translation;
                character->syncPoseFromSceneNode();
                result._teleported = character->_testNode._teleports > teleportsBefore;
            }
            else
            {
                result._teleported = character->syncPose(setup._teleportTo, quatf{});
            }
        }
        if (setup._changeSettings)
        {
            controller->settings(setup._changedSettings);
            character->syncSettings();
        }
        if (setup._removeLastBoxAfterChange && !boxIDs.empty())
        {
            bodies.RemoveBody(boxIDs.back());
            bodies.DestroyBody(boxIDs.back());
            boxIDs.pop_back();
            resyncSettings = true;
        }
        if (setup._recreateAfterChange)
        {
            const float3 feet = character->position();
            const auto testNode = character->_testNode;
            character.reset();
            if (setup._removeLastBoxBeforeRecreate && !boxIDs.empty())
            {
                bodies.RemoveBody(boxIDs.back());
                bodies.DestroyBody(boxIDs.back());
                boxIDs.pop_back();
            }
            PhysicsCharacterSettings recreated = controller->settings();
            const bool recreatedCorrected = SanitizePhysicsCharacterSettings(recreated);
            character = std::make_unique<PhysicsCharacterJolt>(*controller, backend, recreated, recreatedCorrected, feet, nodeOrientation);
            character->_testNode = testNode;
        }
        runTicks(setup._ticksAfterChange);

        const float3 feet = character->position();
        JPH::RayCastResult hit;
        const JPH::RRayCast ray(JPH::RVec3(feet.x, feet.y + 20.f, feet.z), JPH::Vec3(0.f, -40.f, 0.f));
        if (backend._physicsSystem->GetNarrowPhaseQuery().CastRay(ray, hit))
        {
            result._rayHitHeight = to_F32(ray.GetPointOnRay(hit.mFraction).GetY());
            result._rayHitsCharacter = CharacterFromUserData(bodies.GetUserData(hit.mBodyID)) == character.get();
        }
        if (queryNode != nullptr)
        {
            Ray sceneRay{};
            sceneRay._origin = { feet.x, feet.y + 20.f, feet.z, 1.f };
            sceneRay._direction = { 0.f, -1.f, 0.f, 0.f };
            PhysicsRayQueryScratch scratch;
            vector<SGNRayResult> sceneHits;
            result._publicRayQueryExecuted = backend.intersect(sceneRay, { 0.f, 40.f }, sceneHits, scratch) == PhysicsQueryStatus::EXECUTED;
            result._queryNodeGUID = queryNode->getGUID();
            const auto nodeHit = std::find_if(sceneHits.begin(), sceneHits.end(),
                                              [&](const SGNRayResult& sceneHit) { return sceneHit.sgnGUID == result._queryNodeGUID; });
            if (nodeHit != sceneHits.end())
            {
                result._queryHitGUID = nodeHit->sgnGUID;
            }
        }

        result._finalPosition = feet;
        result._finalVelocity = controller->velocity();
        if (setup._sceneNode)
        {
            const TransformValues parentWorld = character->_testNode.parentWorld();
            result._nodeWorldPosition = ComposeWorldTransform(character->_testNode._local, &parentWorld, false)._translation;
        }
        result._nodeTeleports = character->_testNode._teleports;
        if (!firstKinematicBox.IsInvalid())
        {
            result._kinematicBoxEnd = toFloat3(bodies.GetPosition(firstKinematicBox));
        }
        result._groundState = controller->groundState();
        result._submergedFraction = controller->submergedFraction();
        result._shapeChangeRejected = controller->shapeChangeRejected();
        if (!firstDynamicBox.IsInvalid())
        {
            result._dynamicBoxEnd = toFloat3(bodies.GetPosition(firstDynamicBox));
        }

        character.reset();
        result._bodiesLeftBehind = to_I32(backend._physicsSystem->GetNumBodies()) - bodiesBefore;
        result._valid = true;
        return result;
    }

    PhysicsJoltRayTestAccess::CharacterHierarchyProbe PhysicsJoltRayTestAccess::probeCharacterHierarchy(PhysicsJolt& backend, const U32 ticks)
    {
        if (backend._physicsSystem == nullptr)
        {
            return {};
        }

        JPH::BodyInterface& bodies = backend._physicsSystem->GetBodyInterface();
        ECS::ECSEngine engine;
        const ECS::EntityId parentEntity = engine.GetEntityManager()->CreateEntity<TickPoseHarnessEntity>();
        const ECS::EntityId childEntity = engine.GetEntityManager()->CreateEntity<TickPoseHarnessEntity>();
        std::unique_ptr<PhysicsCharacterJolt> parent;
        std::unique_ptr<PhysicsCharacterJolt> child;
        JPH::BodyID ground;
        SCOPE_EXIT
        {
            child.reset();
            parent.reset();
            if (!ground.IsInvalid())
            {
                bodies.RemoveBody(ground);
                bodies.DestroyBody(ground);
            }
            engine.GetEntityManager()->DestroyAndRemoveEntity(childEntity);
            engine.GetEntityManager()->DestroyAndRemoveEntity(parentEntity);
        };

        const JPH::BodyCreationSettings groundSettings(new JPH::BoxShape(JPH::Vec3(50.f, 0.5f, 50.f)), JPH::RVec3(0.f, -0.5f, 0.f),
                                                       JPH::Quat::sIdentity(), JPH::EMotionType::Static, Layers::NON_MOVING);
        ground = bodies.CreateAndAddBody(groundSettings, JPH::EActivation::DontActivate);
        if (ground.IsInvalid())
        {
            return {};
        }
        backend._physicsSystem->OptimizeBroadPhase();

        auto* parentController = engine.GetComponentManager()->AddComponent<CharacterControllerComponent>(parentEntity, nullptr, backend.context());
        auto* childController = engine.GetComponentManager()->AddComponent<CharacterControllerComponent>(childEntity, nullptr, backend.context());
        if (parentController == nullptr || childController == nullptr)
        {
            return {};
        }

        const PhysicsCharacterSettings settings{};
        const float3 parentStart{ 0.f, 0.f, 0.f };
        const float3 childStart{ 0.f, 0.f, 3.f };
        // Created child first, so the simulation order is child, parent
        child = std::make_unique<PhysicsCharacterJolt>(*childController, backend, settings, false, childStart, quatf{});
        parent = std::make_unique<PhysicsCharacterJolt>(*parentController, backend, settings, false, parentStart, quatf{});

        parent->_testNode._active = true;
        parent->_testNode._local._translation = parentStart;
        child->_testNode._active = true;
        child->_testNode._parentNode = &parent->_testNode;
        child->_testNode._depth = 1u;
        child->_testNode._local._translation = childStart - parentStart;

        const U64 tickUS = 33'333u;
        CharacterHierarchyProbe result;
        for (U32 tick = 0u; tick < ticks; ++tick)
        {
            parentController->velocity({ 2.f, 0.f, 0.f });
            child->syncPoseFromSceneNode();
            parent->syncPoseFromSceneNode();
            backend.frameStartedInternal(tickUS);
            backend.frameEndedInternal(tickUS);
        }

        const TransformValues parentWorld = parent->_testNode.parentWorld();
        const TransformValues parentNodeWorld = ComposeWorldTransform(parent->_testNode._local, &parentWorld, false);
        const TransformValues childNodeWorld = ComposeWorldTransform(child->_testNode._local, &parentNodeWorld, false);
        result._childFeet = child->position();
        result._childNodeWorld = childNodeWorld._translation;
        result._parentFeet = parent->position();
        result._childNodeTeleports = child->_testNode._teleports;
        result._valid = true;
        return result;
    }

    namespace Attorney
    {
        class CharacterControllerTestAccess
        {
            [[nodiscard]] static PhysicsCharacter* character(const CharacterControllerComponent& comp) noexcept
            {
                return CharacterControllerComponent::Attorney::character(comp);
            }
            static void character(CharacterControllerComponent& comp, PhysicsCharacter* character)
            {
                CharacterControllerComponent::Attorney::character(comp, character);
            }
            friend class Divide::PhysicsJoltRayTestAccess;
        };
    }

    struct PhysicsJoltRayTestAccess::CharacterRig::Impl
    {
        explicit Impl(PhysicsJolt& backend)
            : _backend(backend)
        {
        }

        PhysicsJolt& _backend;
        ECS::ECSEngine _engine;
        std::unique_ptr<SceneNode> _sceneNode;
        vector<JPH::BodyID> _boxes;
        vector<ECS::EntityId> _entities;
        vector<CharacterControllerComponent*> _controllers;

        [[nodiscard]] PhysicsCharacterJolt& character(const size_t index) const
        {
            return *static_cast<PhysicsCharacterJolt*>(Attorney::CharacterControllerTestAccess::character(*_controllers[index]));
        }
    };

    PhysicsJoltRayTestAccess::CharacterRig::CharacterRig(PhysicsJolt& backend, const vector<CharacterProbeBox>& boxes, const vector<CharacterRigSetup>& characters)
        : _impl(std::make_unique<Impl>(backend))
    {
        JPH::BodyInterface& bodies = backend._physicsSystem->GetBodyInterface();
        for (const CharacterProbeBox& box : boxes)
        {
            const JPH::BodyCreationSettings settings(new JPH::BoxShape(JPH::Vec3(box._halfExtents.x, box._halfExtents.y, box._halfExtents.z)),
                                                     JPH::RVec3(box._center.x, box._center.y, box._center.z),
                                                     JPH::Quat::sRotation(JPH::Vec3::sAxisX(), -JPH::DegreesToRadians(box._pitchDegrees)),
                                                     box._dynamic ? JPH::EMotionType::Dynamic : JPH::EMotionType::Static,
                                                     box._dynamic ? Layers::MOVING : Layers::NON_MOVING);
            _impl->_boxes.push_back(bodies.CreateAndAddBody(settings, box._dynamic ? JPH::EActivation::Activate : JPH::EActivation::DontActivate));
        }
        backend._physicsSystem->OptimizeBroadPhase();

        ResourceDescriptorBase sceneNodeDescriptor{ "CharacterRigSceneNode" };
        _impl->_sceneNode = std::make_unique<SceneNode>(sceneNodeDescriptor, SceneNodeType::TYPE_TRANSFORM, 0u);
        for (const CharacterRigSetup& setup : characters)
        {
            SceneGraphNodeDescriptor nodeDescriptor{};
            nodeDescriptor._name = Util::StringFormat("CharacterRigNode_{}", _impl->_entities.size()).c_str();
            nodeDescriptor._nodeHandle._handle = Handle<SceneNode>{ ._generation = 0u, ._index = 0u };
            nodeDescriptor._nodeHandle._nodePtr = _impl->_sceneNode.get();
            nodeDescriptor._nodeHandle._type = SceneNodeType::TYPE_TRANSFORM;
            nodeDescriptor._nodeHandle._deleter = [] {};
            nodeDescriptor._serialize = false;

            const ECS::EntityId entity = _impl->_engine.GetEntityManager()->CreateEntity<SceneGraphNode>(backend.context(), nullptr, nodeDescriptor);
            _impl->_entities.push_back(entity);
            auto* node = static_cast<SceneGraphNode*>(_impl->_engine.GetEntityManager()->GetEntity(entity));
            auto* controller = _impl->_engine.GetComponentManager()->AddComponent<CharacterControllerComponent>(entity, node, backend.context());
            controller->settings(setup._settings);
            controller->stepMode(setup._stepMode);
            controller->innerBody(setup._innerBody);

            auto* character = new PhysicsCharacterJolt(*controller,     //parent
                                                       backend,         //backend
                                                       setup._settings, //settings
                                                       false,           //settingsCorrected
                                                       setup._start,    //feet
                                                       quatf{});        //nodeOrientation
            character->_testNode._active = true;
            character->_testNode._local._translation = setup._start;
            Attorney::CharacterControllerTestAccess::character(*controller, character);
            _impl->_controllers.push_back(controller);
        }
    }

    PhysicsJoltRayTestAccess::CharacterRig::~CharacterRig()
    {
        for (CharacterControllerComponent* controller : _impl->_controllers)
        {
            Attorney::CharacterControllerTestAccess::character(*controller, nullptr);
        }
        for (const ECS::EntityId entity : _impl->_entities)
        {
            _impl->_engine.GetEntityManager()->DestroyAndRemoveEntity(entity);
        }
        JPH::BodyInterface& bodies = _impl->_backend._physicsSystem->GetBodyInterface();
        for (const JPH::BodyID bodyID : _impl->_boxes)
        {
            bodies.RemoveBody(bodyID);
            bodies.DestroyBody(bodyID);
        }
    }

    CharacterControllerComponent& PhysicsJoltRayTestAccess::CharacterRig::controller(const size_t index)
    {
        return *_impl->_controllers[index];
    }

    I64 PhysicsJoltRayTestAccess::CharacterRig::nodeGUID(const size_t index) const
    {
        return _impl->_controllers[index]->parentSGN()->getGUID();
    }

    float3 PhysicsJoltRayTestAccess::CharacterRig::nodePosition(const size_t index) const
    {
        return _impl->character(index)._testNode._local._translation;
    }

    void PhysicsJoltRayTestAccess::CharacterRig::nodePosition(const size_t index, const float3& position)
    {
        _impl->character(index)._testNode._local._translation = position;
    }

    void PhysicsJoltRayTestAccess::CharacterRig::removeBox(const size_t index)
    {
        JPH::BodyInterface& bodies = _impl->_backend._physicsSystem->GetBodyInterface();
        bodies.RemoveBody(_impl->_boxes[index]);
        bodies.DestroyBody(_impl->_boxes[index]);
        _impl->_boxes.erase(_impl->_boxes.begin() + index);
    }

    U32 PhysicsJoltRayTestAccess::CharacterRig::contactRejects() const
    {
        return _impl->_backend._perfCharacterContactReject;
    }

    U32 PhysicsJoltRayTestAccess::CharacterRig::contactOverflows() const
    {
        return _impl->_backend._perfCharacterContactOverflow;
    }

    U32 PhysicsJoltRayTestAccess::CharacterRig::bodyCount() const
    {
        return _impl->_backend.bodyCounts()._bodies;
    }

    void PhysicsJoltRayTestAccess::CharacterRig::frameStart()
    {
        for (size_t i = 0u; i < _impl->_controllers.size(); ++i)
        {
            _impl->character(i).onFrameStart();
        }
    }

    void PhysicsJoltRayTestAccess::CharacterRig::physicsTick(const U64 simulatedStepUS)
    {
        for (size_t i = 0u; i < _impl->_controllers.size(); ++i)
        {
            _impl->character(i).syncPoseFromSceneNode();
        }
        _impl->_backend.fixedUpdate(simulatedStepUS);
    }

    namespace
    {
        std::atomic<U64> g_joltAllocations = 0u;
        JPH::AllocateFunction g_joltAllocate = nullptr;
        JPH::ReallocateFunction g_joltReallocate = nullptr;
        JPH::AlignedAllocateFunction g_joltAlignedAllocate = nullptr;
    }

    PhysicsJoltRayTestAccess::JoltAllocationCounter::JoltAllocationCounter()
    {
        g_joltAllocations = 0u;
        g_joltAllocate = JPH::Allocate;
        g_joltReallocate = JPH::Reallocate;
        g_joltAlignedAllocate = JPH::AlignedAllocate;
        JPH::Allocate = [](const size_t size) { ++g_joltAllocations; return g_joltAllocate(size); };
        JPH::Reallocate = [](void* block, const size_t oldSize, const size_t newSize) { ++g_joltAllocations; return g_joltReallocate(block, oldSize, newSize); };
        JPH::AlignedAllocate = [](const size_t size, const size_t alignment) { ++g_joltAllocations; return g_joltAlignedAllocate(size, alignment); };
    }

    PhysicsJoltRayTestAccess::JoltAllocationCounter::~JoltAllocationCounter()
    {
        JPH::Allocate = g_joltAllocate;
        JPH::Reallocate = g_joltReallocate;
        JPH::AlignedAllocate = g_joltAlignedAllocate;
    }

    U64 PhysicsJoltRayTestAccess::JoltAllocationCounter::count() const noexcept
    {
        return g_joltAllocations;
    }

    PhysicsJoltRayTestAccess::SimulationResetProbe PhysicsJoltRayTestAccess::ProbeSimulationReset(
        PhysicsJolt&                backend,
        const SimulationResetSetup& setup )
    {
        SimulationResetProbe result;
        if ( backend._physicsSystem == nullptr )
        {
            return result;
        }

        JPH::BodyInterface& bodies    = backend._physicsSystem->GetBodyInterface();
        const U32           bodyCount = setup._withChild ? 2u : 1u;

        ECS::ECSEngine                                   engine;
        vector<ECS::EntityId>                            entityIds;
        std::array<std::unique_ptr<PhysicsAssetJolt>, 2> assets;
        SCOPE_EXIT
        {
            for ( auto it = assets.rbegin(); it != assets.rend(); ++it )
            {
                it->reset();
            }
            backend.resetSimulationState();
            for ( const ECS::EntityId entityId : entityIds )
            {
                engine.GetEntityManager()->DestroyAndRemoveEntity( entityId );
            }
        };

        const JPH::ShapeRefC           shape = new JPH::BoxShape( JPH::Vec3::sReplicate( 0.5f ) );
        const BoundingBox              localBounds{ float3{ -0.5f, -0.5f, -0.5f }, float3{ 0.5f, 0.5f, 0.5f } };
        std::array<TransformValues, 2> defaultLocals{};
        defaultLocals[0]._translation = setup._start;
        defaultLocals[1]._translation = setup._childOffset;

        for ( U32 i = 0u; i < bodyCount; ++i )
        {
            entityIds.push_back( engine.GetEntityManager()->CreateEntity<TickPoseHarnessEntity>() );
            auto* rigidBody = engine.GetComponentManager()->AddComponent<RigidBodyComponent>( entityIds.back(),
                                                                                              nullptr,
                                                                                              backend.context() );
            if ( rigidBody == nullptr )
            {
                return result;
            }

            TransformValues parentWorld{};
            if ( i == 1u )
            {
                auto parentFound = assets[0]->pendingNodeWorld( parentWorld );
                DIVIDE_UNUSED( parentFound );
            }
            const TransformValues world = ComposeWorldTransform( defaultLocals[i], &parentWorld, false );

            JPH::BodyCreationSettings settings( shape.GetPtr(),
                                                toJoltVec3( world._translation ),
                                                toJoltQuat( world._orientation ),
                                                JPH::EMotionType::Dynamic,
                                                Layers::MOVING );
            settings.mLinearDamping  = 0.f;
            settings.mAngularDamping = 0.f;
            settings.mAngularVelocity =
                JPH::Vec3( setup._angularVelocity.x, setup._angularVelocity.y, setup._angularVelocity.z );
            const JPH::BodyID bodyID = bodies.CreateAndAddBody( settings, JPH::EActivation::Activate );
            if ( bodyID.IsInvalid() )
            {
                return result;
            }

            assets[i] = std::make_unique<PhysicsAssetJolt>( *rigidBody,                   //parent
                                                            backend,                      //metrics
                                                            *backend._physicsSystem,      //physicsSystem
                                                            backend._wakeScratch,         //wakeScratch
                                                            backend._writeBackGeneration, //writeBackGeneration
                                                            bodyID,                       //bodyID
                                                            world,                        //worldTransform
                                                            localBounds,                  //localBounds
                                                            JPH::ShapeRefC{} );           //cookedStaticShape
            PhysicsAssetJolt& asset = *assets[i];
            bodies.SetUserData( bodyID, reinterpret_cast<JPH::uint64>( &asset ) );
            asset._testNode._active = true;
            asset._testNode._local  = defaultLocals[i];
            asset._testNode._parent = i == 1u ? assets[0].get() : nullptr;
            asset.physicsCollisionGroup( PhysicsGroup::GROUP_DYNAMIC );
        }
        backend._physicsSystem->OptimizeBroadPhase();

        const auto position = [&bodies, &assets]( const U32 index )
        {
            const JPH::RVec3 value = bodies.GetPosition( assets[index]->_bodyID );
            return float3{ to_F32( value.GetX() ), to_F32( value.GetY() ), to_F32( value.GetZ() ) };
        };
        const auto toFloat3 = []( const JPH::Vec3 value )
        {
            return float3{ value.GetX(), value.GetY(), value.GetZ() };
        };
        const auto syncAll = [&assets, &setup, bodyCount]()
        {
            for ( U32 i = 0u; i < bodyCount; ++i )
            {
                assets[i]->syncPoseFromSceneNode( setup._tickUS );
            }
        };
        const auto tick = [&syncAll, &backend, &setup]()
        {
            syncAll();
            backend.frameStartedInternal( setup._tickUS );
            backend.frameEndedInternal( setup._tickUS );
        };

        if ( setup._ticksAfterReset == 0u )
        {
            for ( U32 i = 0u; i < bodyCount; ++i )
            {
                result._bodies[i]._referenceAfterRun = position( i );
            }
        }
        for ( U32 tickIndex = 1u; tickIndex <= setup._ticksBeforeReset; ++tickIndex )
        {
            tick();
            if ( tickIndex == setup._ticksAfterReset )
            {
                for ( U32 i = 0u; i < bodyCount; ++i )
                {
                    result._bodies[i]._referenceAfterRun = position( i );
                }
            }
        }
        for ( U32 i = 0u; i < bodyCount; ++i )
        {
            result._bodies[i]._positionAfterFall        = position( i );
            result._bodies[i]._linearVelocityAfterFall  = toFloat3( bodies.GetLinearVelocity( assets[i]->_bodyID ) );
            result._bodies[i]._angularVelocityAfterFall = toFloat3( bodies.GetAngularVelocity( assets[i]->_bodyID ) );
        }

        for ( U32 i = 0u; i < bodyCount; ++i )
        {
            assets[i]->_testNode._local = defaultLocals[i];
        }
        for ( U32 i = 0u; i < bodyCount; ++i )
        {
            TransformValues nodeWorld{};
            auto            nodeFound = assets[i]->pendingNodeWorld( nodeWorld );
            DIVIDE_UNUSED( nodeFound );
            result._bodies[i]._nodeWorld = nodeWorld._translation;
        }

        const U32 rebasedBefore    = backend._perfSyncRebased;
        const U32 teleportedBefore = backend._perfSyncTeleported;
        for ( U32 i = 0u; i < bodyCount; ++i )
        {
            assets[i]->resetSimulationState();
        }
        backend.resetSimulationState();
        for ( U32 i = 0u; i < bodyCount; ++i )
        {
            SimulationResetBody& body       = result._bodies[i];
            const JPH::BodyID    bodyID     = assets[i]->_bodyID;
            body._positionAfterReset        = position( i );
            body._linearVelocityAfterReset  = toFloat3( bodies.GetLinearVelocity( bodyID ) );
            body._angularVelocityAfterReset = toFloat3( bodies.GetAngularVelocity( bodyID ) );
            body._activeAfterReset          = bodies.IsActive( bodyID );
        }

        const U32 writeBackBefore = backend._perfWriteBackApplied;
        syncAll();
        result._writeBackDuringSync = backend._perfWriteBackApplied - writeBackBefore;
        for ( U32 i = 0u; i < bodyCount; ++i )
        {
            result._bodies[i]._positionAfterSync  = position( i );
            result._bodies[i]._nodeLocalAfterSync = assets[i]->_testNode._local._translation;
        }

        for ( U32 tickIndex = 1u; tickIndex <= setup._ticksAfterReset; ++tickIndex )
        {
            tick();
        }
        for ( U32 i = 0u; i < bodyCount; ++i )
        {
            result._bodies[i]._positionAfterRun = position( i );
        }

        result._syncRebased    = backend._perfSyncRebased - rebasedBefore;
        result._syncTeleported = backend._perfSyncTeleported - teleportedBefore;
        result._bodyCount      = bodyCount;
        result._valid          = true;
        return result;
    }
#endif

};
