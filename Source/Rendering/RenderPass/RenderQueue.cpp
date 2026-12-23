// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/RenderQueue.h"

#include "Core/Headers/HighWaterCapacity.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Shapes/Headers/Object3D.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Utility/Headers/Localization.h"
#include "Core/Resources/Headers/ResourceCache.h"

namespace Divide
{
    RenderQueue::RenderQueue( Kernel& parent, const RenderStage stage )
        : KernelComponent( parent ),
          _stage( stage )
    {
    }

    RenderingOrder RenderQueue::GetSortOrder( const RenderStagePass stagePass, const RenderBinType rbType )
    {
        RenderingOrder sortOrder = RenderingOrder::COUNT;
        switch ( rbType )
        {
            case RenderBinType::OPAQUE:
            {
                // Models with different shaders alternate when sorted by distance alone, so hardly any of their draws can merge.
                // Depth passes draw items with transparency last because their shaders may discard fragments, which weakens early-Z.
                sortOrder = IsDepthPass( stagePass ) ? RenderingOrder::BY_STATE_ALPHA_LAST
                                                     : RenderingOrder::BY_STATE;
            } break;
            case RenderBinType::SKY:
            {
                sortOrder = RenderingOrder::NONE;
            } break;
            case RenderBinType::IMPOSTOR:
            case RenderBinType::WATER:
            case RenderBinType::TERRAIN:
            case RenderBinType::TERRAIN_AUX:
            {
                sortOrder = RenderingOrder::FRONT_TO_BACK;
            } break;
            case RenderBinType::ALPHA_TESTED:
            {
                // Only materials with an alpha-tested depth pass have rejected hidden fragments by now. Grouping by state keeps
                // draws batched, and the others still draw near items first within each group.
                // That depth pass itself draws near items first, so that they hide as much as possible of what follows.
                sortOrder = HasAlphaTestedDepthPass( stagePass._stage ) && stagePass._passType == RenderPassType::PRE_PASS
                                ? RenderingOrder::FRONT_TO_BACK
                                : RenderingOrder::BY_STATE;
            } break;
            case RenderBinType::TRANSLUCENT:
            {
                // We are using weighted blended OIT. State is fine (and faster)
                // Use an override one level up from this if we need a regular forward-style pass
                sortOrder = RenderingOrder::BY_STATE;
            } break;
            default:
            case RenderBinType::COUNT:
            {
                Console::errorfn( LOCALE_STR( "ERROR_INVALID_RENDER_BIN_CREATION" ) );
            } break;
        };

        return sortOrder;
    }

    RenderBinType RenderQueue::getBinForNode( const SceneGraphNode* node, const Handle<Material> matInstance )
    {
        switch ( node->getNode().type() )
        {
            case SceneNodeType::TYPE_VEGETATION:
            {
                const bool alphaTested = matInstance != INVALID_HANDLE<Material> && Get( matInstance )->isAlphaTested();
                return alphaTested ? RenderBinType::ALPHA_TESTED : RenderBinType::TRANSLUCENT;
            }
            case SceneNodeType::TYPE_PARTICLE_EMITTER: return RenderBinType::TRANSLUCENT;
            case SceneNodeType::TYPE_SKY:              return RenderBinType::SKY;
            case SceneNodeType::TYPE_WATER:            return RenderBinType::WATER;
            case SceneNodeType::TYPE_INFINITEPLANE:    return RenderBinType::TERRAIN_AUX;
            case SceneNodeType::TYPE_TERRAIN:          return RenderBinType::TERRAIN;
            case SceneNodeType::TYPE_TRANSFORM:
            {
                constexpr U32 compareMask = to_U32( ComponentType::SPOT_LIGHT ) |
                                            to_U32( ComponentType::POINT_LIGHT ) |
                                            to_U32( ComponentType::DIRECTIONAL_LIGHT ) |
                                            to_U32( ComponentType::ENVIRONMENT_PROBE );
                if ( node->componentMask() & compareMask )
                {
                    return RenderBinType::IMPOSTOR;
                }
            } break;
            default:
            {
                if ( Is3DObject( node->getNode().type() ) )
                {
                    // Check if the object has a material with transparency/translucency
                    const Material* material = matInstance != INVALID_HANDLE<Material> ? Get( matInstance ) : nullptr;
                    if ( material != nullptr && material->hasTransparency() )
                    {
                        // Add it to the appropriate bin if so ...
                        return material->isAlphaTested() ? RenderBinType::ALPHA_TESTED : RenderBinType::TRANSLUCENT;
                    }

                    //... else add it to the general geometry bin
                    return RenderBinType::OPAQUE;
                }
            } break;
            case SceneNodeType::COUNT:
                DIVIDE_UNEXPECTED_CALL();
        }

        return RenderBinType::COUNT;
    }

    void RenderQueue::addNodeToQueue( const SceneGraphNode* sgn,
                                      const RenderStagePass stagePass,
                                      const F32 minDistToCameraSq,
                                      const RenderBinType targetBinType,
                                      const RenderBinType nodeBinType )
    {
        RenderBinType rbType = nodeBinType;
        if ( rbType == RenderBinType::COUNT )
        {
            const RenderingComponent* const renderingCmp = sgn->get<RenderingComponent>();
            // We need a rendering component to render the node
            DIVIDE_ASSERT( renderingCmp != nullptr );
            rbType = getBinForNode( sgn, renderingCmp->getMaterialInstance() );
        }

        DIVIDE_ASSERT( rbType != RenderBinType::COUNT );
        if ( targetBinType == RenderBinType::COUNT || rbType == targetBinType )
        {
            getBin( rbType ).addNodeToBin( sgn, stagePass, minDistToCameraSq );
        }
    }

    void RenderQueue::reserveForAppend( const U32 maxItems, const U16 binMask )
    {
        for ( U8 i = 0u; i < to_base( RenderBinType::COUNT ); ++i )
        {
            if ( (binMask & PopulateQueueParams::BinBit( static_cast<RenderBinType>(i) )) != 0u )
            {
                _renderBins[i].reserveForAppend( maxItems );
            }
        }
    }

    void RenderQueue::populateRenderQueues( const PopulateQueueParams& params, RenderQueuePackages& queueInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        size_t packageCount = queueInOut.size();
        for ( U8 i = 0u; i < to_base( RenderBinType::COUNT ); ++i )
        {
            if ( params.includes( static_cast<RenderBinType>(i) ) )
            {
                packageCount += _renderBins[i].getBinSize();
            }
        }
        if ( packageCount > queueInOut.capacity() )
        {
            queueInOut.reserve( HighWaterCapacity( queueInOut.capacity(), packageCount ) );
        }

        for ( U8 i = 0u; i < to_base( RenderBinType::COUNT ); ++i )
        {
            if ( params.includes( static_cast<RenderBinType>( i ) ) )
            {
                _renderBins[i].populateRenderQueue( params._stagePass, queueInOut );
            }
        }
    }

    void RenderQueue::postRender( const SceneRenderState& renderState, const PopulateQueueParams& params, GFX::CommandBuffer& bufferInOut )
    {
        for ( U8 i = 0u; i < to_base( RenderBinType::COUNT ); ++i )
        {
            if ( params.includes( static_cast<RenderBinType>( i ) ) )
            {
                _renderBins[i].postRender( renderState, params._stagePass, bufferInOut );
            }
        }
    }

    void RenderQueue::sort( const RenderStagePass stagePass, const RenderBinType targetBinType, const RenderingOrder renderOrder )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        // How many elements should a render bin contain before we decide that sorting should happen on a separate thread
        constexpr U32 k_threadBias = 64u;

        TaskPool& pool = parent().platformContext().taskPool( TaskPoolType::RENDERER );
        if ( targetBinType != RenderBinType::COUNT )
        {
            const RenderingOrder sortOrder = renderOrder == RenderingOrder::COUNT ? GetSortOrder( stagePass, targetBinType ) : renderOrder;
            _renderBins[to_base( targetBinType )].sort( pool, targetBinType, sortOrder );
        }
        else
        {
            TaskGroup sortTasks( pool );
            for (U8 i = 0u; i < to_base( RenderBinType::COUNT ); ++i)
            {
                RenderBin& renderBin = _renderBins[i];
                const RenderBinType rbType = static_cast<RenderBinType>(i);

                if ( renderBin.getBinSize() > k_threadBias )
                {
                    const RenderingOrder sortOrder = renderOrder == RenderingOrder::COUNT ? GetSortOrder( stagePass, rbType ) : renderOrder;
                    sortTasks.enqueue( [&pool, &renderBin, rbType, sortOrder]( const Task& )
                    {
                        renderBin.sort( pool, rbType, sortOrder );
                    } );
                }
            }

            for ( U8 i = 0u; i < to_base( RenderBinType::COUNT ); ++i )
            {
                RenderBin& renderBin = _renderBins[i];
                if ( renderBin.getBinSize() <= k_threadBias )
                {
                    const RenderBinType rbType = static_cast<RenderBinType>(i);
                    const RenderingOrder sortOrder = renderOrder == RenderingOrder::COUNT ? GetSortOrder( stagePass, rbType ) : renderOrder;
                    renderBin.sort( pool, rbType, sortOrder );
                }
            }

            sortTasks.wait();
        }
    }

    void RenderQueue::clear( const RenderBinType targetBinType ) noexcept
    {
        if ( targetBinType == RenderBinType::COUNT )
        {
            for ( RenderBin& renderBin : _renderBins )
            {
                renderBin.clear();
            }
        }
        else
        {
            for ( U8 i = 0u; i < to_base( RenderBinType::COUNT ); ++i )
            {
                if ( i == to_base( targetBinType ) )
                {
                    _renderBins[i].clear();
                }
            }
        }
    }

    size_t RenderQueue::getSortedQueues( const vector<RenderBinType>& binTypes, RenderBin::SortedQueues& queuesOut ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        size_t countOut = 0u;

        if ( binTypes.empty() )
        {
            for ( U8 i = 0u; i < to_base( RenderBinType::COUNT ); ++i )
            {
                countOut += _renderBins[i].getSortedNodes( queuesOut[i] );
            }
        }
        else
        {
            for ( const RenderBinType type : binTypes )
            {
                countOut += getBin( type ).getSortedNodes( queuesOut[to_base( type )] );
            }
        }
        return countOut;
    }

} //namespace Divide
