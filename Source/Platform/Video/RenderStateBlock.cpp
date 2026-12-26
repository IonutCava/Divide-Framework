

#include "Headers/RenderStateBlock.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide {

namespace TypeUtil
{
    const char* ComparisonFunctionToString(const ComparisonFunction func) noexcept
    {
        return Names::compFunctionNames[to_base(func)];
    }

    const char* StencilOperationToString(const StencilOperation op) noexcept
    {
        return Names::stencilOpNames[to_base(op)];
    }

    const char* FillModeToString(const FillMode mode) noexcept
    {
        return Names::fillMode[to_base(mode)];
    }

    const char* CullModeToString(const CullMode mode) noexcept
    {
        return Names::cullModes[to_base(mode)];
    }

    ComparisonFunction StringToComparisonFunction(const char* name) noexcept
    {
        for (U8 i = 0; i < to_U8(ComparisonFunction::COUNT); ++i)
        {
            if (strcmp(name, Names::compFunctionNames[i]) == 0)
            {
                return static_cast<ComparisonFunction>(i);
            }
        }

        return ComparisonFunction::COUNT;
    }

    StencilOperation StringToStencilOperation(const char* name) noexcept
    {
        for (U8 i = 0; i < to_U8(StencilOperation::COUNT); ++i)
        {
            if (strcmp(name, Names::stencilOpNames[i]) == 0)
            {
                return static_cast<StencilOperation>(i);
            }
        }

        return StencilOperation::COUNT;
    }

    FillMode StringToFillMode(const char* name) noexcept
    {
        for (U8 i = 0; i < to_U8(FillMode::COUNT); ++i)
        {
            if (strcmp(name, Names::fillMode[i]) == 0)
            {
                return static_cast<FillMode>(i);
            }
        }

        return FillMode::COUNT;
    }

    CullMode StringToCullMode(const char* name) noexcept
    {
        for (U8 i = 0; i < to_U8(CullMode::COUNT); ++i)
        {
            if (strcmp(name, Names::cullModes[i]) == 0)
            {
                return static_cast<CullMode>(i);
            }
        }
        
        return CullMode::COUNT;
    }
};

size_t GetHash( const RenderStateBlock& block )
{
    // Avoid small float rounding errors offsetting the general hash value
    // Signed: depth bias and units may be negative.
    const I32 zBias  = to_I32(std::floor( block._zBias * 1000.0f + 0.5f));
    const I32 zUnits = to_I32(std::floor( block._zUnits * 1000.0f + 0.5f));

    size_t hash = 59;
    Util::Hash_combine(hash, block._colourWrite.i,
                             to_U32( block._cullMode),
                             block._depthTestEnabled,
                             block._depthWriteEnabled,
                             to_U32(block._zFunc),
                             zBias,
                             zUnits,
                             block._scissorTestEnabled,
                             block._stencilEnabled,
                             block._stencilRef,
                             block._stencilMask,
                             block._stencilWriteMask,
                             block._frontFaceCCW,
                             to_U32(block._stencilFailOp),
                             to_U32(block._stencilZFailOp),
                             to_U32(block._stencilPassOp),
                             to_U32(block._stencilFunc),
                             to_U32(block._fillMode),
                             block._tessControlPoints,
                             block._primitiveRestartEnabled,
                             block._rasterizationEnabled );

    return hash;
}

namespace
{
    /// Calls the function with the saved name and the member of every field
    template<typename Function>
    void ForEachField( Function&& function )
    {
        function( "colourWrite", &RenderStateBlock::_colourWrite );
        function( "zBias", &RenderStateBlock::_zBias );
        function( "zUnits", &RenderStateBlock::_zUnits );
        function( "zFunc", &RenderStateBlock::_zFunc );
        function( "tessControlPoints", &RenderStateBlock::_tessControlPoints );
        function( "cullMode", &RenderStateBlock::_cullMode );
        function( "fillMode", &RenderStateBlock::_fillMode );
        function( "frontFaceCCW", &RenderStateBlock::_frontFaceCCW );
        function( "scissorTestEnabled", &RenderStateBlock::_scissorTestEnabled );
        function( "depthTestEnabled", &RenderStateBlock::_depthTestEnabled );
        function( "depthWriteEnabled", &RenderStateBlock::_depthWriteEnabled );
        function( "stencilEnable", &RenderStateBlock::_stencilEnabled );
        function( "stencilFailOp", &RenderStateBlock::_stencilFailOp );
        function( "stencilPassOp", &RenderStateBlock::_stencilPassOp );
        function( "stencilZFailOp", &RenderStateBlock::_stencilZFailOp );
        function( "stencilFunc", &RenderStateBlock::_stencilFunc );
        function( "stencilRef", &RenderStateBlock::_stencilRef );
        function( "stencilMask", &RenderStateBlock::_stencilMask );
        function( "stencilWriteMask", &RenderStateBlock::_stencilWriteMask );
        function( "primitiveRestartEnabled", &RenderStateBlock::_primitiveRestartEnabled );
        function( "rasterizationEnabled", &RenderStateBlock::_rasterizationEnabled );
    }

    constexpr std::array<const char*, 4u> COLOUR_CHANNELS{ "r", "g", "b", "a" };

    void WriteField( const XML::Node& node, const P32& value )
    {
        for ( size_t i = 0u; i < COLOUR_CHANNELS.size(); ++i )
        {
            node.setAttribute( COLOUR_CHANNELS[i], value.b[i] == 1 );
        }
    }

    template<XML::ScalarValue T>
    void WriteField( const XML::Node& node, const T value )
    {
        node.setValue( value );
    }

    void WriteField( const XML::Node& node, const ComparisonFunction value )
    {
        node.setText( TypeUtil::ComparisonFunctionToString( value ) );
    }

    void WriteField( const XML::Node& node, const StencilOperation value )
    {
        node.setText( TypeUtil::StencilOperationToString( value ) );
    }

    void WriteField( const XML::Node& node, const CullMode value )
    {
        node.setText( TypeUtil::CullModeToString( value ) );
    }

    void WriteField( const XML::Node& node, const FillMode value )
    {
        node.setText( TypeUtil::FillModeToString( value ) );
    }

    /// Keeps the old value when the file holds an unknown name
    template<typename T>
    [[nodiscard]] bool AssignKnown( const T value, T& valueOut ) noexcept
    {
        if ( value == T::COUNT )
        {
            return false;
        }
        valueOut = value;
        return true;
    }

    [[nodiscard]] bool ReadField( const XML::Node& node, P32& valueInOut )
    {
        for ( size_t i = 0u; i < COLOUR_CHANNELS.size(); ++i )
        {
            valueInOut.b[i] = node.attribute( COLOUR_CHANNELS[i], valueInOut.b[i] == 1 ) ? U8_ONE : U8_ZERO;
        }
        return true;
    }

    template<XML::ScalarValue T>
    [[nodiscard]] bool ReadField( const XML::Node& node, T& valueInOut )
    {
        const std::optional<T> value = node.tryValue<T>();
        valueInOut = value.value_or( valueInOut );
        return value.has_value();
    }

    [[nodiscard]] bool ReadField( const XML::Node& node, ComparisonFunction& valueInOut )
    {
        return AssignKnown( TypeUtil::StringToComparisonFunction( string{ node.text() }.c_str() ), valueInOut );
    }

    [[nodiscard]] bool ReadField( const XML::Node& node, StencilOperation& valueInOut )
    {
        return AssignKnown( TypeUtil::StringToStencilOperation( string{ node.text() }.c_str() ), valueInOut );
    }

    [[nodiscard]] bool ReadField( const XML::Node& node, CullMode& valueInOut )
    {
        return AssignKnown( TypeUtil::StringToCullMode( string{ node.text() }.c_str() ), valueInOut );
    }

    [[nodiscard]] bool ReadField( const XML::Node& node, FillMode& valueInOut )
    {
        return AssignKnown( TypeUtil::StringToFillMode( string{ node.text() }.c_str() ), valueInOut );
    }
}

U32 ChangedFields( const RenderStateBlock& lhs, const RenderStateBlock& rhs ) noexcept
{
    U32 ret = 0u;
    U32 bit = 1u;
    ForEachField( [&lhs, &rhs, &ret, &bit]( const char*, const auto field )
    {
        ret |= lhs.*field == rhs.*field ? 0u : bit;
        bit <<= 1u;
    } );
    return ret;
}

U32 FieldAt( const RenderStateBlock& block, const void* const value ) noexcept
{
    U32 ret = 0u;
    U32 bit = 1u;
    // Integers, as a colour channel lies inside its field and pointers to different objects have no order
    ForEachField( [&block, &ret, &bit, address = reinterpret_cast<uintptr_t>( value )]( const char*, const auto field )
    {
        const auto first = reinterpret_cast<uintptr_t>( &(block.*field) );
        ret |= address >= first && address < first + sizeof( block.*field ) ? bit : 0u;
        bit <<= 1u;
    } );
    return ret;
}

void CopyFields( const RenderStateBlock& source, const U32 fields, RenderStateBlock& destinationInOut ) noexcept
{
    U32 bit = 1u;
    ForEachField( [&source, &destinationInOut, &bit, fields]( const char*, const auto field )
    {
        if ( ( fields & bit ) != 0u )
        {
            destinationInOut.*field = source.*field;
        }
        bit <<= 1u;
    } );
}

void SaveToXML( const RenderStateBlock& block, const XML::Node& node, const U32 fields )
{
    U32 bit = 1u;
    ForEachField( [&block, &node, &bit, fields]( const char* name, const auto field )
    {
        if ( ( fields & bit ) != 0u )
        {
            WriteField( node.ensureChild( name ), block.*field );
        }
        bit <<= 1u;
    } );
}

U32 LoadFromXML( const XML::Node& node, RenderStateBlock& blockInOut )
{
    U32 ret = 0u;
    U32 bit = 1u;
    ForEachField( [&node, &blockInOut, &ret, &bit]( const char* name, const auto field )
    {
        const XML::Node child = node.child( name );
        ret |= child.valid() && ReadField( child, blockInOut.*field ) ? bit : 0u;
        bit <<= 1u;
    } );
    return ret;
}

};
