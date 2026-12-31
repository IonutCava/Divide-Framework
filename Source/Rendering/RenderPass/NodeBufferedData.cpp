

#include "Headers/NodeBufferedData.h"


namespace Divide {
    size_t HashMaterialData(const NodeMaterialData& dataIn)
    {
        size_t tempHash = 9999991;
        
        Util::Hash_combine(tempHash, dataIn._albedo.r * 255,
                                     dataIn._albedo.g * 255,
                                     dataIn._albedo.b * 255,
                                     dataIn._albedo.a * 255);

        // Raw bits: emissive channels are unbounded linear HDR and must not overflow or merge after * 255 quantisation
        Util::Hash_combine(tempHash, std::bit_cast<U32>(dataIn._emissiveAndParallax.r),
                                     std::bit_cast<U32>(dataIn._emissiveAndParallax.g),
                                     std::bit_cast<U32>(dataIn._emissiveAndParallax.b),
                                     dataIn._emissiveAndParallax.w * 255);

        Util::Hash_combine(tempHash, dataIn._colourData.r * 255,
                                     dataIn._colourData.g * 255,
                                     dataIn._colourData.b * 255,
                                     dataIn._colourData.w * 255);

        Util::Hash_combine(tempHash, dataIn._data.x * 255,
                                     dataIn._data.y * 255,
                                     dataIn._data.z * 255,
                                     dataIn._data.w * 255); 
        
        Util::Hash_combine(tempHash, dataIn._textureOperations.x * 255,
                                     dataIn._textureOperations.y * 255,
                                     dataIn._textureOperations.z * 255,
                                     dataIn._textureOperations.w * 255);

        // Raw bits: normal scale, occlusion strength and alpha cutoff are unbounded and must not merge after quantisation
        Util::Hash_combine(tempHash, std::bit_cast<U32>(dataIn._factors.x),
                                     std::bit_cast<U32>(dataIn._factors.y),
                                     std::bit_cast<U32>(dataIn._factors.z),
                                     std::bit_cast<U32>(dataIn._factors.w));

        return tempHash;
    }

} //namespace Divide
