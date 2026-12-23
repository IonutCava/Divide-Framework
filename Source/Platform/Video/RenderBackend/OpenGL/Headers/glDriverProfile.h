// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_PLATFORM_VIDEO_OPENGL_DRIVER_PROFILE_H_
#define DVD_PLATFORM_VIDEO_OPENGL_DRIVER_PROFILE_H_

namespace Divide
{
    struct Configuration;
}

namespace Divide::GLUtil
{
    /// What a driver profile itself stores for NVIDIA's "Threaded optimization". Inherited values count as unset.
    enum class ThreadedOptimization : U8
    {
        UNSET = 0u,
        OFF   = 1u,
        OTHER = 2u ///< A person chose on or automatic
    };

    /// The driver profile that applies to this executable
    struct DriverProfile
    {
        bool                 _exists               = false;
        bool                 _isCreatedByEngine    = false;
        bool                 _coversOtherPrograms  = false;
        ThreadedOptimization _threadedOptimization = ThreadedOptimization::UNSET;
    };

    enum class DriverProfileAction : U8
    {
        NONE           = 0u,
        CREATE_PROFILE = 1u,
        ADD_SETTING    = 2u,
        REMOVE_SETTING = 3u
    };

    /// Never replaces a stored choice and never changes a profile that other programs share. With the workaround off, only
    /// undoes what the engine wrote into its own profile.
    [[nodiscard]] constexpr DriverProfileAction SelectDriverProfileAction( const DriverProfile& profile, const bool useWorkaround ) noexcept
    {
        if ( !useWorkaround )
        {
            const bool isOwnSetting = profile._exists && profile._isCreatedByEngine && !profile._coversOtherPrograms &&
                                      profile._threadedOptimization == ThreadedOptimization::OFF;
            return isOwnSetting ? DriverProfileAction::REMOVE_SETTING : DriverProfileAction::NONE;
        }
        if ( !profile._exists )
        {
            return DriverProfileAction::CREATE_PROFILE;
        }
        if ( profile._threadedOptimization != ThreadedOptimization::UNSET || profile._coversOtherPrograms )
        {
            return DriverProfileAction::NONE;
        }
        return DriverProfileAction::ADD_SETTING;
    }

    /// Changes driver settings that OpenGL reads at load. Call before the first OpenGL window. A failure is logged and changes nothing
    /// else. Does nothing without an NVIDIA driver on Windows. See Docs/Decisions/0069-nvidia-threaded-optimization.md
    void PrepareDriver( const Configuration& config );
}

#endif // DVD_PLATFORM_VIDEO_OPENGL_DRIVER_PROFILE_H_
