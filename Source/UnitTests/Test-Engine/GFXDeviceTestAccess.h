// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_GFX_DEVICE_TEST_ACCESS_H_
#define DVD_TEST_GFX_DEVICE_TEST_ACCESS_H_

#include "Platform/Video/Headers/GFXDevice.h"
#include "Geometry/Material/Headers/ShaderComputeQueue.h"

namespace Divide::Attorney
{
    class GFXDeviceTestAccess
    {
      public:
        static void InitializeShaderQueue( GFXDevice& device )
        {
            device._shaderComputeQueue = std::make_unique<ShaderComputeQueue>();
        }

        /// Create a None render API so CPU-side VertexBuffer / GPUBuffer construction works in unit tests.
        [[nodiscard]] static ErrorCode CreateNoneAPI( GFXDevice& device )
        {
            return device.createAPIInstance( RenderAPI::None );
        }

        /// Scenes ask for these shaders when they are created. Needs a running ResourceCache; release them before it stops
        static void CreateImShaders( GFXDevice& device, std::atomic_uint& loadTasksOut )
        {
            device._imShaders = std::make_unique<ImShaders>( loadTasksOut );
        }

        static void DestroyImShaders( GFXDevice& device )
        {
            device._imShaders.reset();
        }

        /// Drop a createAPIInstance-only None backend before terminate; full closeRenderingAPI assumes initRenderingAPI ran.
        static void DestroyNoneAPIIfUninitialized( GFXDevice& device )
        {
            if ( device._api != nullptr && device._uniformUploadArena == nullptr )
            {
                device._api.reset();
            }
        }
    };
}

#endif //DVD_TEST_GFX_DEVICE_TEST_ACCESS_H_
