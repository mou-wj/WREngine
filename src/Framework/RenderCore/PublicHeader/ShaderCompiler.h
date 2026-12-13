#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <memory>
#include <set>
#include <map>
#include <mutex>
#include "Shader.h"
#include "RHIDefine.h"
#include "ShaderParameter.h"
#include "ShaderCore.h"
#include "HashHelper.hpp"

namespace spirv_cross {
    class Compiler;
}

namespace RenderCore{


    // ============================================================
    // Compile Flags
    // ============================================================

    enum class EShaderCompileFlags : uint32_t
    {
        None = 0,
        DebugInfo = 1 << 0,
        DisableOptimize = 1 << 1,
        WarningsAsError = 1 << 2,
    };

    inline EShaderCompileFlags operator|(EShaderCompileFlags a, EShaderCompileFlags b)
    {
        return static_cast<EShaderCompileFlags>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
    }


    // ============================================================
    // Shader Compile Input
    // ============================================================

    struct RENDERCORE_API ShaderCompileInput
    {
        // Virtual source path used for source lookup and diagnostics.
        std::string VirtualSourceFilePath;

        std::string EntryPoint = "main";

        RHI::ERHIShaderFrequency Frequency;
        RHI::ERHIShaderPlatform Platform;

        // Macro definitions, include paths and virtual includes.
        ShaderCompilerEnvironment Environment;

        std::string TargetProfile;     // Target profile, such as vs_6_6 or ps_6_6.
        EShaderCompileFlags Flags = EShaderCompileFlags::DebugInfo | EShaderCompileFlags::DisableOptimize;

        // Whether this compile belongs to a shader pipeline.
        bool bCompilingForPipeline = false;

        bool operator==(const ShaderCompileInput& other) const
        {
            return VirtualSourceFilePath == other.VirtualSourceFilePath &&
                EntryPoint == other.EntryPoint &&
                Frequency == other.Frequency &&
                Platform == other.Platform &&
                Environment == other.Environment &&
                TargetProfile == other.TargetProfile &&
                Flags == other.Flags &&
                bCompilingForPipeline == other.bCompilingForPipeline;
        }
    };

    // ============================================================
    // Hash for ShaderCompileInput
    // ============================================================

} // namespace RenderCore

namespace std
{
    template<>
    struct hash<RenderCore::ShaderCompileInput>
    {
        size_t operator()(const RenderCore::ShaderCompileInput& input) const
        {
            using namespace RenderCore;
            size_t seed = 0;

            HashCombine(seed, std::hash<std::string>()(input.VirtualSourceFilePath));
            HashCombine(seed, std::hash<std::string>()(input.EntryPoint));
            HashCombine(seed, std::hash<int>()(static_cast<int>(input.Frequency)));
            HashCombine(seed, std::hash<int>()(static_cast<int>(input.Platform)));
            HashCombine(seed, std::hash<std::string>()(input.TargetProfile));
            HashCombine(seed, std::hash<uint32_t>()(static_cast<uint32_t>(input.Flags)));
            HashCombine(seed, std::hash<int>()(input.bCompilingForPipeline ? 1 : 0));
            HashCombine(seed, input.Environment.bPreserveStorageImageFormats);

            for (const auto& m : input.Environment.Definitions)
            {
                HashCombine(seed, std::hash<std::string>()(m.first));
                HashCombine(seed, std::hash<std::string>()(m.second));
            }
            for (const auto& m : input.Environment.VirtualIncludes)
            {
                HashCombine(seed, std::hash<std::string>()(m.first));
                HashCombine(seed, std::hash<std::string>()(m.second));
            }
            for (const auto& path : input.Environment.IncludePaths)
            {
                HashCombine(seed, std::hash<std::string>()(path));
            }

            return seed;
        }
    };
}

namespace RenderCore
{

    // ============================================================
    // Shader Compilation Output
    // ============================================================

    struct RENDERCORE_API ShaderCompilationOutput
    {
        RHI::ERHIShaderPlatform Platform;

        bool bSuccess = false;
        std::string ErrorMessage;

        std::vector<char> PackedBinaryData;
        ShaderParameterAllocationMap ParameterMap;

#if defined(SHADER_DEBUG)
        std::string PreprocessedSource;
#endif

        // Source dependencies recorded for caching and diagnostics.
        std::vector<std::string> IncludedFiles;
    };

    struct ShaderCompileJob
    {
        ShaderType* Type = nullptr;
        uint32_t PermutationId = 0;
        ShaderCompileInput Input;
        ShaderSP Result;
        ConstructCompiledFuncType ConstructCompiled;
        std::string ErrorMessage;
    };

    // ============================================================
    // Shader Compiler
    // ============================================================

    class RENDERCORE_API ShaderCompiler
    {
    public:
            ShaderCompiler();
            ~ShaderCompiler();

            // Compile the shader described by ShaderCompileInput.
            static ShaderCompilationOutput Compile(const ShaderCompileInput& input);

            // Wait until the parameter headers have been registered in the shader VFS.
            static void GenerateShaderParameterMetaDataSF(const std::vector<const ShaderParametersMetadata*>& metadata);

            // Wait for all jobs to produce CPU shader instances. The caller initializes their RHI resources.
            static void CompileShaderJobs(std::vector<ShaderCompileJob>& jobs);

            /**
             * 生成 ShaderParameter 的结构体定义字符串，带全局缓存。
             * 规则：
             * 1. 基本类型（如 float2）生成同名结构体，内部填入对应参数。
             * 2. 资源类型（如 Texture）全部扁平化到最外层结构体。
             * 3. 内嵌结构体：
             *    - 若有资源，资源扁平化到外层，且递归生成 #include 声明。
             *    - 若仅有基本类型，则直接作为类型名成员。
             * 4. 结果缓存到全局 map，key 为参数结构体名。
             */
            static std::string GenerateOrGetShaderPrameterMetaDataSF(const ShaderParametersMetadata& root);

            static std::optional<std::string> GetFileContent(const std::string& path);
        private:
        static bool LoadShaderSource(const ShaderCompileInput& input, std::string& outSource);

        static bool PreprocessSource(
            const ShaderCompileInput& input,
            std::string& outSource,
            std::vector<std::string>& outIncludedFiles);

        static bool ExpandIncludes(
            const std::string& source,
            const ShaderCompilerEnvironment& env,
            std::string& outExpanded,
            std::vector<std::string>& outIncludedFiles,
            int depth = 0,
            std::set<std::string>* includeStack = nullptr,
            std::set<std::string>* includeFiles = nullptr);

        static void ApplyMacros(std::string& source, const std::map<std::string, std::string>& macros);

        static void CompileToSPIRV(
            const std::string& preprocessedSource,
            const ShaderCompileInput& input,
            ShaderCompilationOutput& out);

        static void CompileToDirectX(
            const std::string& preprocessedSource,
            const ShaderCompileInput& input,
            ShaderCompilationOutput& out);

        static void CompileToMetal(
            const std::string& preprocessedSource,
            const ShaderCompileInput& input,
            ShaderCompilationOutput& out);

        static void CompileToOpenGL(
            const std::string& preprocessedSource,
            const ShaderCompileInput& input,
            ShaderCompilationOutput& out);


    private:
        static void CompileHLSLToSPIRV(
            const std::string& preprocessedHLSLSource,
            const ShaderCompileInput& input,
            const std::vector<std::wstring>& compileParams,
            ShaderCompilationOutput& out,
            std::vector<uint32_t>& spirvOut);

        static void ReflectParameterMapFromSPIRV(spirv_cross::Compiler* compiler, ShaderParameterAllocationMap& out);

        static std::string m_ShaderSourceDirectory;
        int m_MaxIncludeDepth = 10;
    };


} // namespace RenderCore
