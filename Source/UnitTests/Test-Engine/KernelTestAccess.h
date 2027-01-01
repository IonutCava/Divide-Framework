// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_KERNEL_TEST_ACCESS_H_
#define DVD_TEST_KERNEL_TEST_ACCESS_H_

#include "AI/PathFinding/Headers/DivideRecast.h"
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

        static void ApplyPause( Kernel& kernelInOut )
        {
            kernelInOut.applyPause();
        }

        static void PresentStartupScene( Kernel& kernel )
        {
            kernel.onSplashScenePresented();
        }

        /// Scenes are saved only while the kernel uses the user's data
        static void EnableUserData( Kernel& kernelInOut ) noexcept
        {
            kernelInOut._userDataEnabled = true;
        }

        static void ReleaseUninitializedManagers( Kernel& kernel )
        {
            kernel._projectManager.reset();
            kernel._renderPassManager.reset();
        }
    };

    class ProjectManagerTestAccess
    {
    public:
        /// Replaces loading a project from its folder. Null destroys the last one; do that before the resource cache stops
        static void SetProject( ProjectManager& managerInOut, Project_uptr project )
        {
            managerInOut._activeProject = MOV( project );
        }

        /// Navigation meshes need it. ProjectManager::init() creates it, but starts more than a test needs
        static void CreateRecast( ProjectManager& managerInOut )
        {
            managerInOut._recast = std::make_unique<AI::Navigation::DivideRecast>();
        }

        /// Replaces switching to the scene, which would also load it
        static void SetActiveScene( ProjectManager& managerInOut, Scene& scene )
        {
            managerInOut._activeProject->_scenePool.activeScene( scene );
        }

        /// Opens the scene without starting its players, physics, music and GUI
        static void OpenScene( ProjectManager& managerInOut, Scene& scene )
        {
            SetActiveScene( managerInOut, scene );
            managerInOut._activeProject->startActiveScene( scene );
        }

        static void SetPlayerPass( ProjectManager& managerInOut, const PlayerIndex slot )
        {
            managerInOut._currentPlayerPass = slot;
        }

        static void RefreshPlayerPass( ProjectManager& managerInOut )
        {
            managerInOut.refreshPlayerPass();
        }

        [[nodiscard]] static bool SaveNode( ProjectManager& managerInOut, const SceneGraphNode& node )
        {
            return managerInOut.saveNode( &node );
        }

        [[nodiscard]] static NodeLoadResult LoadNode( ProjectManager& managerInOut, SceneGraphNode& nodeInOut )
        {
            return managerInOut.loadNode( &nodeInOut, false );
        }

        static void WaitForSave( ProjectManager& managerInOut )
        {
            managerInOut.waitForSaveTask();
        }

        /// Runs the end of a frame as far as saving goes
        static void SaveQueuedState( ProjectManager& managerInOut )
        {
            managerInOut.saveQueuedSceneState();
        }
    };
}

#endif //DVD_TEST_KERNEL_TEST_ACCESS_H_
