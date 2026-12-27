// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/vkShaderProgram.h"

#include "Platform/Headers/PlatformRuntime.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/VKWrapper.h"
#include "Platform/Video/Shaders/Headers/GLSLToSPIRV.h"

#include "Utility/Headers/Localization.h"

namespace Divide {

    vkShader::vkShader(GFXDevice& context, const std::string_view name, const U32 generation)
        : ShaderModule(context, name, generation)
    {
    }

    vkShader::~vkShader()
    {
        reset();
    }
    
    void vkShader::reset()
    {
        if (_handle != VK_NULL_HANDLE)
        {
            VK_API::RetireShaderModule( _handle );
            _handle = VK_NULL_HANDLE;
            _createInfo = {};
        }
    }

    vkShaderEntry vkShader::LoadShader(GFXDevice& context,
                                       vkShaderProgram* parent,
                                       const U32 targetGeneration,
                                       ShaderProgram::LoadData& data)
    {

        vkShaderEntry ret
        {
            ._fileHash = _ID( data._shaderName.c_str() ),
            ._generation = targetGeneration
        };
        {
            const auto isUpToDate = [&ret]( const ShaderModule_uptr& shader )
            {
                return shader != nullptr && shader->generation() >= ret._generation;
            };

            {
                SharedLock<SharedMutex> r_lock( ShaderModule::s_shaderNameLock );
                const auto it = s_shaderNameMap.find( ret._fileHash );
                if ( it != s_shaderNameMap.cend() && isUpToDate( it->second ) )
                {
                    ret._shader = static_cast<vkShader*>( it->second.get() );
                    ret._shader->registerParent( parent );
                }
            }

            if ( ret._shader == nullptr )
            {
                // The SPIR-V scan and vkCreateShaderModule run outside the registry lock so independent modules are created concurrently.
                // Two threads that miss on the same module each create one; the first to register wins and the other is destroyed.
                auto candidate = std::make_unique<vkShader>( context, data._shaderName, ret._generation );
                DIVIDE_EXPECTED_CALL( candidate->load( data ) );

                LockGuard<SharedMutex> w_lock( ShaderModule::s_shaderNameLock );
                ShaderModule_uptr& shader_ptr = s_shaderNameMap[ret._fileHash];
                if ( !isUpToDate( shader_ptr ) )
                {
                    RetireLocked( shader_ptr );
                    shader_ptr = MOV( candidate );
                }
                ret._shader = static_cast<vkShader*>( shader_ptr.get() );
                ret._shader->registerParent( parent );
            }
        }

        return ret;
    }

    bool vkShader::load(const ShaderProgram::LoadData& data)
    {
        _valid = false;
        _multiDrawCompatible = false;

        reset();

        _stageMask = VK_SHADER_STAGE_FLAG_BITS_MAX_ENUM;
        if (data._type != ShaderType::COUNT)
        {

            DIVIDE_ASSERT(_handle == VK_NULL_HANDLE);

            DIVIDE_ASSERT(!data._sourceCodeSpirV.empty());

            bool usesDrawIndex = false;
            if ( !SpirvHelper::UsesDrawIndex( data._sourceCodeSpirV, usesDrawIndex ) )
            {
                Console::errorfn( "Invalid SPIR-V instruction stream for Vulkan shader '{}'", name().c_str() );
                return false;
            }
            _multiDrawCompatible = !usesDrawIndex;

            const VkShaderModuleCreateInfo createInfo = vk::shaderModuleCreateInfo(data._sourceCodeSpirV.size() * sizeof(SpvWord), data._sourceCodeSpirV.data());

            VK_CHECK(vkCreateShaderModule(VK_API::GetStateTracker()._device->getVKDevice(), &createInfo, nullptr, &_handle));

            Debug::SetObjectName( VK_API::GetStateTracker()._device->getVKDevice(), (uint64_t)_handle, VK_OBJECT_TYPE_SHADER_MODULE, name().c_str());

            _createInfo = vk::pipelineShaderStageCreateInfo(vkShaderStageTable[to_base(data._type)], _handle);
            _stageMask = vkShaderStageTable[to_base(data._type)];
        }

        if (_stageMask == VK_SHADER_STAGE_FLAG_BITS_MAX_ENUM)
        {
            Console::errorfn(LOCALE_STR("ERROR_GLSL_NOT_FOUND"), name().c_str());
            return false;
        }

        return true;
    }

    vkShaderProgram::vkShaderProgram( PlatformContext& context, const ResourceDescriptor<ShaderProgram>& descriptor )
        : ShaderProgram(context, descriptor)
    {
    }

    vkShaderProgram::~vkShaderProgram()
    {
        clearShaderStages();
    }

    void vkShaderProgram::clearShaderStages()
    {
        for ( vkShaderEntry& shader : _shaderStage )
        {
            shader._shader->deregisterParent(this);
        }

        _shaderStage.clear();
    }

    bool vkShaderProgram::unload()
    {
        clearShaderStages();
        return ShaderProgram::unload();
    }

    const vkShaderProgram::vkShaders& vkShaderProgram::shaderStages() const noexcept
    {
        return _shaderStage;
    }
    
    VkShaderStageFlags vkShaderProgram::stageMask() const noexcept
    {
        VkShaderStageFlags ret{};
        for (const vkShaderEntry& shader : _shaderStage)
        {
            ret |= shader._shader->stageMask();
        }
        return ret;
    }

    bool vkShaderProgram::loadInternal(hashMap<U64, PerFileShaderData>& fileData, bool overwrite)
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if (ShaderProgram::loadInternal(fileData, overwrite))
        {
            // Pipelines can only exist for a program that already had stages, so a first load has nothing to invalidate.
            const bool hadStages = !_shaderStage.empty();
            for (auto& [fileHash, loadDataPerFile] : fileData)
            {
                DIVIDE_ASSERT(!loadDataPerFile._modules.empty());

                for (auto& loadData : loadDataPerFile._loadData)
                {
                    if (loadData._type == ShaderType::COUNT)
                    {
                        continue;
                    }

                    bool found = false;
                    U32 targetGeneration = 0u;
                    for ( vkShaderEntry& stage : _shaderStage )
                    {
                        if ( stage._fileHash == _ID( loadData._shaderName.c_str() ) )
                        {
                            targetGeneration = overwrite ? stage._generation + 1u : stage._generation;
                            vkShader* const previousShader = stage._shader;
                            stage = vkShader::LoadShader( _context, this, targetGeneration, loadData );
                            if ( stage._shader != previousShader )
                            {
                                previousShader->deregisterParent( this );
                            }
                            found = true;
                            break;
                        }
                    }
                    if ( !found )
                    {
                        _shaderStage.push_back( vkShader::LoadShader( _context, this, targetGeneration, loadData ) );
                    }
                }
  
            }

            if ( !_shaderStage.empty() )
            {
                if ( hadStages )
                {
                    VK_API::OnShaderReloaded( getGUID() );
                }
                return true;
            }
        }

        return false;
    }

}; //namespace Divide
