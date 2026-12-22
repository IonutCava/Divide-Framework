/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_UTILITY_IMAGETOOLS_FWD_H
#define DVD_UTILITY_IMAGETOOLS_FWD_H

namespace Divide
{
    namespace ImageTools
    {

        void OnStartup(bool upperLeftOrigin);

        [[nodiscard]] bool UseUpperLeftOrigin() noexcept;

        enum class MipMapFilter : U8
        {
            BOX,
            TRIANGLE,
            KAISER,
            COUNT
        };

        enum class ImageOutputFormat : U8 
        {
            BC1,
            BC1a,
            BC2,
            BC3,
            BC4,
            BC5,
            BC6,
            BC7,
            BC3_RGBM, //Not supported
            AUTO,  // BC7
            UNCOMPRESSED, // As authored, at the source's precision. No block compression
            COUNT
        };

        struct ImportOptions
        {
            /// The alpha test cutoff whose coverage the mip levels of an alpha-transparent texture keep
            F32 _alphaCutoff{Config::ALPHA_DISCARD_THRESHOLD};
            bool _waitForDDSConversion{false}; ///<If false, we will load the src image and convert to DDS in the background. If true, we will wait for the conversion first and load that instead
            bool _skipMipMaps{false};
            bool _isNormalMap{false};
            bool _fastCompression{false};
            bool _outputSRGB{false};
            bool _alphaChannelTransparency{true}; ///< If false, the alpha channel represents arbitrary data (e.g. in splatmaps)
            bool _applyImageOrigin{true}; ///< If false, the file's row order is kept whatever the renderer's image origin is, for data that is not an image (e.g. volume slices stored in a strip)
            MipMapFilter _mipFilter{MipMapFilter::KAISER};
            ImageOutputFormat _outputFormat{ImageOutputFormat::AUTO};
        };

        FWD_DECLARE_MANAGED_STRUCT(LayerData);

        enum class SaveImageFormat : U8
        {
            PNG,
            BMP,
            TGA,
            JPG,
            COUNT
        };

        /// Encodes 8 bits per component RGB/RGBA pixels, bottom row first, as an RGB PNG file in memory. Safe to call from several threads.
        [[nodiscard]] bool EncodePNG( U16 width, U16 height, U8 numberOfComponents, U8 bytesPerPixel, bool sourceIsBGR, const Byte* imageData, vector<Byte>& pngOut );
        /// Save an image to file of the desired format. Only R/RG/RGB/RGBA 8 bits per pixel data is supported as input data.
        bool SaveImage(const ResourcePath& filename, U16 width, U16 height, U8 numberOfComponents, U8 bytesPerPixel, const bool sourceIsBGR, const Byte* imageData, SaveImageFormat format);
        /// Save an HDR image to file of the desired format.
        bool SaveImageHDR(const ResourcePath& filename, U16 width, U16 height, U8 numberOfComponents, U8 bytesPerPixel, const bool sourceIsBGR, const F32* imageData);

#if defined(ENABLE_UNIT_TESTING)
        /// Bytes copied by full source-image reads during loadFromFile (not cache/DDS reads)
        void ResetSourceWholeFileReadBytes() noexcept;
        [[nodiscard]] size_t SourceWholeFileReadBytes() noexcept;
#endif

    } //namespace ImageTools
} //namespace Divide

#endif //DVD_UTILITY_IMAGETOOLS_FWD_H
