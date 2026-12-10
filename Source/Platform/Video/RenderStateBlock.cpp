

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

void SaveToXML(const RenderStateBlock& block, const XML::Node& node)
{
    node.ensureChild("colourWrite").setAttribute("r", block._colourWrite.b[0] == 1);
    node.ensureChild("colourWrite").setAttribute("g", block._colourWrite.b[1] == 1);
    node.ensureChild("colourWrite").setAttribute("b", block._colourWrite.b[2] == 1);
    node.ensureChild("colourWrite").setAttribute("a", block._colourWrite.b[3] == 1);

    node.ensureChild("zBias").setValue(block._zBias);
    node.ensureChild("zUnits").setValue(block._zUnits);

    node.ensureChild("zFunc").setText(TypeUtil::ComparisonFunctionToString(block._zFunc));
    node.ensureChild("tessControlPoints").setValue(block._tessControlPoints);
    node.ensureChild("cullMode").setText(TypeUtil::CullModeToString(block._cullMode));
    node.ensureChild("fillMode").setText(TypeUtil::FillModeToString(block._fillMode));

    node.ensureChild("frontFaceCCW").setValue(block._frontFaceCCW);
    node.ensureChild("scissorTestEnabled").setValue(block._scissorTestEnabled);
    node.ensureChild("depthTestEnabled").setValue(block._depthTestEnabled);
    node.ensureChild("depthWriteEnabled").setValue(block._depthWriteEnabled);

    node.ensureChild("stencilEnable").setValue(block._stencilEnabled);
    node.ensureChild("stencilFailOp").setText(TypeUtil::StencilOperationToString(block._stencilFailOp));
    node.ensureChild("stencilPassOp").setText(TypeUtil::StencilOperationToString(block._stencilPassOp));
    node.ensureChild("stencilZFailOp").setText(TypeUtil::StencilOperationToString(block._stencilZFailOp));
    node.ensureChild("stencilFunc").setText(TypeUtil::ComparisonFunctionToString(block._stencilFunc));
    node.ensureChild("stencilRef").setValue(block._stencilRef);
    node.ensureChild("stencilMask").setValue(block._stencilMask);
    node.ensureChild("stencilWriteMask").setValue(block._stencilWriteMask);
}

void LoadFromXML(const XML::Node& node, RenderStateBlock& blockInOut)
{
    const XML::Node colourWrite = node.child("colourWrite");
    blockInOut._colourWrite.b[0] = colourWrite.attribute("r", blockInOut._colourWrite.b[0] == 1) ? U8_ONE : U8_ZERO;
    blockInOut._colourWrite.b[1] = colourWrite.attribute("g", blockInOut._colourWrite.b[1] == 1) ? U8_ONE : U8_ZERO;
    blockInOut._colourWrite.b[2] = colourWrite.attribute("b", blockInOut._colourWrite.b[2] == 1) ? U8_ONE : U8_ZERO;
    blockInOut._colourWrite.b[3] = colourWrite.attribute("a", blockInOut._colourWrite.b[3] == 1) ? U8_ONE : U8_ZERO;
    blockInOut._zBias = node.child("zBias").value(blockInOut._zBias);
    blockInOut._zUnits = node.child("zUnits").value(blockInOut._zUnits);
    blockInOut._zFunc = TypeUtil::StringToComparisonFunction(string{ node.child("zFunc").textOr(TypeUtil::ComparisonFunctionToString( blockInOut._zFunc)) }.c_str());
    blockInOut._tessControlPoints = node.child("tessControlPoints").value(blockInOut._tessControlPoints);
    blockInOut._cullMode = TypeUtil::StringToCullMode(string{ node.child("cullMode").textOr(TypeUtil::CullModeToString(blockInOut._cullMode)) }.c_str());
    blockInOut._fillMode = TypeUtil::StringToFillMode(string{ node.child("fillMode").textOr(TypeUtil::FillModeToString(blockInOut._fillMode)) }.c_str());
    blockInOut._frontFaceCCW = node.child("frontFaceCCW").value(blockInOut._frontFaceCCW);
    blockInOut._scissorTestEnabled = node.child("scissorTestEnabled").value(blockInOut._scissorTestEnabled);
    blockInOut._depthTestEnabled = node.child("depthTestEnabled").value(blockInOut._depthTestEnabled);
    blockInOut._depthWriteEnabled = node.child("depthWriteEnabled").value(blockInOut._depthWriteEnabled);
    blockInOut._stencilEnabled = node.child("stencilEnable").value(blockInOut._stencilEnabled);
    blockInOut._stencilRef = node.child("stencilRef").value(blockInOut._stencilRef);
    blockInOut._stencilFailOp = TypeUtil::StringToStencilOperation(string{ node.child("stencilFailOp").textOr(TypeUtil::StencilOperationToString(blockInOut._stencilFailOp)) }.c_str());
    blockInOut._stencilZFailOp = TypeUtil::StringToStencilOperation(string{ node.child("stencilZFailOp").textOr(TypeUtil::StencilOperationToString(blockInOut._stencilZFailOp)) }.c_str());
    blockInOut._stencilPassOp = TypeUtil::StringToStencilOperation(string{ node.child("stencilPassOp").textOr(TypeUtil::StencilOperationToString(blockInOut._stencilPassOp)) }.c_str());
    blockInOut._stencilFunc = TypeUtil::StringToComparisonFunction(string{ node.child("stencilFunc").textOr(TypeUtil::ComparisonFunctionToString(blockInOut._stencilFunc)) }.c_str());
    blockInOut._stencilMask = node.child("stencilMask").value(blockInOut._stencilMask);
    blockInOut._stencilWriteMask = node.child("stencilWriteMask").value(blockInOut._stencilWriteMask);
}

};
