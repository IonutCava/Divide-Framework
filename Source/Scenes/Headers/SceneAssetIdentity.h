// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SCENE_ASSET_IDENTITY_H_
#define DVD_SCENE_ASSET_IDENTITY_H_

#include "Core/Headers/StringHelper.h"
#include "Core/Resources/Headers/Resource.h"
#include "Platform/File/Headers/FileManagement.h"

namespace Divide
{
    [[nodiscard]] constexpr U64 XMLChildLoadPath( const U64 parentLoadPath, const U32 childIndex ) noexcept
    {
        return ((parentLoadPath == 0u ? val_64_const : parentLoadPath) ^ (to_U64( childIndex ) + 1u)) * prime_64_const;
    }

    template<typename T>
    [[nodiscard]] ResourceDescriptor<T> XMLPrimitiveDescriptor( const std::string_view nodeName, const char* modelName,
                                                                const I64 sceneGUID, const U64 xmlLoadPath )
    {
        // Each placement rewrites geometry during XML load. The resource name also keys its material.
        ResourceDescriptor<T> item( Util::StringFormat( "{}_primitive_{}_{:016x}", nodeName, sceneGUID, xmlLoadPath ) );
        item.assetName( modelName );
        return item;
    }

    /// modelPath is relative to Paths::g_modelsLocation. Every node that shows the same file shares one resource
    template<typename T>
    [[nodiscard]] ResourceDescriptor<T> XMLModelDescriptor( const std::string_view modelPath )
    {
        ResourceDescriptor<T> item( modelPath );
        item.assetLocation( Paths::g_modelsLocation );
        item.assetName( modelPath );
        item.flag( true );
        return item;
    }
}

#endif //DVD_SCENE_ASSET_IDENTITY_H_
