// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_KERNEL_TEST_ACCESS_H_
#define DVD_TEST_KERNEL_TEST_ACCESS_H_

#include "Core/Headers/Kernel.h"
#include "Managers/Headers/ProjectManager.h"
#include "Managers/Headers/RenderPassManager.h"

namespace Divide::Attorney
{
    class KernelTestAccess
    {
    public:
        static void AdvanceSplashClock( Kernel& kernelInOut, const bool scenePresented )
        {
            kernelInOut._splashPresenting     = true;
            kernelInOut._splashScenePresented = scenePresented;
            kernelInOut.updateLoopTiming();
        }

        static void PresentStartupScene( Kernel& kernel )
        {
            kernel.onSplashScenePresented();
        }

        static void ReleaseUninitializedManagers( Kernel& kernel )
        {
            kernel._projectManager.reset();
            kernel._renderPassManager.reset();
        }
    };
}

#endif //DVD_TEST_KERNEL_TEST_ACCESS_H_
