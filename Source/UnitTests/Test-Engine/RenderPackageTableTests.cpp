// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Platform/Video/Headers/RenderPackageTable.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] vector<RenderStagePass> AllStagePasses( const U16 indexCount )
        {
            vector<RenderStagePass> ret;
            for ( U8 stage = 0u; stage < to_base( RenderStage::COUNT ); ++stage )
            {
                for ( U8 passType = 0u; passType < to_base( RenderPassType::COUNT ); ++passType )
                {
                    for ( U8 variant = 0u; variant < to_base( RenderStagePass::VariantType::COUNT ); ++variant )
                    {
                        for ( U8 pass = 0u; pass < to_base( RenderStagePass::PassIndex::COUNT ); ++pass )
                        {
                            for ( U16 index = 0u; index < indexCount; ++index )
                            {
                                ret.push_back( RenderStagePass
                                {
                                    ._stage = static_cast<RenderStage>(stage),
                                    ._passType = static_cast<RenderPassType>(passType),
                                    ._index = index,
                                    ._variant = static_cast<RenderStagePass::VariantType>(variant),
                                    ._pass = static_cast<RenderStagePass::PassIndex>(pass)
                                });
                            }
                        }
                    }
                }
            }
            return ret;
        }
    } // namespace

    TEST_CASE( "Render package table allocates nothing until a package is requested", "[renderer][render_package_table]" )
    {
        const RenderPackageTable table;

        const RenderStagePass stagePass{ ._stage = RenderStage::DISPLAY, ._passType = RenderPassType::MAIN_PASS };
        CHECK( table.find( stagePass ) == nullptr );
        CHECK( table.size() == 0u );
        CHECK( table.capacity() == 0u );

        size_t visited = 0u;
        table.forEach( [&visited]( const RenderStagePass, RenderPackage& )
        {
            ++visited;
        });
        CHECK( visited == 0u );
    }

    TEST_CASE( "Render package table keys packages by every stage pass field", "[renderer][render_package_table]" )
    {
        RenderPackageTable table;

        const RenderStagePass base{ ._stage = RenderStage::SHADOW, ._passType = RenderPassType::MAIN_PASS, ._index = 2u, ._variant = RenderStagePass::VariantType::VARIANT_1, ._pass = RenderStagePass::PassIndex::PASS_3 };
        bool created = false;
        RenderPackage& basePackage = table.getOrCreate( base, &created );
        CHECK( created );
        CHECK( &table.getOrCreate( base, &created ) == &basePackage );
        CHECK_FALSE( created );
        CHECK( table.find( base ) == &basePackage );

        RenderStagePass otherStage = base;
        otherStage._stage = RenderStage::DISPLAY;
        RenderStagePass otherPassType = base;
        otherPassType._passType = RenderPassType::PRE_PASS;
        RenderStagePass otherIndex = base;
        otherIndex._index = 3u;
        RenderStagePass otherVariant = base;
        otherVariant._variant = RenderStagePass::VariantType::VARIANT_2;
        RenderStagePass otherPass = base;
        otherPass._pass = RenderStagePass::PassIndex::PASS_4;

        for ( const RenderStagePass stagePass : { otherStage, otherPassType, otherIndex, otherVariant, otherPass } )
        {
            CHECK( table.find( stagePass ) == nullptr );
            CHECK( &table.getOrCreate( stagePass ) != &basePackage );
        }

        CHECK( table.size() == 6u );
    }

    TEST_CASE( "Render package table keeps package addresses while it grows", "[renderer][render_package_table]" )
    {
        RenderPackageTable table;

        const vector<RenderStagePass> stagePasses = AllStagePasses( 3u );
        vector<RenderPackage*> packages;
        packages.reserve( stagePasses.size() );
        for ( const RenderStagePass stagePass : stagePasses )
        {
            packages.push_back( &table.getOrCreate( stagePass ) );
        }

        REQUIRE( table.size() == stagePasses.size() );

        for ( size_t i = 0u; i < stagePasses.size(); ++i )
        {
            CHECK( table.find( stagePasses[i] ) == packages[i] );
            CHECK( &table.getOrCreate( stagePasses[i] ) == packages[i] );
        }

        size_t visited = 0u;
        bool mismatch = false;
        table.forEach( [&]( const RenderStagePass stagePass, RenderPackage& package )
        {
            ++visited;
            mismatch = mismatch || table.find( stagePass ) != &package;
        });
        CHECK( visited == stagePasses.size() );
        CHECK_FALSE( mismatch );
        CHECK( table.size() == stagePasses.size() );
    }

    TEST_CASE( "Render package table creates one package per stage pass under concurrent requests and visits", "[renderer][render_package_table][threading]" )
    {
        RenderPackageTable table;

        const vector<RenderStagePass> stagePasses = AllStagePasses( 2u );
        constexpr size_t THREAD_COUNT = 4u;

        std::array<vector<RenderPackage*>, THREAD_COUNT> results;
        std::atomic_size_t createdCount{ 0u };
        std::atomic_bool start{ false };
        std::array<std::thread, THREAD_COUNT> workers;
        for ( size_t t = 0u; t < THREAD_COUNT; ++t )
        {
            workers[t] = std::thread( [&, t]
            {
                vector<RenderPackage*>& out = results[t];
                out.resize( stagePasses.size(), nullptr );
                while ( !start.load( std::memory_order_acquire ) )
                {
                    std::this_thread::yield();
                }

                // Odd workers walk the keys backwards so creation and growth overlap with lookups from both ends.
                for ( size_t i = 0u; i < stagePasses.size(); ++i )
                {
                    const size_t k = t % 2u == 0u ? i : stagePasses.size() - 1u - i;
                    bool created = false;
                    out[k] = &table.getOrCreate( stagePasses[k], &created );
                    if ( created )
                    {
                        createdCount.fetch_add( 1u, std::memory_order_relaxed );
                    }
                }
            });
        }

        std::atomic_bool done{ false };
        std::atomic_bool visitMismatch{ false };
        std::thread visitor( [&]
        {
            while ( !done.load( std::memory_order_acquire ) )
            {
                table.forEach( [&]( const RenderStagePass stagePass, RenderPackage& package )
                {
                    if ( table.find( stagePass ) != &package )
                    {
                        visitMismatch.store( true, std::memory_order_relaxed );
                    }
                });
            }
        });

        start.store( true, std::memory_order_release );
        for ( std::thread& worker : workers )
        {
            worker.join();
        }
        done.store( true, std::memory_order_release );
        visitor.join();

        CHECK_FALSE( visitMismatch.load() );
        CHECK( table.size() == stagePasses.size() );
        CHECK( createdCount.load() == stagePasses.size() );

        bool mismatch = false;
        for ( size_t i = 0u; i < stagePasses.size(); ++i )
        {
            for ( size_t t = 0u; t < THREAD_COUNT; ++t )
            {
                mismatch = mismatch || results[t][i] != results[0][i] || table.find( stagePasses[i] ) != results[t][i];
            }
        }
        CHECK_FALSE( mismatch );
    }

} // namespace Divide
