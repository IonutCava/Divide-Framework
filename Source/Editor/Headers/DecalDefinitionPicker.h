// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "Platform/File/Headers/ResourcePath.h"

namespace Divide
{
    class DecalComponent;

    /// One per editor scene. Picker callbacks refer to this object, never to individual list entries.
    class DecalDefinitionPicker final
    {
    public:
        void setFiles( std::span<const ResourcePath> files );

        void rescan();
        void sync( std::span<DecalComponent* const> components,
                   U64 generation );

    private:
        void bind( DecalComponent& component );
        [[nodiscard]] U32 indexOf( std::string_view name ) const noexcept;

        vector<Str<64>> _names;
        vector<ResourcePath> _files;
        U64 _componentsGeneration{ U64_MAX };
        bool _rescanRequested{ false };
    };
}
