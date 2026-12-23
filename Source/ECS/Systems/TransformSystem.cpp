// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TransformSystem.h"
#include "Headers/TransformHierarchy.h"

#include "ECS/Components/Headers/BoundsComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Core/Headers/PlatformContext.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Utility/Headers/XMLParser.h"

namespace Divide {
    namespace
    {
        constexpr U32 g_parallelPartitionSize = 256;
    }

    TransformSystem::TransformSystem(ECS::ECSEngine& parentEngine, PlatformContext& context)
        : PlatformContextComponent(context)
        , ECSSystem(parentEngine)
    {
    }

    void TransformSystem::Update(const F32 dt)
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        static vector<TransformComponent*> dirtyComponents;

        Parent::Update(dt);

        dirtyComponents.reserve(_componentCache.size());

        for (TransformComponent* comp : _componentCache)
        {
            AdvanceWorldTransformHistory(comp->_world);

            const U32 previousMask = comp->_transformUpdatedMask.exchange(to_U32(TransformType::NONE));
            if (previousMask != to_U32(TransformType::NONE))
            {
                comp->_local._computed = comp->_world._computed = false;
                dirtyComponents.emplace_back(comp);
                comp->_broadcastMask = previousMask;
            }
        }

        Parallel_For( _context.taskPool( TaskPoolType::HIGH_PRIORITY ),
                      ParallelForDescriptor
                      {
                          ._iterCount = to_U32(dirtyComponents.size()),
                          ._partitionSize = g_parallelPartitionSize
                      },
                      [](const U32 start, const U32 end)
                      {
                          for (U32 i = start; i < end; ++i)
                          {
                              TransformComponent* comp = dirtyComponents[i];
                              comp->_local._previousValues = comp->_local._values;

                              {
                                  LockGuard<SharedMutex> w_lock(comp->_lock);
                                  comp->_local._values = comp->_transformInterface;
                              }

                              comp->_local._matrix = mat4<F32>
                              {
                                  comp->_local._values._translation,
                                  comp->_local._values._scale,
                                  comp->_local._values._orientation.getConjugate()
                              };

                              comp->_local._computed = true;
                          }
                      });

        dirtyComponents.clear();
    }

    void TransformSystem::resolveWorldTransforms(const std::span<SceneGraphNode* const> nodes)
    {
        if (nodes.empty())
        {
            return;
        }

        if (++_worldUpdateEpoch == 0u)
        {
            for (TransformComponent* comp : _componentCache)
            {
                comp->_worldResolutionEpoch = 0u;
            }
            ++_worldUpdateEpoch;
        }

        for (SceneGraphNode* node : nodes)
        {
            if (TransformComponent* transform = node != nullptr ? node->get<TransformComponent>() : nullptr)
            {
                computeWorldMatrix(transform);
            }
        }
    }

    void TransformSystem::PostUpdate(const F32 dt)
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Parent::PostUpdate(dt);

        if (++_worldUpdateEpoch == 0u)
        {
            for (TransformComponent* comp : _componentCache)
            {
                comp->_worldResolutionEpoch = 0u;
            }
            ++_worldUpdateEpoch;
        }

        for (TransformComponent* comp : _componentCache)
        {
            computeWorldMatrix(comp);
        }

        for (TransformComponent* comp : _componentCache)
        {
            if ( comp->_broadcastMask != 0u )
            {
                if ( BoundsComponent* bounds = comp->parentSGN()->get<BoundsComponent>() )
                {
                    bounds->flagBoundingBoxDirty( comp->_broadcastMask, true );
                }

                comp->parentSGN()->SendEvent(
                    ECS::CustomEvent
                    {
                          ._type = ECS::CustomEvent::Type::TransformUpdated,
                          ._sourceCmp = comp,
                          ._flag = comp->_broadcastMask
                    }
                );


                comp->_broadcastMask = 0u;
            }
        }
    }

    void TransformSystem::computeWorldMatrix(TransformComponent* comp) const
    {
        const auto getParent = [](const TransformComponent& transform) -> TransformComponent*
        {
            const SceneGraphNode* parent = transform._parentSGN->parent();
            return parent != nullptr ? parent->get<TransformComponent>() : nullptr;
        };
        const auto getEntry = [](TransformComponent& transform) -> TransformHierarchyEntry
        {
            return
            {
                transform._local,
                transform._world,
                transform._broadcastMask,
                transform._worldResolutionEpoch,
                transform.rotationMode() == TransformComponent::RotationMode::LOCAL
            };
        };
        ResolveWorldTransform(*comp, _worldUpdateEpoch, getParent, getEntry);
    }

    bool TransformSystem::saveCache(const SceneGraphNode* sgn, ByteBuffer& outputBuffer)
    {
        if (Parent::saveCache(sgn, outputBuffer))
        {
            const TransformComponent* tComp = sgn->GetComponent<TransformComponent>();
            if (tComp != nullptr && !tComp->saveCache(outputBuffer))
            {
                return false;
            }

            return true;
        }

        return false;
    }

    bool TransformSystem::loadCache(SceneGraphNode* sgn, ByteBuffer& inputBuffer)
    {
        if (Parent::loadCache(sgn, inputBuffer))
        {
            TransformComponent* tComp = sgn->GetComponent<TransformComponent>();
            if (tComp != nullptr && !tComp->loadCache(inputBuffer))
            {
                return false;
            }

            return true;
        }

        return false;
    }

    void TransformSystem::onSceneFileWriteEnd(const std::span<const XML::WrittenNode> writtenNodes)
    {
        refreshComponentCache();

        const auto findWritten = [writtenNodes](const TransformComponent* comp) -> const XML::WrittenNode*
        {
            const I64 guid = comp->parentSGN()->getGUID();
            const auto it = std::ranges::lower_bound(writtenNodes, guid, {}, &XML::WrittenNode::_guid);
            return it != writtenNodes.end() && it->_guid == guid ? &*it : nullptr;
        };

        // By the GUID of the node whose values are in a file that several nodes share
        hashMap<I64, U64> sharedFileIDs;
        for (const XML::WrittenNode& node : writtenNodes)
        {
            if (node._fileOwnerGUID != node._guid)
            {
                sharedFileIDs[node._fileOwnerGUID] = 0u;
            }
        }
        if (!sharedFileIDs.empty())
        {
            for (const TransformComponent* comp : _componentCache)
            {
                if (const auto it = sharedFileIDs.find(comp->parentSGN()->getGUID()); it != sharedFileIDs.end())
                {
                    it->second = comp->_edit.pendingFileID();
                }
            }
        }

        for (TransformComponent* comp : _componentCache)
        {
            U64 fileID = 0u;
            if (const XML::WrittenNode* node = findWritten(comp))
            {
                fileID = node->_fileOwnerGUID == node->_guid ? comp->_edit.pendingFileID() : sharedFileIDs[node->_fileOwnerGUID];
            }
            comp->_edit.onFileWriteEnd(fileID);
        }
    }
} //namespace Divide
