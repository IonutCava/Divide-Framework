// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/BlockArray.h"

namespace Divide
{
    TEST_CASE( "A block array finds every element and nothing past its end", "[block_array]" )
    {
        BlockArray<U32, 100u> array( 4u );
        REQUIRE( array.size() == 4u );

        // The size doubles until it reaches the maximum, so the last block is a smaller one.
        for ( const size_t expectedSize : { 8u, 16u, 32u, 64u, 100u } )
        {
            CHECK( array.find( array.size() ) == nullptr );
            REQUIRE( array.grow() );
            CHECK( array.size() == expectedSize );
        }
        CHECK_FALSE( array.grow() );
        CHECK( array.size() == 100u );
        CHECK( array.find( 100u ) == nullptr );
        CHECK( array.find( std::numeric_limits<U32>::max() ) == nullptr );

        // Each index has its own element, which starts out default-constructed.
        for ( U32 i = 0u; i < array.size(); ++i )
        {
            U32* element = array.find( i );
            REQUIRE( element != nullptr );
            CHECK( *element == 0u );
            *element = i + 1u;
        }
        for ( U32 i = 0u; i < array.size(); ++i )
        {
            CHECK( *array.find( i ) == i + 1u );
        }
    }

    TEST_CASE( "A block array grows to exactly its maximum size", "[block_array]" )
    {
        BlockArray<U32, 8u> fixedSize( 8u );
        CHECK( fixedSize.size() == 8u );
        CHECK_FALSE( fixedSize.grow() );
        CHECK( fixedSize.find( 7u ) != nullptr );
        CHECK( fixedSize.find( 8u ) == nullptr );

        BlockArray<U32, 7u> singleElementStart( 1u );
        for ( const size_t expectedSize : { 2u, 4u, 7u } )
        {
            REQUIRE( singleElementStart.grow() );
            CHECK( singleElementStart.size() == expectedSize );
        }
        CHECK_FALSE( singleElementStart.grow() );
        CHECK( singleElementStart.find( 6u ) != nullptr );
        CHECK( singleElementStart.find( 7u ) == nullptr );
    }

    TEST_CASE( "Block array elements stay in place while other threads grow and read the array", "[block_array][threading]" )
    {
        struct Element
        {
            U32 _value{ 7u };
        };

        constexpr size_t MAX_SIZE = 1u << 16u;
        BlockArray<Element, MAX_SIZE> array( 1u );
        const Element* first = array.find( 0u );

        std::atomic_bool isGrowing{ true };
        std::atomic_uint readersStarted{ 0u };
        std::atomic_uint errors{ 0u };
        std::array<std::thread, 3u> readers;
        for ( std::thread& reader : readers )
        {
            reader = std::thread( [&array, &errors, &isGrowing, &readersStarted, first]
            {
                readersStarted.fetch_add( 1u, std::memory_order_release );

                bool isLastPass = false;
                while ( !isLastPass )
                {
                    isLastPass = !isGrowing.load( std::memory_order_acquire );

                    // Every element up to the size a reader sees has to be there and fully built.
                    const size_t size = array.size();
                    for ( const size_t index : { size_t{ 0u }, size / 2u, size - 1u } )
                    {
                        const Element* element = array.find( index );
                        if ( element == nullptr || element->_value != 7u )
                        {
                            errors.fetch_add( 1u, std::memory_order_relaxed );
                        }
                    }
                    if ( array.find( 0u ) != first )
                    {
                        errors.fetch_add( 1u, std::memory_order_relaxed );
                    }
                }
            } );
        }

        while ( readersStarted.load( std::memory_order_acquire ) < readers.size() )
        {
            std::this_thread::yield();
        }
        while ( array.grow() )
        {
            std::this_thread::yield();
        }
        isGrowing.store( false, std::memory_order_release );
        for ( std::thread& reader : readers )
        {
            reader.join();
        }

        CHECK( errors.load() == 0u );
        CHECK( array.size() == MAX_SIZE );
    }
}
