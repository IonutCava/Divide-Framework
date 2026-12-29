// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_LIGHT_POOL_TEST_ACCESS_H_
#define DVD_TEST_LIGHT_POOL_TEST_ACCESS_H_

#include "Rendering/Lighting/Headers/LightPool.h"

namespace Divide::Attorney
{
    class LightPoolTestAccess
    {
      public:
        using PointShadowProperties = LightPool::PointShadowProperties;
        using SpotShadowProperties  = LightPool::SpotShadowProperties;
        using ShadowProperties      = LightPool::ShadowProperties;
        using ViewLightDataList     = LightPool::ViewLightDataList;

        static auto& AcquireViewLightData( ViewLightDataList& views, size_t& usedCount )
        {
            return LightPool::AcquireViewLightData( views, usedCount );
        }

        static U32 LightBufferCapacity( const size_t count )
        {
            return LightPool::LightBufferCapacity( count );
        }

        [[nodiscard]] static size_t PendingShadowChanges( const LightPool& pool )
        {
            return pool._movedSceneVolumes.size();
        }
    };
}

#endif //DVD_TEST_LIGHT_POOL_TEST_ACCESS_H_
