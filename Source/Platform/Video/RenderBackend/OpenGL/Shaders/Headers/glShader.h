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
#ifndef GL_SHADER_H
#define GL_SHADER_H

#include "Platform/Video/RenderBackend/OpenGL/Headers/glResources.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

namespace Divide {

enum class ShaderResult : U8;

struct PushConstantsStruct;

class glShader;
class glShaderProgram;

/// How much of the SPIR-V shader input path (GL_ARB_gl_spirv) the active driver handles correctly
enum class GLSPIRVSupport : U8
{
    /// Not probed, not advertised, or the probe program failed: every program is compiled from GLSL
    NONE = 0,
    /// The driver resolves every SPIR-V sampler against the GL_TEXTURE_2D target of its texture unit
    SAMPLER_2D_ONLY,
    FULL,
    COUNT
};

namespace Names
{
    static constexpr const char* glSPIRVSupport[] = {
        "NONE", "SAMPLER_2D_ONLY", "FULL", "UNKNOWN"
    };
};

static_assert( std::size( Names::glSPIRVSupport ) == to_base( GLSPIRVSupport::COUNT ) + 1u, "GLSPIRVSupport name table mismatch" );

struct glShaderEntry
{
    glShader* _shader{ nullptr };
    U64 _fileHash{ 0u };
    U32 _generation{ 0u };
};


/// glShader represents one of a program's rendering stages (vertex, geometry, fragment, etc)
/// It can be used simultaneously in multiple programs/pipelines
class glShader final : public ShaderModule
{
   public:
    /// The shader's name is the period-separated list of properties, type is
    /// the render stage this shader is used for
    explicit glShader(GFXDevice& context, const std::string_view name, const U32 generation);
    ~glShader() override;

    /// programBinary is the cached program binary file for binaryKey, when one could be read
    [[nodiscard]] bool load(const ShaderProgram::ShaderLoadData& data, U64 binaryKey, vector<Byte>&& programBinary);

    /// Add or refresh a shader from the cache
    [[nodiscard]] static glShaderEntry LoadShader(GFXDevice& context,
                                                  glShaderProgram* parent,
                                                  const std::string_view name,
                                                  U32 targetGeneration,
                                                  ShaderProgram::ShaderLoadData& data);

    /// Render thread only, with the context current and before the state tracker owns any binding.
    /// Runs a SPIR-V compute program against known textures and records what the driver got right.
    static void ProbeSPIRVSupport();
    [[nodiscard]] static GLSPIRVSupport SPIRVSupport() noexcept;
    /// One answer for all the stages of a program: GL cannot link SPIR-V and GLSL shaders together
    [[nodiscard]] static bool UsesSPIRVInput( GLSPIRVSupport support, bool requested, const ShaderProgram::ShaderLoadData& stages ) noexcept;

    /// Render thread, at start-up: with a driver that compiles in parallel, loaded programs are compiled before their first bind
    static void EnableEarlyCompiles( bool state ) noexcept;
    /// Render thread, with the context current: hands loaded programs to the driver's compiler threads until the budget is spent
    static void SubmitEarlyCompiles( const Configuration& config, U64 budgetUS );

    struct StageCoverage
    {
        gl46core::UseProgramStageMask _linked{ gl46core::UseProgramStageMask::GL_NONE_BIT };
        gl46core::UseProgramStageMask _missing{ gl46core::UseProgramStageMask::GL_NONE_BIT };

        Reflection::PushConstantsState _pushConstants{ Reflection::PushConstantsState::NOT_CHECKED };

        [[nodiscard]] bool complete() const noexcept { return _missing == gl46core::UseProgramStageMask::GL_NONE_BIT; }
    };

    [[nodiscard]] static StageCoverage LinkedStages( const ShaderProgram::ShaderLoadData& stages ) noexcept;
    [[nodiscard]] static U64 ProgramBinaryKey( U64 driverInputKey ) noexcept;

    PROPERTY_R_IW( gl46core::UseProgramStageMask, stageMask, gl46core::UseProgramStageMask::GL_NONE_BIT);
    PROPERTY_R_IW( gl46core::GLuint, handle, GL_NULL_HANDLE);

   private:
    friend class glShaderProgram;
    [[nodiscard]] ShaderResult uploadToGPU(const Configuration& config);
    /// Compiles, attaches and links every stage without asking for a status, so the driver works on them while the render
    /// thread continues. uploadToGPU collects the result. False if there is nothing to submit.
    bool submitCompile( const Configuration& config );
    void reportCompileFailure( gl46core::GLuint shader, ShaderType type ) const;
    /// Moves a background link one step without waiting for the driver: submit, poll, then collect.
    /// Without parallel compile, or with a cached binary, the upload runs here.
    /// compiledOut: this call compiled from source.
    [[nodiscard]] ShaderResult advancePrelink( const Configuration& config,
                                               bool                 parallel,
                                               bool&                compiledOut );
    /// True if the next upload starts work: nothing linked, submitted or failed for this generation
    [[nodiscard]] bool needsUpload() const noexcept;

    void onParentValidation();

    void uploadPushConstants(const PushConstantsStruct& pushConstants);

    [[nodiscard]] bool restoreProgramBinary();
    void saveProgramBinary() const;

  private:


    /// The stages to compile, released once the program has linked
    ShaderProgram::ShaderLoadData _loadData;
    /// The stages attached to the program. A submitted program holds one per stage, in _loadData order.
    fixed_vector<gl46core::GLuint, to_base( ShaderType::COUNT ), false> _shaderIDs;
    /// The cached program binary file, released by the first upload
    vector<Byte> _programBinary;
    /// Versioned OpenGL binary key. Zero disables caching.
    U64 _binaryKey{ 0u };
    /// Time submitCompile spent handing the stages to the driver
    D64 _submitDurationUS{ 0.0 };
    /// When submitCompile started handing the stages to the driver
    D64 _submitStartUS{ 0.0 };
    StageCoverage _coverage{};
    bool _linked = false;
    /// submitCompile ran: uploadToGPU only collects the result
    bool _compileSubmitted = false;
    /// Compile or link failed for this generation. Later binds return Failed without compiling again.
    bool _uploadFailed = false;
    /// The last uploadToGPU compiled from source instead of collecting a submission or restoring a binary
    bool _uploadCompiled = false;
};

};  // namespace Divide

#endif //GL_SHADER_H
