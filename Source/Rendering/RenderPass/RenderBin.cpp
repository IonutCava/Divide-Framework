// Copyright (c) 2018-2026 DIVIDE-Studio

#include "Headers/RenderBin.h"

#include "Core/Headers/HighWaterCapacity.h"
#include "Core/Headers/ParallelSort.h"

#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "Geometry/Material/Headers/Material.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Utility/Headers/Localization.h"
#include "Core/Resources/Headers/ResourceCache.h"

namespace Divide
{

    void RenderBin::sort( TaskPool& pool, const RenderBinType type, const RenderingOrder renderOrder )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( renderOrder == RenderingOrder::NONE || renderOrder == RenderingOrder::COUNT )
        {
            if ( renderOrder == RenderingOrder::COUNT )
            {
                Console::errorfn( LOCALE_STR( "ERROR_INVALID_RENDER_BIN_SORT_ORDER" ), Names::renderBinType[to_base( type )] );
            }

            return;
        }
   
        const U32 binSize = _renderBinIndex.load();
        if (renderOrder == RenderingOrder::BY_STATE)
        {
            for (U32 i = 0u; i < binSize; ++i)
            {
                RenderBinItem& item = _renderBinStack[i];
                item._geometrySortKey = Attorney::RenderingCompRenderBin::getGeometrySortKey(item._renderable);
            }
        }

        const auto sortFunc = [renderOrder]( const RenderBinItem& a, const RenderBinItem& b ) {
            switch ( renderOrder )
            {
                case RenderingOrder::BACK_TO_FRONT: return a._distanceToCameraSq > b._distanceToCameraSq;
                case RenderingOrder::FRONT_TO_BACK: return a._distanceToCameraSq < b._distanceToCameraSq;
                case RenderingOrder::FRONT_TO_BACK_ALPHA_LAST:
                {
                    if ( a._hasTransparency == b._hasTransparency )
                    {
                        return a._distanceToCameraSq < b._distanceToCameraSq;
                    }

                    return b._hasTransparency;
                }
                case RenderingOrder::BY_STATE:
                {
                    // Sorting items is a 5 step process:
                    // 1: sort by shaders
                    // 2: if the shader is identical, sort by state hash
                    // 3: if shader is identical and state hash is identical, sort by albedo ID
                    // 4: sort matching states by geometry buffers to improve draw batching
                    // 5: finally, sort by distance to camera (front to back)

                    // Sort by shader in all states The sort key is the shader id (for now)
                    if ( a._shaderKey != b._shaderKey )
                    {
                        return a._shaderKey < b._shaderKey;
                    }
                    // If the shader values are the same, we use the state hash for sorting
                    // The _stateHash is a CRC value created based on the RenderState.
                    if ( a._stateHash != b._stateHash )
                    {
                        return a._stateHash < b._stateHash;
                    }
                    // If both the shader are the same and the state hashes match,
                    // we sort by the secondary key (usually the texture id)
                    if ( a._textureKey != b._textureKey )
                    {
                        return a._textureKey < b._textureKey;
                    }
                    if (a._geometrySortKey != b._geometrySortKey)
                    {
                        return RenderBinGeometrySortKeyLess(a._geometrySortKey, b._geometrySortKey);
                    }
                    // ... and then finally fallback to front to back
                    return a._distanceToCameraSq < b._distanceToCameraSq;
                }

                default: break;
            }
      
            return false;
        };

        if ( _sortScratch.size() < binSize )
        {
            _sortScratch.resize( HighWaterCapacity( _sortScratch.size(), binSize ) );
        }
        const ParallelSortDescriptor sortDescriptor
        {
            ._parallelThreshold = Config::RENDER_BIN_PARALLEL_SORT_THRESHOLD
        };
        ParallelStableSort( pool, _renderBinStack.data(), binSize, _sortScratch.data(), sortDescriptor, sortFunc );
    }

    void RenderBin::clear() noexcept
    {
        _renderBinIndex.store(0u);
    }

    const RenderBinItem& RenderBin::getItem( const U32 index ) const
    {
        DIVIDE_ASSERT( index < _renderBinIndex.load() );
        return _renderBinStack[index];
    }

    U32 RenderBin::getBinSize() const noexcept
    {
        return _renderBinIndex.load();
    }

    void RenderBin::reserveForAppend( const U32 maxItems )
    {
        const size_t needed = to_size( _renderBinIndex.load() ) + maxItems;
        if ( needed > _renderBinStack.size() )
        {
            _renderBinStack.resize( HighWaterCapacity( _renderBinStack.size(), needed ) );
        }
    }

    U32 RenderBin::getSortedNodes( SortedQueue& nodes ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        const U32 binSize = getBinSize();

        nodes.resize( binSize );
        for ( U32 i = 0u; i < binSize; ++i )
        {
            nodes[i] = _renderBinStack[i]._renderable;
        }

        return binSize;
    }

    void RenderBin::addNodeToBin( const SceneGraphNode* sgn, const RenderStagePass renderStagePass, const F32 minDistToCameraSq )
    {
        const U32 itemIndex = _renderBinIndex.fetch_add( 1u );
        DIVIDE_ASSERT( itemIndex < _renderBinStack.size(), "Render bin filled past its reserved capacity" );
        RenderBinItem& item = _renderBinStack[itemIndex];
        item._distanceToCameraSq = minDistToCameraSq;
        item._renderable = sgn->get<RenderingComponent>();

        // Sort by state hash depending on the current rendering stage
        // Save the render state hash value for sorting
        item._stateHash = Attorney::RenderingCompRenderBin::getStateHash( item._renderable, renderStagePass );

        const Handle<Material> nodeMaterial = item._renderable->getMaterialInstance();
        if ( nodeMaterial != INVALID_HANDLE<Material>)
        {
            Attorney::MaterialRenderBin::getSortKeys( Get(nodeMaterial), renderStagePass, item._shaderKey, item._textureKey, item._hasTransparency );
        }
    }

    void RenderBin::populateRenderQueue( const RenderStagePass stagePass, RenderQueuePackages& queueInOut ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        const U32 binSize = getBinSize();
        for ( U32 i = 0u; i < binSize; ++i )
        {
            RenderingComponent* rComp = _renderBinStack[i]._renderable;
            queueInOut.push_back( {
                rComp,
                &Attorney::RenderingCompRenderBin::getDrawPackage( rComp, stagePass )
            } );
        }
    }

    void RenderBin::postRender( const SceneRenderState& renderState, const RenderStagePass stagePass, GFX::CommandBuffer& bufferInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        const U32 binSize = getBinSize();
        for ( U32 i = 0u; i < binSize; ++i )
        {
            Attorney::RenderingCompRenderBin::postRender( _renderBinStack[i]._renderable,
                                                          renderState,
                                                          stagePass,
                                                          bufferInOut );
        }
    }

} // namespace Divide
