// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/glDriverProfile.h"

#include "Core/Headers/Configuration.h"

#if defined( DVD_HAS_NVAPI )
#include <cwctype>
DISABLE_MSVC_WARNING_PUSH( 4865 ) // the underlying type of an enum changes with /Zc:enumTypes
#include <nvapi.h>
#include <NvApiDriverSettings.h>
DISABLE_MSVC_WARNING_POP()
#endif

namespace Divide::GLUtil
{
#if defined( DVD_HAS_NVAPI )
    namespace
    {
        constexpr std::wstring_view PROFILE_NAME_PREFIX = L"Divide Framework: ";

        /// The driver's settings store. Every call that fails is remembered as the reason to give up.
        class NvidiaSettings final
        {
        public:
            NvidiaSettings() = default;
            ~NvidiaSettings();

            NvidiaSettings( const NvidiaSettings& )            = delete;
            NvidiaSettings& operator=( const NvidiaSettings& ) = delete;

            /// False without a failure if there is no NVIDIA driver
            [[nodiscard]] bool open();
            /// Reads the stored settings again and finds the profile of this executable
            [[nodiscard]] bool readProfile( DriverProfile& profileOut );
            [[nodiscard]] bool apply( DriverProfileAction action );

            [[nodiscard]] bool   hasFailed() const noexcept { return _failedStep != nullptr; }
            [[nodiscard]] string failure() const;

        private:
            [[nodiscard]] bool succeeded( const char* step, NvAPI_Status status ) noexcept;
            void closeSession() noexcept;

        private:
            const char*         _failedStep    = nullptr;
            NvAPI_Status        _status        = NVAPI_OK;
            bool                _isInitialised = false;
            NvDRSSessionHandle  _session       = nullptr;
            NvDRSProfileHandle  _profile       = nullptr;
            bool                _isOnlySetting = false;
            NvAPI_UnicodeString _executable    = {};
            NvAPI_UnicodeString _profileName   = {};
        };

        void Append( NvAPI_UnicodeString& target, size_t& lengthInOut, const std::wstring_view text ) noexcept
        {
            for ( const wchar_t character : text )
            {
                target[lengthInOut++] = static_cast<NvU16>( character == L'\\' ? L'/' : character );
            }
        }

        [[nodiscard]] bool StartsWith( const NvAPI_UnicodeString& text, const std::wstring_view prefix ) noexcept
        {
            return std::ranges::equal( prefix, std::span( text ).first( prefix.size() ), {}, []( const wchar_t character ) { return static_cast<NvU16>( character ); } );
        }

        /// Ignores case and the direction of slashes
        [[nodiscard]] bool IsSamePath( const NvAPI_UnicodeString& lhs, const NvAPI_UnicodeString& rhs ) noexcept
        {
            constexpr auto normalised = []( const NvU16 character )
            {
                return character == L'\\' ? static_cast<wint_t>( L'/' ) : std::towlower( character );
            };
            return std::ranges::equal( lhs, rhs, {}, normalised, normalised );
        }

        NvidiaSettings::~NvidiaSettings()
        {
            closeSession();
            if ( _isInitialised )
            {
                NvAPI_Unload();
            }
        }

        void NvidiaSettings::closeSession() noexcept
        {
            if ( _session != nullptr )
            {
                NvAPI_DRS_DestroySession( _session );
            }
            _session = nullptr;
            _profile = nullptr;
        }

        bool NvidiaSettings::succeeded( const char* step, const NvAPI_Status status ) noexcept
        {
            if ( status != NVAPI_OK )
            {
                _failedStep = step;
                _status     = status;
            }
            return status == NVAPI_OK;
        }

        string NvidiaSettings::failure() const
        {
            NvAPI_ShortString message = {};
            NvAPI_GetErrorMessage( _status, message );
            return Util::StringFormat( "{}: {}", _failedStep, message );
        }

        bool NvidiaSettings::open()
        {
            const NvAPI_Status status = NvAPI_Initialize();
            if ( status == NVAPI_LIBRARY_NOT_FOUND || status == NVAPI_NVIDIA_DEVICE_NOT_FOUND )
            {
                return false;
            }
            _isInitialised = succeeded( "NvAPI_Initialize", status );
            if ( !_isInitialised )
            {
                return false;
            }

            std::array<wchar_t, NVAPI_UNICODE_STRING_MAX - PROFILE_NAME_PREFIX.size()> path = {};
            const DWORD length = GetModuleFileNameW( nullptr, path.data(), to_U32( path.size() ) );
            if ( length == 0u || length == path.size() )
            {
                return succeeded( "GetModuleFileNameW", NVAPI_ERROR );
            }

            // The arrays are zero initialised, so both strings stay terminated
            const std::wstring_view executable{ path.data(), length };
            size_t executableLength = 0u;
            size_t nameLength       = 0u;
            Append( _executable,  executableLength, executable );
            Append( _profileName, nameLength,       PROFILE_NAME_PREFIX );
            Append( _profileName, nameLength,       executable );
            return true;
        }

        bool NvidiaSettings::readProfile( DriverProfile& profileOut )
        {
            profileOut = {};
            closeSession();
            if ( !succeeded( "NvAPI_DRS_CreateSession", NvAPI_DRS_CreateSession( &_session ) ) ||
                 !succeeded( "NvAPI_DRS_LoadSettings", NvAPI_DRS_LoadSettings( _session ) ) )
            {
                return false;
            }

            const auto application = std::make_unique<NVDRS_APPLICATION>();
            application->version   = NVDRS_APPLICATION_VER;
            NvAPI_Status status = NvAPI_DRS_FindApplicationByName( _session, _executable, &_profile, application.get() );
            if ( status == NVAPI_EXECUTABLE_NOT_FOUND )
            {
                return true;
            }

            const auto info = std::make_unique<NVDRS_PROFILE>();
            info->version   = NVDRS_PROFILE_VER;
            if ( !succeeded( "NvAPI_DRS_FindApplicationByName", status ) ||
                 !succeeded( "NvAPI_DRS_GetProfileInfo", NvAPI_DRS_GetProfileInfo( _session, _profile, info.get() ) ) )
            {
                return false;
            }

            _isOnlySetting = info->numOfSettings == 1u;
            profileOut._exists              = true;
            profileOut._isCreatedByEngine   = StartsWith( info->profileName, PROFILE_NAME_PREFIX );
            // The driver also finds profiles that name only the file, and those apply to every program with that name
            const bool isForThisPath        = profileOut._isCreatedByEngine || IsSamePath( application->appName, _executable );
            profileOut._coversOtherPrograms = info->isPredefined != 0u || info->numOfApps > 1u || !isForThisPath;

            const auto setting = std::make_unique<NVDRS_SETTING>();
            setting->version   = NVDRS_SETTING_VER;
            status = NvAPI_DRS_GetSetting( _session, _profile, OGL_THREAD_CONTROL_ID, setting.get() );
            if ( status == NVAPI_SETTING_NOT_FOUND )
            {
                return true;
            }
            if ( !succeeded( "NvAPI_DRS_GetSetting", status ) )
            {
                return false;
            }
            if ( setting->settingLocation == NVDRS_CURRENT_PROFILE_LOCATION )
            {
                profileOut._threadedOptimization = setting->u32CurrentValue == OGL_THREAD_CONTROL_DISABLE ? ThreadedOptimization::OFF
                                                                                                          : ThreadedOptimization::OTHER;
            }
            return true;
        }

        bool NvidiaSettings::apply( const DriverProfileAction action )
        {
            if ( action == DriverProfileAction::REMOVE_SETTING )
            {
                const NvAPI_Status status = _isOnlySetting ? NvAPI_DRS_DeleteProfile( _session, _profile )
                                                           : NvAPI_DRS_DeleteProfileSetting( _session, _profile, OGL_THREAD_CONTROL_ID );
                return succeeded( "NvAPI_DRS_DeleteProfile", status ) &&
                       succeeded( "NvAPI_DRS_SaveSettings", NvAPI_DRS_SaveSettings( _session ) );
            }

            if ( action == DriverProfileAction::CREATE_PROFILE )
            {
                const auto info = std::make_unique<NVDRS_PROFILE>();
                info->version   = NVDRS_PROFILE_VER;
                std::ranges::copy( _profileName, info->profileName );

                // The driver ignores the profile if the launcher or folder fields are filled in wrongly, so they stay empty
                const auto application = std::make_unique<NVDRS_APPLICATION>();
                application->version   = NVDRS_APPLICATION_VER;
                std::ranges::copy( _executable, application->appName );

                if ( !succeeded( "NvAPI_DRS_CreateProfile", NvAPI_DRS_CreateProfile( _session, info.get(), &_profile ) ) ||
                     !succeeded( "NvAPI_DRS_CreateApplication", NvAPI_DRS_CreateApplication( _session, _profile, application.get() ) ) )
                {
                    return false;
                }
            }

            const auto setting       = std::make_unique<NVDRS_SETTING>();
            setting->version         = NVDRS_SETTING_VER;
            setting->settingId       = OGL_THREAD_CONTROL_ID;
            setting->settingType     = NVDRS_DWORD_TYPE;
            setting->u32CurrentValue = OGL_THREAD_CONTROL_DISABLE;
            return succeeded( "NvAPI_DRS_SetSetting", NvAPI_DRS_SetSetting( _session, _profile, setting.get() ) ) &&
                   succeeded( "NvAPI_DRS_SaveSettings", NvAPI_DRS_SaveSettings( _session ) );
        }
    }

    void PrepareDriver( const Configuration& config )
    {
        const bool useWorkaround = config.runtime.useNvidiaThreadingWorkaround;

        NvidiaSettings settings{};
        DriverProfile  profile{};
        if ( !settings.open() || !settings.readProfile( profile ) )
        {
            if ( settings.hasFailed() )
            {
                Console::warnfn( "OpenGL: cannot read NVIDIA's threaded optimization setting ({}). Leaving it as it is.", settings.failure() );
            }
            return;
        }

        const DriverProfileAction action = SelectDriverProfileAction( profile, useWorkaround );
        if ( action != DriverProfileAction::NONE )
        {
            if ( !settings.apply( action ) || !settings.readProfile( profile ) )
            {
                Console::warnfn( "OpenGL: changing NVIDIA's threaded optimization setting failed ({}).", settings.failure() );
                return;
            }
            const ThreadedOptimization expected = action == DriverProfileAction::REMOVE_SETTING ? ThreadedOptimization::UNSET : ThreadedOptimization::OFF;
            if ( profile._threadedOptimization != expected )
            {
                Console::warnfn( "OpenGL: the NVIDIA driver did not keep the changed threaded optimization setting." );
                return;
            }
        }

        const char* result = profile._coversOtherPrograms ? "left alone, because the driver profile covers other programs too" : "not set for this program";
        switch ( profile._threadedOptimization )
        {
            case ThreadedOptimization::OFF:   result = "off for this program"; break;
            case ThreadedOptimization::OTHER: result = "kept as chosen for this program in the driver settings"; break;
            case ThreadedOptimization::UNSET:
            default: break;
        }
        Console::printfn( "OpenGL: NVIDIA threaded optimization is {} (workaround enabled: {}, driver settings changed: {}).", result, useWorkaround, action != DriverProfileAction::NONE );
    }
#else
    void PrepareDriver( [[maybe_unused]] const Configuration& config )
    {
    }
#endif
}
