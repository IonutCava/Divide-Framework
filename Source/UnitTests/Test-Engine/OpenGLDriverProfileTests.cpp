// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Platform/Video/RenderBackend/OpenGL/Headers/glDriverProfile.h"

// These cases cover the policy only. Nothing here may call PrepareDriver: it changes the settings of the installed driver.
namespace Divide
{
    using GLUtil::DriverProfile;
    using GLUtil::DriverProfileAction;
    using GLUtil::SelectDriverProfileAction;
    using GLUtil::ThreadedOptimization;

    namespace
    {
        /// Every state that an existing profile can be in
        [[nodiscard]] vector<DriverProfile> ExistingProfiles()
        {
            vector<DriverProfile> profiles{};
            for ( const bool isCreatedByEngine : { false, true } )
            {
                for ( const bool coversOtherPrograms : { false, true } )
                {
                    for ( const ThreadedOptimization value : { ThreadedOptimization::UNSET, ThreadedOptimization::OFF, ThreadedOptimization::OTHER } )
                    {
                        profiles.push_back( { true, isCreatedByEngine, coversOtherPrograms, value } );
                    }
                }
            }
            return profiles;
        }

        /// What the driver stores after the action
        [[nodiscard]] DriverProfile Applied( DriverProfile profile, const DriverProfileAction action )
        {
            switch ( action )
            {
                case DriverProfileAction::CREATE_PROFILE: profile = { true, true, false, ThreadedOptimization::OFF }; break;
                case DriverProfileAction::ADD_SETTING:    profile._threadedOptimization = ThreadedOptimization::OFF; break;
                case DriverProfileAction::REMOVE_SETTING: profile._threadedOptimization = ThreadedOptimization::UNSET; break;
                case DriverProfileAction::NONE:
                default:                                  break;
            }
            return profile;
        }
    }

    TEST_CASE( "The driver profile workaround turns threaded optimization off where nobody chose", "[opengl][driver-profile]" )
    {
        CHECK( SelectDriverProfileAction( {}, true ) == DriverProfileAction::CREATE_PROFILE );

        for ( const bool isCreatedByEngine : { false, true } )
        {
            const DriverProfile profile{ true, isCreatedByEngine, false, ThreadedOptimization::UNSET };
            CHECK( SelectDriverProfileAction( profile, true ) == DriverProfileAction::ADD_SETTING );
        }
    }

    TEST_CASE( "The driver profile workaround keeps a value that a person chose", "[opengl][driver-profile]" )
    {
        for ( const DriverProfile& profile : ExistingProfiles() )
        {
            const bool isPersonsChoice = profile._threadedOptimization == ThreadedOptimization::OTHER ||
                                         ( profile._threadedOptimization == ThreadedOptimization::OFF && !profile._isCreatedByEngine );
            if ( isPersonsChoice )
            {
                CHECK( SelectDriverProfileAction( profile, true ) == DriverProfileAction::NONE );
                CHECK( SelectDriverProfileAction( profile, false ) == DriverProfileAction::NONE );
            }
        }
    }

    TEST_CASE( "The driver profile workaround never changes a profile that covers other programs", "[opengl][driver-profile]" )
    {
        for ( const DriverProfile& profile : ExistingProfiles() )
        {
            if ( profile._coversOtherPrograms )
            {
                CHECK( SelectDriverProfileAction( profile, true ) == DriverProfileAction::NONE );
                CHECK( SelectDriverProfileAction( profile, false ) == DriverProfileAction::NONE );
            }
        }
    }

    TEST_CASE( "Switching the driver profile workaround off undoes only what the engine wrote", "[opengl][driver-profile]" )
    {
        CHECK( SelectDriverProfileAction( {}, false ) == DriverProfileAction::NONE );

        const DriverProfile written = Applied( {}, SelectDriverProfileAction( {}, true ) );
        CHECK( SelectDriverProfileAction( written, false ) == DriverProfileAction::REMOVE_SETTING );

        const DriverProfile personsProfile{ true, false, false, ThreadedOptimization::OFF };
        CHECK( SelectDriverProfileAction( personsProfile, false ) == DriverProfileAction::NONE );
    }

    TEST_CASE( "The driver profile workaround writes at most once per switch position", "[opengl][driver-profile]" )
    {
        vector<DriverProfile> profiles = ExistingProfiles();
        profiles.push_back( {} );

        for ( const DriverProfile& profile : profiles )
        {
            for ( const bool useWorkaround : { false, true } )
            {
                const DriverProfile settled = Applied( profile, SelectDriverProfileAction( profile, useWorkaround ) );
                CHECK( SelectDriverProfileAction( settled, useWorkaround ) == DriverProfileAction::NONE );
            }
        }
    }
}
