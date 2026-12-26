// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "AI/ActionInterface/Headers/AIProcessor.h"
#include "AI/ActionInterface/Headers/AITeam.h"
#include "AI/Headers/AIEntity.h"
#include "AI/Headers/AIManager.h"

namespace Divide::AI::Attorney
{
    class AITeamTestAccess
    {
    public:
        static void PostUpdate( AITeam& team )
        {
            team.postUpdate();
        }
    };
}

namespace Divide
{
    namespace
    {
        class RecordingProcessor final : public AI::AIProcessor
        {
        public:
            RecordingProcessor( AI::AIManager& parentManager, U32& postUpdateCount, const bool leaveTeam )
                : AIProcessor( parentManager ),
                  _postUpdateCount( postUpdateCount ),
                  _leaveTeam( leaveTeam )
            {
            }

            void postUpdate() override
            {
                ++_postUpdateCount;
                if ( _leaveTeam )
                {
                    _entity->getTeam()->removeTeamMember( _entity );
                }
            }

            bool performActionStep( AI::GOAPAction::operationsIterator ) override { return true; }
            bool performAction( const AI::GOAPAction& ) override { return true; }
            bool processData( U64 ) override { return true; }
            bool processInput( U64 ) override { return true; }
            bool update( U64, NPC* ) override { return true; }
            void processMessage( AI::AIEntity&, AI::AIMessageID, const std::any& ) override {}
            void initInternal() override {}
            string toString( bool ) const override { return {}; }

        private:
            U32& _postUpdateCount;
            bool _leaveTeam{ false };
        };

        /// Teams and processors only store the manager reference, so placeholder storage stands in for a real manager
        struct PlaceholderManager
        {
            AI::AIManager& get() noexcept
            {
                return *reinterpret_cast<AI::AIManager*>( _storage.data() );
            }

            alignas( AI::AIManager ) std::array<std::byte, sizeof( AI::AIManager )> _storage{};
        };
    }

    TEST_CASE( "Destroying an AI entity removes it from its team", "[ai]" )
    {
        PlaceholderManager manager;
        AI::AITeam team{ 0u, manager.get() };
        {
            AI::AIEntity entity{ nullptr, float3{}, "unit" };
            REQUIRE( team.addTeamMember( &entity ) );
            REQUIRE( team.getTeamMembers().size() == 1u );
        }
        CHECK( team.getTeamMembers().empty() );
    }

    TEST_CASE( "Destroying an AI team clears the team pointer of entities that already left it", "[ai]" )
    {
        PlaceholderManager manager;
        AI::AIEntity member{ nullptr, float3{}, "member" };
        AI::AIEntity formerMember{ nullptr, float3{}, "former member" };
        {
            AI::AITeam team{ 0u, manager.get() };
            REQUIRE( team.addTeamMember( &member ) );
            REQUIRE( team.addTeamMember( &formerMember ) );
            REQUIRE( team.removeTeamMember( &formerMember ) );
            REQUIRE( formerMember.getTeam() == &team );
        }
        CHECK( member.getTeam() == nullptr );
        CHECK( formerMember.getTeam() == nullptr );
    }

    TEST_CASE( "AI team post update runs every member once and lets a member leave the team", "[ai]" )
    {
        platformInitRunListener::PlatformInit();

        PlaceholderManager manager;
        AI::AITeam team{ 0u, manager.get() };

        U32 leavingCount = 0u;
        U32 stayingCount = 0u;
        AI::AIEntity leaving{ nullptr, float3{}, "leaving" };
        AI::AIEntity staying{ nullptr, float3{}, "staying" };
        REQUIRE( leaving.setAndSurrenderAIProcessor( new RecordingProcessor( manager.get(), leavingCount, true ) ) );
        REQUIRE( staying.setAndSurrenderAIProcessor( new RecordingProcessor( manager.get(), stayingCount, false ) ) );
        REQUIRE( team.addTeamMember( &leaving ) );
        REQUIRE( team.addTeamMember( &staying ) );

        AI::Attorney::AITeamTestAccess::PostUpdate( team );

        CHECK( leavingCount == 1u );
        CHECK( stayingCount == 1u );
        REQUIRE( team.getTeamMembers().size() == 1u );
        CHECK( team.getTeamMembers().begin()->second == &staying );
    }
}
