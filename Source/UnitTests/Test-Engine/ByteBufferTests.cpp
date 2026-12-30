// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/ByteBuffer.h"
#include "Platform/File/Headers/FileManagement.h"

namespace Divide{

template<typename T>
bool compareVectors(const vector<T>& a, const vector<T>& b) {
    if (a.size() == b.size()) {
        for (size_t i = 0; i < a.size(); ++i) {
            if (a[i] != b[i]) {
                return false;
            }
        }
        return true;
    }

    return false;
}

template<typename T, size_t N>
bool compareArrays(const std::array<T, N>& a, const std::array<T, N>& b) noexcept {
    for (size_t i = 0; i < N; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }

    return true;
}

TEST_CASE( "ByteBuffer file loading handles empty and incomplete versioned files", "[byte_buffer][render_smoke]" )
{
    const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path directory = getTemporaryDirectory().fileSystemPath() /
                                            ( "divide-byte-buffer-" + std::to_string( suffix ) );
    REQUIRE( createDirectory( ResourcePath{ directory } ) == FileError::NONE );
    SCOPE_EXIT
    {
        const FileError removeError = removeDirectory( ResourcePath{ directory } );
        DIVIDE_UNUSED( removeError );
    };
    const ResourcePath path{ directory.string() };
    {
        std::ofstream empty{ directory / "empty.bin", std::ios::binary };
        REQUIRE( empty.is_open() );
    }

    ByteBuffer loaded;
    loaded << U32{ 42u };
    CHECK( loaded.loadFromFile( path, "empty.bin", 0u ) );
    CHECK( loaded.storageEmpty() );
    CHECK( loaded.bufferEmpty() );
    CHECK_FALSE( loaded.loadFromFile( path, "empty.bin", ByteBuffer::BUFFER_FORMAT_VERSION ) );
    CHECK( loaded.storageEmpty() );
    CHECK( loaded.rpos() == 0u );
    CHECK( loaded.wpos() == 0u );

    {
        std::ofstream incomplete{ directory / "incomplete.bin", std::ios::binary };
        constexpr std::array<char, 4> payload{{ 'a', 'b', 'c', 'd' }};
        incomplete.write( payload.data(), to_I64( payload.size() ) );
        REQUIRE( incomplete.good() );
    }
    CHECK_FALSE( loaded.loadFromFile( path, "incomplete.bin", ByteBuffer::BUFFER_FORMAT_VERSION ) );
    CHECK( loaded.loadFromFile( path, "incomplete.bin", 0u ) );
    CHECK( loaded.storageSize() == 4u );

    ByteBuffer source;
    constexpr U32 expected = 0x12345678u;
    source << expected;
    REQUIRE( source.dumpToFile( path, "valid.bin", ByteBuffer::BUFFER_FORMAT_VERSION ) );
    REQUIRE( loaded.loadFromFile( path, "valid.bin", ByteBuffer::BUFFER_FORMAT_VERSION ) );
    U32 actual = 0u;
    loaded >> actual;
    CHECK( actual == expected );
    CHECK_FALSE( loaded.loadFromFile( path, "valid.bin", to_U8( ByteBuffer::BUFFER_FORMAT_VERSION - 1u ) ) );
    CHECK_FALSE( loaded.loadFromFile( path, "missing.bin", 0u ) );
    CHECK( loaded.storageEmpty() );
    CHECK( loaded.rpos() == 0u );
    CHECK( loaded.wpos() == 0u );
}

TEST_CASE( "ByteBuffer reads past the end return empty values and mark the buffer", "[byte_buffer]" )
{
    platformInitRunListener::PlatformInit();
    const platformInitRunListener::LocalizationScope localization{};

    ByteBuffer test;

    SECTION( "A value cut short fails, and so does everything after it" )
    {
        test << U16{ 7u };
        test << U8{ 9u };
        U16 first = 0u;
        test >> first;
        CHECK( first == 7u );
        CHECK_FALSE( test.readFailed() );

        U32 value = 5u;
        test >> value;
        CHECK( value == 0u );
        CHECK( test.readFailed() );

        // One byte is left, but a reader that lost its place must not use it
        U8 last = 5u;
        test >> last;
        CHECK( last == 0u );
        string text = "old";
        test >> text;
        CHECK( text.empty() );
        CHECK( test.bufferEmpty() );
    }

    SECTION( "The last byte can still be read" )
    {
        test << U8{ 9u };
        U8 value = 0u;
        test >> value;
        CHECK( value == 9u );
        CHECK_FALSE( test.readFailed() );
        CHECK( test.bufferEmpty() );
    }

    SECTION( "Text without a terminator" )
    {
        constexpr std::array<char, 3> unterminated{ { 'a', 'b', 'c' } };
        test.append( unterminated.data(), unterminated.size() );
        std::string text = "old";
        SECTION( "Read" )
        {
            test >> text;
        }
        SECTION( "Peek" )
        {
            test.readNoSkip( text );
        }
        CHECK( text.empty() );
        CHECK( test.readFailed() );
    }

    SECTION( "Element counts larger than the remaining data allocate nothing" )
    {
        test << U32_MAX;
        test << U32{ 1u };
        SECTION( "Values" )
        {
            vector<U64> values( 2u );
            test >> values;
            CHECK( values.empty() );
            CHECK( values.capacity() == 2u );
        }
        SECTION( "Text" )
        {
            vector<string> values( 2u );
            test >> values;
            CHECK( values.empty() );
            CHECK( values.capacity() == 2u );
        }
        CHECK( test.readFailed() );
    }

    SECTION( "Containers stop at the first element they cannot read" )
    {
        // The count passes the check against the remaining bytes, which hold only one whole element
        constexpr U32 count = 6u;
        test << count;
        test << U32{ 1u };
        test << U16{ 2u };
        SECTION( "List" )
        {
            std::list<U32> values{ 5u };
            test >> values;
            CHECK( values.empty() );
        }
        SECTION( "Map" )
        {
            eastl::map<U32, U32> values{ { 5u, 5u } };
            test >> values;
            CHECK( values.empty() );
        }
        SECTION( "Text" )
        {
            vector<string> values( 1u );
            test >> values;
            CHECK( values.empty() );
        }
        CHECK( test.readFailed() );
    }

    SECTION( "An array of another size" )
    {
        test << std::array<U32, 2>{ { 1u, 2u } };
        std::array<U32, 3> values{ { 5u, 5u, 5u } };
        test >> values;
        CHECK( values[0] == 5u );
        CHECK( test.readFailed() );
    }

    SECTION( "Skips, raw reads and positions that would overflow" )
    {
        test << U32{ 1u };
        SECTION( "Skip" )
        {
            test.readSkip( SIZE_MAX );
        }
        SECTION( "Raw read" )
        {
            std::array<Byte, 5> raw{};
            raw.fill( Byte{ 1u } );
            test.read( raw.data(), raw.size() );
            CHECK( raw[0] == Byte{ 0u } );
        }
        SECTION( "Position" )
        {
            CHECK( test[SIZE_MAX] == Byte{ 0u } );
        }
        CHECK( test.readFailed() );
    }

    SECTION( "Searching for a marker that is cut short is not a failure" )
    {
        constexpr U16 marker[3]{ 444u, 555u, 777u };
        test << marker[0];
        test << marker[1];
        test.readSkipToMarker( marker );
        CHECK( test.bufferEmpty() );
        CHECK_FALSE( test.readFailed() );
    }

    // New contents start with a clean state
    test.clear();
    CHECK_FALSE( test.readFailed() );
    test.resize( 4u );
    test.readSkip( 5u );
    CHECK( test.readFailed() );
    test.resize( 4u );
    CHECK_FALSE( test.readFailed() );
}

TEST_CASE("ByteBuffer RW Bool", "[byte_buffer]")
{
    constexpr bool input = false;

    ByteBuffer test;
    test << input;

    bool output = true;
    test >> output;
    CHECK_EQUAL(output, input);
}

TEST_CASE( "ByteBuffer RW POD", "[byte_buffer]" )
{
    constexpr U8  inputU8 = 2;
    constexpr U16 inputU16 = 4;
    constexpr U32 inputU32 = 6;
    constexpr I8  inputI8 = -2;
    constexpr I16 inputI16 = 40;
    constexpr I32 inputI32 = -6;
    constexpr F32 inputF32 = 3.45632f;
    constexpr D64 inputD64 = 1.14159;

    ByteBuffer test;
    test << inputU8;
    test << inputU16;
    test << inputU32;
    test << inputI8;
    test << inputI16;
    test << inputI32;
    test << inputF32;
    test << inputD64;

    U8  outputU8 = 0;
    U16 outputU16 = 0;
    U32 outputU32 = 0;
    I8  outputI8 = 0;
    I16 outputI16 = 0;
    I32 outputI32 = 0;
    F32 outputF32 = 0.0f;
    D64 outputD64 = 0.0;

    test >> outputU8;
    test >> outputU16;
    test >> outputU32;
    test >> outputI8;
    test >> outputI16;
    test >> outputI32;
    test >> outputF32;
    test >> outputD64;

    CHECK_EQUAL(outputU8,  inputU8);
    CHECK_EQUAL(outputU16, inputU16);
    CHECK_EQUAL(outputU32, inputU32);
    CHECK_EQUAL(outputI8,  inputI8);
    CHECK_EQUAL(outputI16, inputI16);
    CHECK_EQUAL(outputI32, inputI32);
    CHECK_TRUE(COMPARE(outputF32, inputF32));
    CHECK_TRUE(COMPARE(outputD64, inputD64));
}

TEST_CASE( "ByteBuffer Simple Marker", "[byte_buffer]" )
{
    constexpr U16 testMarker[3]{ 444u, 555u, 777u };

    constexpr U8 input = 122u;

    ByteBuffer test;
    test << string{ "StringTest Whatever" };
    test << U32{ 123456u };
    test.addMarker(testMarker);
    test << input;

    test.readSkipToMarker(testMarker);

    U8 output = 0u;
    test >> output;
    CHECK_EQUAL(input, output);
}

TEST_CASE( "ByteBuffer No Marker", "[byte_buffer]" )
{
    SECTION( "EVEN" )
    {
        constexpr U16 testMarker[3]{ 444u, 555u, 777u };

        ByteBuffer test;
        test << string{ "StringTest Whatever" };
        test << U32{ 123456u }; //Multiple of our marker size

        test.readSkipToMarker(testMarker);

        // Should just skip to the end
        CHECK_TRUE(test.bufferEmpty());
    }

    SECTION( "ODD" )
    {
        constexpr U16 testMarker[3]{ 444u, 555u, 777u };

        ByteBuffer test;
        test << string{ "StringTest Whatever" };
        test << U32{ 123456u }; //Multiple of our marker size
        test << U8{ 122u }; //Extra byte to check proper skipping

        test.readSkipToMarker( testMarker );

        // Should just skip to the end, but we use 16bit markers and we have 5 x 8bit values in the buffer
        // So we will fall short by a single byte. Hopefully, we skip it automatically
        CHECK_TRUE( test.bufferEmpty() );
    }
}

TEST_CASE( "ByteBuffer Wrong Marker", "[byte_buffer]" )
{
    U16 testMarker[3]{ 444u, 555u, 777u };

    ByteBuffer test;
    test << string{ "StringTest Whatever" };
    test << U32{ 123456u };
    test.addMarker(testMarker);
    test << U8{122u};

    testMarker[2] -= 1;
    test.readSkipToMarker(testMarker);

    // Should just skip to the end
    CHECK_TRUE(test.bufferEmpty());
}


TEST_CASE( "ByteBuffer blocks can be skipped, nested and left early", "[byte_buffer]" )
{
    ByteBuffer buffer;
    const size_t outer = buffer.beginBlock();
    buffer << U8{ 1u };
    const size_t inner = buffer.beginBlock();
    buffer << U64{ 2u };
    buffer.endBlock( inner );
    buffer.endBlock( outer );
    const size_t empty = buffer.beginBlock();
    buffer.endBlock( empty );
    buffer << U8{ 3u };

    size_t outerEnd = 0u;
    size_t innerEnd = 0u;
    size_t emptyEnd = 0u;
    U8 value = 0u;
    REQUIRE( buffer.readBlock( outerEnd ) );
    buffer >> value;
    CHECK( value == 1u );
    REQUIRE( buffer.readBlock( innerEnd ) );
    CHECK( innerEnd == outerEnd );
    CHECK( innerEnd - buffer.rpos() == sizeof( U64 ) );
    CHECK( buffer.rpos( outerEnd ) == outerEnd );
    REQUIRE( buffer.readBlock( emptyEnd ) );
    CHECK( emptyEnd == buffer.rpos() );
    buffer >> value;
    CHECK( value == 3u );
}

TEST_CASE( "ByteBuffer refuses an incomplete block without moving the read head", "[byte_buffer]" )
{
    ByteBuffer buffer;
    size_t end = 0u;
    CHECK_FALSE( buffer.readBlock( end ) );

    buffer << U16{ 0u };
    CHECK_FALSE( buffer.readBlock( end ) );
    CHECK( buffer.rpos() == 0u );

    buffer.clear();
    buffer << U32{ 5u } << U32{ 0u };
    CHECK_FALSE( buffer.readBlock( end ) );
    CHECK( buffer.rpos() == 0u );
}

TEST_CASE( "ByteBuffer RW String", "[byte_buffer]" )
{
    const string input = "StringTest Whatever";

    ByteBuffer test;
    test << input;

    string output = "Output";

    test >> output;

    CHECK_EQUAL(input, output);
}


TEST_CASE( "ByteBuffer RW Vector<Int>", "[byte_buffer]" )
{

    SECTION("Int")
    {
        const vector<I32> input = { -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5 };

        ByteBuffer test;
        test << input;

        vector<I32> output;

        test >> output;

        CHECK_TRUE(compareVectors(input, output));
    }
    SECTION("String")
    {
        const vector<string> input = { "-5", "-4", "-3", "-2", "-1", "0", "1", "2", "3", "4", "5" };

        ByteBuffer test;
        test << input;

        vector<string> output;

        test >> output;

        CHECK_TRUE( compareVectors( input, output ) );
    }
}

TEST_CASE( "ByteBuffer RW Array", "[byte_buffer]" )
{
    SECTION("Int")
    {
        const std::array<I32, 11> input = { -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5 };

        ByteBuffer test;
        test << input;

        std::array<I32, 11> output{};

        test >> output;

        CHECK_TRUE(compareArrays(input, output));
    }
    SECTION("String")
    {
        const std::array<string, 11> input = { "-5", "-4", "-3", "-2", "-1", "0", "1", "2", "3", "4", "5" };

        ByteBuffer test;
        test << input;

        std::array<string, 11> output;

        test >> output;

        CHECK_TRUE(compareArrays(input, output));
    }
}


TEST_CASE( "ByteBuffer RW Mixed Data", "[byte_buffer]" )
{
    constexpr bool inputBool = false;
    const vector<I32> inputVectorInt = { -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5 };
    const vector<string> inputVectorStr = { "-5", "-4", "-3", "-2", "-1", "0", "1", "2", "3", "4", "5" };
    constexpr std::array<I32, 11> inputArrayInt = {{ -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5 }};
    const std::array<string, 11> inputArrayStr = {{ "-5", "-4", "-3", "-2", "-1", "0", "1", "2", "3", "4", "5" }};
    constexpr U8  inputU8 = 2;
    constexpr U16 inputU16 = 4;
    constexpr U32 inputU32 = 6;
    constexpr I8  inputI8 = -2;
    constexpr I16 inputI16 = 40;
    constexpr I32 inputI32 = -6;
    constexpr F32 inputF32 = 3.45632f;
    const  string inputStr = "StringTest Whatever";
    constexpr D64 inputD64 = 1.14159;

    bool outputBool = true;
    vector<I32> outputVectorInt;
    vector<string> outputVectorStr;
    std::array<I32, 11> outputArrayInt{};
    std::array<string, 11> outputArrayStr;
    U8  outputU8 = 0;
    U16 outputU16 = 0;
    U32 outputU32 = 0;
    I8  outputI8 = 0;
    I16 outputI16 = 0;
    I32 outputI32 = 0;
    F32 outputF32 = 0.0f;
    string outputStr = "Output";
    D64 outputD64 = 0.0;

    ByteBuffer test;
    test << inputBool;
    test << inputVectorInt;
    test << inputVectorStr;
    test << inputArrayInt;
    test << inputArrayStr;
    test << inputU8;
    test << inputU16;
    test << inputU32;
    test << inputI8;
    test << inputI16;
    test << inputI32;
    test << inputF32;
    test << inputStr;
    test << inputD64;


    test >> outputBool;
    test >> outputVectorInt;
    test >> outputVectorStr;
    test >> outputArrayInt;
    test >> outputArrayStr;
    test >> outputU8;
    test >> outputU16;
    test >> outputU32;
    test >> outputI8;
    test >> outputI16;
    test >> outputI32;
    test >> outputF32;
    test >> outputStr;
    test >> outputD64;

    CHECK_EQUAL(inputBool, outputBool);
    CHECK_TRUE(compareVectors(inputVectorInt, outputVectorInt));
    CHECK_TRUE(compareVectors(inputVectorStr, outputVectorStr));
    CHECK_TRUE(compareArrays(inputArrayInt, outputArrayInt));
    CHECK_TRUE(compareArrays(inputArrayStr, outputArrayStr));
    CHECK_EQUAL(outputU8, inputU8);
    CHECK_EQUAL(outputU16, inputU16);
    CHECK_EQUAL(outputU32, inputU32);
    CHECK_EQUAL(outputI8, inputI8);
    CHECK_EQUAL(outputI16, inputI16);
    CHECK_EQUAL(outputI32, inputI32);
    CHECK_TRUE(COMPARE(outputF32, inputF32));
    CHECK_EQUAL(inputStr, outputStr);
    CHECK_TRUE(COMPARE(outputD64, inputD64));

}

}//namespace Divide
