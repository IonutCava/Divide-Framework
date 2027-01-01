#include "UnitTests/unitTestCommon.h"
#include "Core/Resources/Headers/Resource.h"

namespace Divide
{

TEST_CASE( "Text with accents keeps the hash that saved files hold", "[hash_test]" )
{
    constexpr U64 EXPECTED = 0x6bb03aa77862db3au; // Saved files hold it
    STATIC_CHECK( _ID( "B_\xC3\xA9" ) == EXPECTED );

    const string text = "B_\xC3\xA9";
    CHECK( _ID( text.c_str() ) == EXPECTED );
    CHECK( _ID( std::string_view{ text } ) == EXPECTED );
}

TEST_CASE( "ResourceDescriptor Hash Combine Tests", "[hash_test]" )
{
    ResourceDescriptor<CachedResource> inputA("testDescriptor");
    inputA.flag(true);

    ResourceDescriptor<CachedResource> inputB("testDescriptor");
    inputB.flag(true);

    CHECK_EQUAL( inputA.getHash(), inputB.getHash() );
    CHECK_EQUAL( inputA, inputB );

    P32 testMask;
    testMask.i = 0;
    testMask.b[2] = true;
    inputB.mask(testMask);

    CHECK_NOT_EQUAL( inputA.getHash(), inputB.getHash() );
    CHECK_NOT_EQUAL( inputA, inputB );
}

} //namespace Divide
