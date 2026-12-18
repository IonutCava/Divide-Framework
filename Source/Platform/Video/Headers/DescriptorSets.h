/*
Copyright (c) 2018-2026 DIVIDE-Studio
Copyright (c) 2009-2026 Ionut Cava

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
#ifndef DVD_DESCRIPTOR_SETS_H_
#define DVD_DESCRIPTOR_SETS_H_

#include "DescriptorSetsFwd.h"
#include "Platform/Video/Buffers/Headers/BufferRange.h"
#include "Platform/Video/Textures/Headers/SamplerDescriptor.h"

namespace Divide
{
    struct ImageSubRange
    {
        SubRange _mipLevels{};
        SubRange _layerRange{};

        bool operator==( const ImageSubRange& ) const = default;
    };

    struct ImageViewDescriptor
    {
        U8 _msaaSamples{ 0u };
        GFXDataFormat _dataType{ GFXDataFormat::COUNT };
        GFXImageFormat _baseFormat{ GFXImageFormat::COUNT };
        GFXImagePacking _packing{ GFXImagePacking::COUNT };

        bool operator==( const ImageViewDescriptor& ) const = default;
    };

    struct ImageView
    {
        static constexpr size_t INVALID_VIEW_HASH = std::numeric_limits<size_t>::max();

        ImageViewDescriptor _descriptor{};
        const Texture* _srcTexture{ nullptr };
        ImageSubRange _subRange{};

        TextureType _targetType{ TextureType::COUNT };

        bool operator==( const ImageView& other ) const noexcept;
        bool operator!=( const ImageView& other ) const noexcept;
    };

    [[nodiscard]] TextureType TargetType(const ImageView& imageView) noexcept;

    struct DescriptorCombinedImageSampler
    {
        ImageView _image{};
        SamplerDescriptor _sampler{};

        size_t _samplerHash{SamplerDescriptor::INVALID_SAMPLER_HASH};
        size_t _imageHash{ImageView::INVALID_VIEW_HASH};

        bool operator==(const DescriptorCombinedImageSampler&) const noexcept = default;
    };

    struct DescriptorImageView
    {
        ImageView _image{};
        ImageUsage _usage{ImageUsage::COUNT};

        bool operator==( const DescriptorImageView& ) const noexcept = default;
    };

    struct ShaderBufferEntry
    {
        ShaderBuffer* _buffer{ nullptr };
        BufferRange<> _range{};
        U16 _queueReadIndex{0u};
    };

    struct DescriptorSetBindingData
    {
        union
        {
            ShaderBufferEntry _buffer;
            DescriptorCombinedImageSampler _sampledImage;
            DescriptorImageView _imageView;
        };

        DescriptorSetBindingType _type{ DescriptorSetBindingType::COUNT };

        bool operator==( const DescriptorSetBindingData& rhs ) const noexcept;
        bool operator!=( const DescriptorSetBindingData& rhs ) const noexcept;
    };

    struct DescriptorSetBinding
    {
        DescriptorSetBindingData _data{};
        U16 _shaderStageVisibility{ to_base( ShaderStageVisibility::COUNT ) };
        U8 _slot{ 0u };

        bool operator==( const DescriptorSetBinding& ) const = default;
    };

    struct DescriptorSet
    {
        std::array<DescriptorSetBinding, MAX_BINDINGS_PER_DESCRIPTOR_SET> _bindings;
        U8 _bindingCount{ 0u };

        bool operator==( const DescriptorSet& ) const = default;
    };

    class ResourceBindingHandle;
    namespace Attorney { class ResourceBindingSetHandle; }

    struct ResourceBindingSet
    {
        ResourceBindingSet( const DescriptorSet& bindings, std::span<const Handle<Texture>> textures );
        ~ResourceBindingSet();
        ResourceBindingSet( const ResourceBindingSet& ) = delete;
        ResourceBindingSet& operator=( const ResourceBindingSet& ) = delete;

        const DescriptorSet _bindings;
        const U64 _revision;

    private:
        friend class Attorney::ResourceBindingSetHandle;
        std::array<Handle<Texture>, MAX_BINDINGS_PER_DESCRIPTOR_SET> _textures{};
        U8 _textureCount{ 0u };
        mutable std::atomic<U32> _refCount{ 1u };
    };

    namespace Attorney
    {
        class ResourceBindingSetHandle
        {
            static void Retain( const ResourceBindingSet* set ) noexcept;
            static void Release( const ResourceBindingSet* set ) noexcept;
            [[nodiscard]] static U32 UseCount( const ResourceBindingSet* set ) noexcept;

            friend class Divide::ResourceBindingHandle;
        };
    }

    class ResourceBindingHandle
    {
    public:
        ResourceBindingHandle() noexcept = default;
        ResourceBindingHandle( std::nullptr_t ) noexcept {}
        ResourceBindingHandle( const ResourceBindingHandle& other ) noexcept;
        ResourceBindingHandle( ResourceBindingHandle&& other ) noexcept;
        ResourceBindingHandle& operator=( const ResourceBindingHandle& other ) noexcept;
        ResourceBindingHandle& operator=( ResourceBindingHandle&& other ) noexcept;
        ~ResourceBindingHandle();

        void reset() noexcept;
        [[nodiscard]] const ResourceBindingSet* get() const noexcept { return _set; }
        [[nodiscard]] const ResourceBindingSet* operator->() const noexcept { return _set; }
        [[nodiscard]] const ResourceBindingSet& operator*() const noexcept { return *_set; }
        [[nodiscard]] explicit operator bool() const noexcept { return _set != nullptr; }
        [[nodiscard]] U32 use_count() const noexcept;

        friend bool operator==( const ResourceBindingHandle& lhs, const ResourceBindingHandle& rhs ) noexcept { return lhs._set == rhs._set; }
        friend bool operator==( const ResourceBindingHandle& lhs, std::nullptr_t ) noexcept { return lhs._set == nullptr; }

    private:
        friend ResourceBindingHandle CreateResourceBindings( const DescriptorSet&, std::span<const Handle<Texture>> );
        struct AdoptTag {};
        ResourceBindingHandle( const ResourceBindingSet* adopted, AdoptTag ) noexcept : _set( adopted ) {}
        const ResourceBindingSet* _set{ nullptr };
    };
    static_assert( sizeof( ResourceBindingHandle ) == sizeof( void* ) );
    struct ResourceBindingStorageStats
    {
        U64 _published{ 0u }, _live{ 0u };
    };
    [[nodiscard]] ResourceBindingStorageStats GetResourceBindingStorageStats() noexcept;
    // Publication takes a pool slot; handles share the record through an intrusive count.
    [[nodiscard]] ResourceBindingHandle CreateResourceBindings( const DescriptorSet& bindings,
                                                               std::span<const Handle<Texture>> textures );
    [[nodiscard]] DescriptorSet ComposeResourceBindings( const ResourceBindingHandle& base, const DescriptorSet& overrides );
    [[nodiscard]] bool EqualActiveBindings( const DescriptorSet& lhs, const DescriptorSet& rhs ) noexcept;

    // The composed binding for each slot (overrides win over the base), without copying the bindings.
    using ComposedBindingSlots = std::array<const DescriptorSetBinding*, MAX_BINDINGS_PER_DESCRIPTOR_SET>;
    // Completes the std::array specialization before its use as a return type (MSVC C4686).
    static_assert( sizeof( ComposedBindingSlots ) > 0u );
    [[nodiscard]] ComposedBindingSlots ComposeResourceBindingSlots( const ResourceBindingHandle& base, const DescriptorSet& overrides ) noexcept;
    // Same result as comparing ComposeResourceBindings() of both sides slot by slot, independent of binding order.
    [[nodiscard]] bool EqualComposedBindings( const ResourceBindingHandle& lhsBase, const DescriptorSet& lhsOverrides,
                                              const ResourceBindingHandle& rhsBase, const DescriptorSet& rhsOverrides ) noexcept;

    void Set( DescriptorSetBindingData& dataInOut, ShaderBuffer* buffer ) noexcept;
    void Set( DescriptorSetBindingData& dataInOut, ShaderBuffer* buffer, BufferRange<> range ) noexcept;
    /// Binds the specified buffer range as the source of indirect draw/dispatch arguments (not visible to shaders)
    void SetIndirectBuffer( DescriptorSetBindingData& dataInOut, ShaderBuffer* buffer, BufferRange<> range ) noexcept;
    void Set( DescriptorSetBindingData& dataInOut, const DescriptorImageView& view ) noexcept;
    void Set( DescriptorSetBindingData& dataInOut, const ImageView& view, ImageUsage usage) noexcept;
    void Set( DescriptorSetBindingData& dataInOut, const ImageView& view, SamplerDescriptor sampler ) noexcept;

    // Standalone sets are PER_DRAW sets (material textures, bone and instance buffers, shader uniforms).
    // Bind commands use the AddBinding overload in Commands.inl, which takes a slot from any set.
    [[nodiscard]] DescriptorSetBinding& AddBinding( DescriptorSet& setInOut, PerDrawSlot slot, U16 stageVisibilityMask );
    [[nodiscard]] DescriptorSetBinding& AddBinding( DescriptorSet& setInOut, PerDrawSlot slot, ShaderStageVisibility stageVisibility );
    /// For slot indices that come from shader reflection or runtime data. Asserts the index is a valid PER_DRAW slot.
    [[nodiscard]] PerDrawSlot ToPerDrawSlot( U8 slot ) noexcept;

    bool operator==( const ShaderBufferEntry& lhs, const ShaderBufferEntry& rhs ) noexcept;
    bool operator!=( const ShaderBufferEntry& lhs, const ShaderBufferEntry& rhs ) noexcept;

    [[nodiscard]] bool IsSet( const DescriptorSetBindingData& data ) noexcept;

    template<typename T>
    [[nodiscard]] T& As( DescriptorSetBindingData& data ) noexcept;
    template<typename T>
    [[nodiscard]] const T& As( const DescriptorSetBindingData& data ) noexcept;

    [[nodiscard]] size_t GetHash( const ImageViewDescriptor& descriptor ) noexcept;
    [[nodiscard]] size_t GetHash( const ImageView& imageView ) noexcept;

}; //namespace Divide

#endif //DVD_DESCRIPTOR_SETS_H_

#include "DescriptorSets.inl"
