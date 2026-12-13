#include "ShaderCompiler.h"
#include <fstream>
#include <sstream>
#include <filesystem>
#include <regex>
#include <algorithm>
#include <atomic>
#include <wrl/client.h>
#include <stack>
#include <string>
#include <shared_mutex>
#include <thread>
#include <unordered_set>
#include <d3d12shader.h>

// Include platform-specific compilation libraries
// For DXC (DirectX Shader Compiler)
// #include <dxcapi.h>

// For glslang
#include "spirv_cross.hpp"
#include "spirv_hlsl.hpp"

#include "dxc/dxcapi.h"
#include "PathInfo.h"
#include "ShaderCompiledDataPacker.h"
#include "Log.h"
#include "TaskPool.h"

namespace RenderCore {

    namespace
    {
        std::mutex ShaderDumpMutex;

        constexpr size_t ShaderTaskBatchSize = 10;

        template<typename Work>
        void RunShaderTaskBatches(size_t count, Work work)
        {
            if (count == 0)
            {
                return;
            }

            const size_t batchCount = (count + ShaderTaskBatchSize - 1) / ShaderTaskBatchSize;
            const size_t workerCount = std::min<size_t>(batchCount, std::max(1u, std::thread::hardware_concurrency()));
            Core::TaskPool pool(workerCount);
            std::vector<Core::TaskHandle> tasks;
            tasks.reserve(batchCount);
            for (size_t begin = 0; begin < count; begin += ShaderTaskBatchSize)
            {
                const size_t end = std::min(begin + ShaderTaskBatchSize, count);
                tasks.push_back(pool.AddTask([work, begin, end]
                {
                    for (size_t index = begin; index < end; ++index)
                    {
                        work(index);
                    }
                }));
            }
            for (const auto& task : tasks)
            {
                task.Future.get();
            }
        }

        std::string GetPathFileNameWithoutSuffix(const std::string& path)
        {
            auto fileName = std::filesystem::path(path).filename().string();
            auto pos = fileName.find_last_of('.');
			if (pos != std::string::npos)
			{
				return fileName.substr(0, pos);
			}
            return fileName;
        }
        std::wstring ToWide(const std::string& text)
        {
            return std::wstring(text.begin(), text.end());
        }

        std::string NormalizePath(const std::string& path)
        {
            std::string result = path;
            std::replace(result.begin(), result.end(), '\\', '/');
            while (result.starts_with("./"))
            {
                result.erase(0, 1);
            }
            return result;
        }

        std::string PathStem(const std::string& path)
        {
			auto pos = path.find_last_of("/");
            if (pos != std::string::npos) {
                return path.substr(0,pos);
            }
            return "";
        }

        bool ReadTextFile(const std::string& filePath, std::string& outText)
        {
            std::ifstream file(filePath, std::ios::in | std::ios::binary);
            if (!file.is_open())
            {
                return false;
            }

            std::ostringstream ss;
            ss << file.rdbuf();
            outText = ss.str();
            return true;
        }

        template<class Reflection, class Description>
        bool ReflectParameterMapFromDXIL(Reflection* reflection, ShaderParameterAllocationMap& out)
        {
            if (!reflection)
            {
                return false;
            }

            Description shaderDesc{};
            if (FAILED(reflection->GetDesc(&shaderDesc)))
            {
                return false;
            }

            for (UINT resourceIndex = 0; resourceIndex < shaderDesc.BoundResources; ++resourceIndex)
            {
                D3D12_SHADER_INPUT_BIND_DESC binding{};
                if (FAILED(reflection->GetResourceBindingDesc(resourceIndex, &binding)))
                {
                    return false;
                }

                const auto bufferIndex = static_cast<uint16_t>(binding.Space);
                const auto baseIndex = static_cast<uint16_t>(binding.BindPoint);
                const auto bindingCount = static_cast<uint16_t>(binding.BindCount);

                switch (binding.Type)
                {
                case D3D_SIT_CBUFFER:
                {
                    ID3D12ShaderReflectionConstantBuffer* constantBuffer =
                        reflection->GetConstantBufferByName(binding.Name);
                    D3D12_SHADER_BUFFER_DESC bufferDesc{};
                    if (!constantBuffer || FAILED(constantBuffer->GetDesc(&bufferDesc)))
                    {
                        return false;
                    }

                    const std::string bufferName = binding.Name;
                    const bool isLooseDataBlock = bufferName.find("$Global") != std::string::npos;
                    out.AddParameterAllocation(
                        bufferName,
                        bufferIndex,
                        baseIndex,
                        static_cast<uint16_t>(bufferDesc.Size),
                        EShaderParameterType::UniformBuffer);

                    for (UINT variableIndex = 0; variableIndex < bufferDesc.Variables; ++variableIndex)
                    {
                        ID3D12ShaderReflectionVariable* variable = constantBuffer->GetVariableByIndex(variableIndex);
                        D3D12_SHADER_VARIABLE_DESC variableDesc{};
                        if (!variable || FAILED(variable->GetDesc(&variableDesc)))
                        {
                            return false;
                        }

                        out.AddParameterAllocation(
                            variableDesc.Name,
                            baseIndex,
                            static_cast<uint16_t>(variableDesc.StartOffset),
                            static_cast<uint16_t>(variableDesc.Size),
                            isLooseDataBlock
                                ? EShaderParameterType::LooseData
                                : EShaderParameterType::UniformBuffer);
                    }
                    break;
                }
                case D3D_SIT_SAMPLER:
                    out.AddParameterAllocation(binding.Name, bufferIndex, baseIndex, bindingCount, EShaderParameterType::Sampler);
                    break;
                case D3D_SIT_TEXTURE:
                case D3D_SIT_TBUFFER:
                case D3D_SIT_STRUCTURED:
                case D3D_SIT_BYTEADDRESS:
                    out.AddParameterAllocation(binding.Name, bufferIndex, baseIndex, bindingCount, EShaderParameterType::SRV);
                    break;
                case D3D_SIT_UAV_RWTYPED:
                case D3D_SIT_UAV_RWSTRUCTURED:
                case D3D_SIT_UAV_RWBYTEADDRESS:
                case D3D_SIT_UAV_APPEND_STRUCTURED:
                case D3D_SIT_UAV_CONSUME_STRUCTURED:
                case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                    out.AddParameterAllocation(binding.Name, bufferIndex, baseIndex, bindingCount, EShaderParameterType::UAV);
                    break;
                case D3D_SIT_RTACCELERATIONSTRUCTURE:
                    out.AddParameterAllocation(binding.Name, bufferIndex, baseIndex, bindingCount, EShaderParameterType::AccelerationStructure);
                    break;
                default:
                    break;
                }
            }

            return true;
        }
    }

    class ShaderVirtualFileSystem {
    public:
        // 1. 注册虚拟文件（例如由 Generator 生成的参数代码）
        std::string RegisterVirtualFile(const std::string& virtualPath, std::string content)
        {
            const std::unique_lock lock(m_Mutex);
            return m_VirtualFiles.try_emplace(virtualPath, std::move(content)).first->second;
        }

        // 2. 注册物理路径映射（将 /Engine/ 映射到磁盘实际路径）
        void RegisterMountPoint(const std::string& virtualDir, const std::string& physicalDir) {
            const std::unique_lock lock(m_Mutex);
            m_MountPoints[virtualDir] = physicalDir;
        }

        // 3. 核心接口：获取文件内容（供编译器后端调用）
        std::optional<std::string> GetFileContent(const std::string& path) const {
            const std::shared_lock lock(m_Mutex);
            // A. 先检查是否是内存中的虚拟文件
            auto it = m_VirtualFiles.find(path);
            if (it != m_VirtualFiles.end()) {
                return it->second;
            }

            // B. 检查物理挂载点
            for (const auto& [VirtualPrefix, PhysicalBase] : m_MountPoints) {
                if (path.find(VirtualPrefix) == 0) {
                    std::string relativePath = path.substr(VirtualPrefix.length());
                    std::string fullPhysicalPath = PhysicalBase + "/" + relativePath;
                    return ReadPhysicalFile(fullPhysicalPath);
                }
            }

            return std::nullopt; // 未找到
        }


    private:
        mutable std::shared_mutex m_Mutex;
        std::map<std::string, std::string> m_VirtualFiles;
        std::map<std::string, std::string> m_MountPoints;

        std::optional<std::string> ReadPhysicalFile(const std::string& fullPath) const {
            std::ifstream file(fullPath);
            if (!file.is_open()) return std::nullopt;
            return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        }
    };
    ShaderVirtualFileSystem GShaderVirtualFileSystem;


    class ShaderParameterSFGenerator {
    public:
        // 统一定义虚拟路径的前缀
        static std::string GetVirtualPath(const ShaderParametersMetadata& root) {
            return std::string("/Generated/ShaderParameters/") + root.GetStructName() + ".sf";
        }

        // 用户调用的接口：只返回字符串
        std::string GenerateOrGetShaderParameterMetaDataSF(const ShaderParametersMetadata& root) {
            std::string virtualPath = GetVirtualPath(root);

            auto cachedContent = GShaderVirtualFileSystem.GetFileContent(virtualPath);
            if (cachedContent.has_value()) {
                return cachedContent.value();
            }

            std::stringstream code;

            uint32_t tSlot = 0;
            uint32_t sSlot = 0;
            uint32_t uSlot = 0;
            uint32_t bSlot = 0;

            code << "// Generated for " << root.GetStructName() << "\n\n";

            EmitIncludes(root, code);

            EmitNesteds(root, code);


            // ================================
            // ⭐ 1. 生成 cbuffer（Uniform）
            // ================================
            //Code << "cbuffer " << root.GetStructName()
            //    << " : register(b" << BSlot++ << ")\n{\n";
            

            std::stringstream cbufferCode;
            EmitUniformMembers(root, "", cbufferCode);
            std::string cbufferMemberResult = cbufferCode.str();
            if (!cbufferMemberResult.empty()) {
                code << "cbuffer " << root.GetStructName()
                    << "\n{\n";
                code << cbufferMemberResult;
                code << "};\n\n";
            }
            // ================================
            // ⭐ 2. 生成 Resource（SRV/UAV/Sampler）
            // ================================
            EmitResources(root, "", code);

            return GShaderVirtualFileSystem.RegisterVirtualFile(virtualPath, code.str());
        }


    private:
        void EmitIncludes(const ShaderParametersMetadata& root, std::stringstream& outCode)
        {
            std::unordered_set<std::string>
                includedFiles;
            for (auto& member : root.Members)
            {
                auto* structMeta = member.StructMetadata;
                if (!structMeta)
                    continue;
                if (member.IsIncludeStruct()) {
                    EmitIncludes(*structMeta, outCode);
                }
                if (!member.IsReferenceStruct())
                    continue;

                std::string path = GetVirtualPath(*structMeta);

                if (includedFiles.contains(
                    path))
                {
                    return;
                }

                includedFiles.insert(path);

                GenerateOrGetShaderParameterMetaDataSF(*structMeta);

                //OutCode
                //    << "#include \""
                //    << Path
                //    << "\"\n";
            }
            //OutCode << "\n";
        }
        void EmitNesteds(const ShaderParametersMetadata& root, std::stringstream& outCode)
        {
            std::unordered_set<std::string>
                emittedStructs;

            EmitNestedRecursive(root, outCode, emittedStructs);

            outCode << "\n";
        }

        void EmitNestedRecursive(
            const ShaderParametersMetadata& root,
            std::stringstream& outCode,
            std::unordered_set<std::string>&
            emitted)
        {
            for (const auto& member :
                root.Members)
            {
                auto* structMeta = member.StructMetadata;

                if (!structMeta || member.IsReferenceStruct())
                {
                    continue;
                }

                // include 只递归
                if (member.IsIncludeStruct())
                {
                    EmitNestedRecursive(*structMeta, outCode, emitted);

                    continue;
                }

                // 这里只剩 nested
                if (!(member.IsNestedStruct() || member.BaseType == EShaderParameterBaseType::RDGBuffer_SRV
                    || member.BaseType == EShaderParameterBaseType::RDGBuffer_UAV
                    || member.BaseType == EShaderParameterBaseType::RHI_SRV || member.BaseType == EShaderParameterBaseType::RHI_UAV))
                    
                {
                    continue;
                }

                const std::string
                    structName =
                    structMeta
                    ->GetStructName();

                if (emitted.contains(
                    structName))
                {
                    continue;
                }

                // ==================
                // 1. 先展开依赖
                // ==================
                EmitNestedRecursive(*structMeta, outCode, emitted);

                // ==================
                // 2. 再输出自己
                // ==================
                emitted.insert(structName);
                outCode
                    << "struct "
                    << structName
                    << "\n{\n";
                EmitUniformMembers(*structMeta,"", outCode);
                outCode << "};\n\n";
            }
        }
       
        // ============================================
   // ⭐ Uniform flatten（核心）
   // ============================================
        void EmitUniformMembers(
            const ShaderParametersMetadata& metadata,
            const std::string& prefix,
            std::stringstream& outCode)
        {
            for (const auto& member : metadata.GetMembers())
            {
                if (member.IsResource())
                    continue;

                std::string name = member.Name;

                if (member.IsIncludeStruct())
                {
                    // ⭐递归展开 struct
                    EmitUniformMembers(*member.StructMetadata, name, outCode);
                }
                else if(member.IsUniformDataMember())
                {
                    std::string typeName = MapNumericType(member);

                    std::string arraySuffix;
                    if (member.NumElements > 0)
                    {
                        arraySuffix = "[" + std::to_string(member.NumElements) + "]";
                    }

                    outCode << "    " << typeName << " " << name << arraySuffix << ";\n";
                }
            }
        }

        // ============================================
        // ⭐ Resource flatten（SRV/UAV/Sampler）
        // ============================================
        void EmitResources(
            const ShaderParametersMetadata& metadata,
            const std::string& prefix,
            std::stringstream& outCode)
        {
            for (const auto& member : metadata.GetMembers())
            {
                if (member.IsAccessOnly())
                {
                    continue;
                }
                std::string name = member.Name;

                if (member.IsResource())
                {

                    std::string arraySuffix;
                    if (member.NumElements > 0)
                    {
                        arraySuffix = "[" + std::to_string(member.NumElements) + "]";
                    }
                    outCode << MapResourceType(member)
                        << " " << name << arraySuffix
                        << ";\n";
                }
                else if (member.IsIncludeStruct())
                {
                    // ⭐递归展开资源
                    EmitResources(*member.StructMetadata, name, outCode);
                }
            }
        }

        // ============================================
        // ⭐ 类型映射
        // ============================================
        std::string MapNumericType(const ShaderParametersMetadata::Member& member)
        {
            std::string base;

            switch (member.BaseType)
            {
            case EShaderParameterBaseType::Float32: base = "float"; break;
            case EShaderParameterBaseType::Int32:   base = "int";   break;
            case EShaderParameterBaseType::UInt32:  base = "uint";  break;
            case EShaderParameterBaseType::Bool:    base = "bool";  break;
            case EShaderParameterBaseType::StructNested: base = member.StructMetadata->GetStructName(); return base;
            default: return "float";
            }

            if (member.NumRows == 1 && member.NumColumns == 1)
                return base;

            if (member.NumRows == 1)
                return base + std::to_string(member.NumColumns);
            //如果是mat就设置为行主序
            return std::string("row_major ") + base + std::to_string(member.NumRows) + "x" + std::to_string(member.NumColumns);
        }

        std::string MapResourceType(const ShaderParametersMetadata::Member& member)
        {
            return member.TypeName;
        }

    };

    ShaderParameterSFGenerator GShaderParameterSFGenerator;
struct SPIRVPackSource {
    std::vector<uint32_t> *SpirvCode;
	spirv_cross::Compiler *Compiler;
    ERHIShaderFrequency Frequency;
    std::string EntryPoint;
};
struct GLSLPackSource
{
    std::string GLSLCode;
    spirv_cross::CompilerGLSL* Compiler = nullptr;
    RHI::ERHIShaderFrequency Frequency = RHI::ERHIShaderFrequency::Unknown;
    std::string EntryPoint;
};
struct HLSLPackSource
{
    std::vector<char> DXILCode;
    RHI::ERHIShaderFrequency Frequency = RHI::ERHIShaderFrequency::Unknown;
    std::string EntryPoint;
};
std::string ShaderCompiler::m_ShaderSourceDirectory = "";

ShaderCompiler::ShaderCompiler()
{

}

ShaderCompiler::~ShaderCompiler()
{

}


ShaderCompilationOutput ShaderCompiler::Compile(const ShaderCompileInput& input)
{
    ShaderCompilationOutput output;
    output.Platform = input.Platform;

    std::string source;
    std::vector<std::string> includedFiles;
    if (PreprocessSource(input, source, includedFiles)) {
        switch (input.Platform)
        {
#if defined(SHADER_DEBUG)
            output.PreprocessedSource = source;
#endif
        case ERHIShaderPlatform::Vulkan:

            CompileToSPIRV(source, input, output);
            break;
        case ERHIShaderPlatform::OpenGL:
            CompileToOpenGL(source, input, output);
            break;
        case ERHIShaderPlatform::D3D12:
            CompileToDirectX(source, input, output);
            break;
        default:
            output.IncludedFiles = includedFiles;
            output.ErrorMessage = "Platform not implemented!";
            break;
        }
    }
    return output;
}


std::string ShaderCompiler::GenerateOrGetShaderPrameterMetaDataSF(const ShaderParametersMetadata& root)
{
    return GShaderParameterSFGenerator.GenerateOrGetShaderParameterMetaDataSF(root);
}

void ShaderCompiler::GenerateShaderParameterMetaDataSF(const std::vector<const ShaderParametersMetadata*>& metadata)
{
    std::vector<const ShaderParametersMetadata*> parameterHeaders;
    parameterHeaders.reserve(metadata.size());
    std::unordered_set<const ShaderParametersMetadata*> seenParameters;
    for (const auto* parameters : metadata)
    {
        if (parameters && seenParameters.insert(parameters).second)
        {
            parameterHeaders.push_back(parameters);
        }
    }

    RunShaderTaskBatches(parameterHeaders.size(), [&](size_t index)
    {
        GenerateOrGetShaderPrameterMetaDataSF(*parameterHeaders[index]);
    });
}

void ShaderCompiler::CompileShaderJobs(std::vector<ShaderCompileJob>& jobs)
{
    // Release any previously published result on the caller thread before workers write the result slots.
    for (auto& job : jobs)
    {
        job.Result.reset();
        job.ErrorMessage.clear();
    }

    RunShaderTaskBatches(jobs.size(), [&](size_t index)
    {
        auto& job = jobs[index];
        if (!job.Type || !job.Type->ConstructCompiled)
        {
            job.ErrorMessage = "Shader compile job has no shader type or constructor";
            LOG_ERROR("%s (job %zu)", job.ErrorMessage.c_str(), index);
            return;
        }

        const auto output = Compile(job.Input);
        if (!output.bSuccess)
        {
            job.ErrorMessage = output.ErrorMessage.empty() ? "Shader compilation failed" : output.ErrorMessage;
            LOG_ERROR("Failed to compile %s (Permutation %u): %s", job.Type->Name.c_str(), job.PermutationId, job.ErrorMessage.c_str());
            return;
        }

        ShaderCompiledInitializer initializer(job.Type, output.PackedBinaryData, output.ParameterMap, job.PermutationId);
        initializer.bDeferRHIInitialization = true;
        const auto& construct = job.ConstructCompiled ? job.ConstructCompiled : job.Type->ConstructCompiled;
        job.Result.reset(construct(initializer));
        if (!job.Result)
        {
            job.ErrorMessage = "Shader construction returned null";
            LOG_ERROR("%s for %s (Permutation %u)", job.ErrorMessage.c_str(), job.Type->Name.c_str(), job.PermutationId);
        }
    });
}


std::optional<std::string> ShaderCompiler::GetFileContent(const std::string& path)
{
    return GShaderVirtualFileSystem.GetFileContent(path);
}

bool ShaderCompiler::LoadShaderSource(const ShaderCompileInput& input, std::string& outSource)
{
    // Check virtual includes supplied by the compilation environment first.
    auto it = input.Environment.VirtualIncludes.find(input.VirtualSourceFilePath);
    if (it != input.Environment.VirtualIncludes.end())
    {
        outSource = it->second;
        return true;
    }

    // Read the virtual source path relative to the shader source root.
    std::string fullPath = Core::GetShaderFilesRootDir() + input.VirtualSourceFilePath;
    std::ifstream file(fullPath, std::ios::in | std::ios::binary);
    if (!file.is_open())
        return false;

    std::ostringstream ss;
    ss << file.rdbuf();
    outSource = ss.str();
    return true;
}

bool ShaderCompiler::PreprocessSource(const ShaderCompileInput& input, std::string& outSource, std::vector<std::string>& outIncludedFiles)
{
    std::string src;
    // Load the shader source.
    if (!LoadShaderSource(input, src))
        return false;

    // Expand source includes.
    std::set<std::string> includeStack; // Track the include stack to detect cycles.
    std::set<std::string> includeFiles;
    if (!ExpandIncludes(src, input.Environment, outSource, outIncludedFiles, 16, &includeStack,&includeFiles))
        return false;

    // Apply compile-time macro definitions.
    ApplyMacros(outSource, input.Environment.Definitions);
    //LOG_INFO("Preprocess shader source: %s", outSource.c_str());
    return true;
}

bool ShaderCompiler::ExpandIncludes(const std::string& source, const ShaderCompilerEnvironment& env, std::string& outExpanded, std::vector<std::string>& outIncludedFiles, int depth, std::set<std::string>* includeStack, std::set<std::string>* includedFiles)
{
    // 1. 深度限制，防止恶意递归
    if (depth > 32) return false;

    bool bIsRoot = (includeStack == nullptr);
    std::set<std::string> localStack;
    std::set<std::string> localIncludedFiles;
    if (bIsRoot) {
        includeStack = &localStack;
        includedFiles = &localIncludedFiles;
    }

    std::istringstream stream(source);
    std::ostringstream result;
    std::string line;

    while (std::getline(stream, line))
    {
        // 匹配 #include "..." 或 #include <...>
        // 建议增加对宏定义 include 的支持处理（可选）
        size_t includePos = line.find("#include");
        if (includePos != std::string::npos)
        {
            size_t startQuote = line.find_first_of("\"<", includePos + 8);
            size_t endQuote = line.find_first_of("\">", startQuote + 1);

            if (startQuote != std::string::npos && endQuote != std::string::npos)
            {
                std::string includePath = line.substr(startQuote + 1, endQuote - startQuote - 1);

                // 防止循环引用
                if (includeStack->count(includePath)) continue;
                if (includedFiles->contains(includePath)) continue;
                std::string includedSource;
                bool bFound = false;

                // --- 优先级 A: 从环境私有虚拟内容中查找 ---
                auto it = env.VirtualIncludes.find(includePath);
                if (it != env.VirtualIncludes.end())
                {
                    includedSource = it->second;
                    bFound = true;
                }

                // --- 优先级 B: 从全局虚拟文件系统 (GShaderVirtualFileSystem) 查找 ---
                // 这一点很重要，因为自动生成的 .sf 文件注册在这里
                if (!bFound)
                {
                    auto vfsContent = GShaderVirtualFileSystem.GetFileContent(includePath);
                    if (vfsContent.has_value())
                    {
                        includedSource = vfsContent.value();
                        bFound = true;
                    }
                }

                // --- 优先级 C: 磁盘文件系统 ---
                if (!bFound)
                {
                    for (const auto& incDir : env.IncludePaths)
                    {
                        std::string fullPath = incDir + includePath;
                        std::ifstream file(fullPath, std::ios::in | std::ios::binary);
                        if (file.is_open())
                        {
                            std::ostringstream ss;
                            ss << file.rdbuf();
                            includedSource = ss.str();
                            bFound = true;
                            break;
                        }
                    }
                }


                if (!bFound)
                {
                    // 记录未找到的文件日志...
                    LOG_ERROR("Include file not found: %s", includePath.c_str());
                    return false;
                }

                // 递归展开
                includeStack->insert(includePath);
                includedFiles->insert(includePath);
                std::string expandedInclude;
                if (!ExpandIncludes(includedSource, env, expandedInclude, outIncludedFiles, depth + 1, includeStack, includedFiles))
                {
                    return false;
                }

                result << "// Start Include: " << includePath << "\n";
                result << expandedInclude << "\n";
                result << "// End Include: " << includePath << "\n";
                outIncludedFiles.push_back(includePath);
                includeStack->erase(includePath);
                continue;
            }
        }

        result << line << "\n";
    }

    outExpanded = result.str();
    return true;
}

void ShaderCompiler::ApplyMacros(std::string& source, const std::map<std::string, std::string>& macros)
{
    for (const auto& m : macros)
    {
        std::string define = "#define " + m.first + " " + m.second + "\n";
        source = define + source;
    }
}

void ShaderCompiler::CompileToSPIRV(const std::string& preprocessedSource, const ShaderCompileInput& input, ShaderCompilationOutput& out)
{
    out.Platform = ERHIShaderPlatform::Vulkan;
    out.bSuccess = false;
    out.PackedBinaryData.clear();

    std::string setId = "0";
    switch (input.Frequency)
    {
    case ERHIShaderFrequency::Compute:         setId = "0";  break;
    case ERHIShaderFrequency::Vertex:          setId = "0"; break;
    case ERHIShaderFrequency::Fragment:        setId = "1"; break;
    case ERHIShaderFrequency::Geometry:        setId = "2"; break;
    case ERHIShaderFrequency::TessControl:     setId = "3"; break;
    case ERHIShaderFrequency::TessEvaluation:  setId = "4"; break;
    case ERHIShaderFrequency::Task:            setId = "0"; break;
    case ERHIShaderFrequency::Mesh:            setId = "1"; break;
    case ERHIShaderFrequency::RayGen:           setId = "0"; break;
    case ERHIShaderFrequency::ClosestHit:       setId = "1"; break;
    case ERHIShaderFrequency::Miss:             setId = "2"; break;
    case ERHIShaderFrequency::AnyHit:           setId = "1"; break;
    case ERHIShaderFrequency::Intersection:     setId = "3"; break;
    case ERHIShaderFrequency::Callable:         setId = "4"; break;
    default:
        out.ErrorMessage = "Unsupported shader stage";
        return;
    }

    auto hasFlag = [&](EShaderCompileFlags flag)
        {
            return (static_cast<uint32_t>(input.Flags) & static_cast<uint32_t>(flag)) != 0;
        };

    Microsoft::WRL::ComPtr<IDxcCompiler3> dxcCompiler;
    if (FAILED(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&dxcCompiler))))
    {
        out.ErrorMessage = "Failed to initialize DXC compiler.";
        return;
    }

    std::vector<std::wstring> argStorage;
    argStorage.reserve(64);
    std::vector<LPCWSTR> dxcArgs;
    auto addArg = [&](const std::wstring& arg)
        {
            argStorage.push_back(arg);
            dxcArgs.push_back(argStorage.back().c_str());
        };

    addArg(L"-spirv");
    // Fragment clip/discard must work without the optional Vulkan demote feature.
    addArg(input.Frequency == ERHIShaderFrequency::Fragment ? L"-fspv-target-env=vulkan1.2" : L"-fspv-target-env=vulkan1.3");
    addArg(L"-fvk-use-dx-layout");
    addArg(L"-fvk-auto-shift-bindings");
    addArg(L"-fvk-bind-globals"); addArg(L"10"); addArg(ToWide(setId));
    addArg(L"-fvk-b-shift"); addArg(L"100"); addArg(ToWide(setId));
    addArg(L"-fvk-t-shift"); addArg(L"200"); addArg(ToWide(setId));
    addArg(L"-fvk-s-shift"); addArg(L"300"); addArg(ToWide(setId));
    addArg(L"-fvk-u-shift"); addArg(L"400"); addArg(ToWide(setId));

    std::vector<uint32_t> spirv;
	CompileHLSLToSPIRV(preprocessedSource, input, argStorage, out, spirv);
    if (spirv.empty()) {
        return;
    }

    spirv_cross::Compiler compiler(spirv);
    // Reflect resources through SPIRV-Cross.
    ReflectParameterMapFromSPIRV(&compiler, out.ParameterMap);


    // Store the compiled SPIR-V binary.
    out.PackedBinaryData.resize(spirv.size() * sizeof(uint32_t));
    memcpy(out.PackedBinaryData.data(), spirv.data(), spirv.size() * sizeof(uint32_t));

    SPIRVPackSource packSource;
    packSource.Compiler = &compiler;
    packSource.SpirvCode = &spirv;
    packSource.Frequency = input.Frequency;
    packSource.EntryPoint = input.EntryPoint;

    SPIRVCompiledBinaryResultPacker packer;
    std::vector<char> packedData;

    if (packer.Pack(&packSource, packedData))
    {
        out.PackedBinaryData = std::move(packedData);
        out.bSuccess = true;
    }
}

void ShaderCompiler::CompileToDirectX(const std::string& preprocessedSource, const ShaderCompileInput& input, ShaderCompilationOutput& out)
{
    out.Platform = ERHIShaderPlatform::D3D12;
    out.bSuccess = false;
    out.PackedBinaryData.clear();

    std::string targetProfile;
    switch (input.Frequency)
    {
    case ERHIShaderFrequency::Compute:        targetProfile = "cs_6_5"; break;
    case ERHIShaderFrequency::Vertex:         targetProfile = "vs_6_5"; break;
    case ERHIShaderFrequency::Fragment:       targetProfile = "ps_6_5"; break;
    case ERHIShaderFrequency::Geometry:       targetProfile = "gs_6_5"; break;
    case ERHIShaderFrequency::TessControl:    targetProfile = "hs_6_5"; break;
    case ERHIShaderFrequency::TessEvaluation: targetProfile = "ds_6_5"; break;
    case ERHIShaderFrequency::Task:           targetProfile = "as_6_5"; break;
    case ERHIShaderFrequency::Mesh:           targetProfile = "ms_6_5"; break;
    case ERHIShaderFrequency::RayGen:
    case ERHIShaderFrequency::ClosestHit:
    case ERHIShaderFrequency::Miss:
    case ERHIShaderFrequency::AnyHit:
    case ERHIShaderFrequency::Intersection:
    case ERHIShaderFrequency::Callable:       targetProfile = "lib_6_5"; break;
    default:
        out.ErrorMessage = "Unsupported shader stage";
        return;
    }
    if (!input.TargetProfile.empty())
    {
        targetProfile = input.TargetProfile;
    }

    Microsoft::WRL::ComPtr<IDxcCompiler3> dxcCompiler;
    if (FAILED(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&dxcCompiler))))
    {
        out.ErrorMessage = "Failed to initialize DXC compiler.";
        return;
    }

    std::vector<std::wstring> argStorage;
    argStorage.reserve(64);
    std::vector<LPCWSTR> dxcArgs;
    auto addArg = [&](const std::wstring& arg)
        {
            argStorage.push_back(arg);
            dxcArgs.push_back(argStorage.back().c_str());
        };

    if (targetProfile.rfind("lib_", 0) != 0)
    {
        addArg(L"-E");
        addArg(ToWide(input.EntryPoint));
    }
    if (targetProfile.rfind("lib_", 0) == 0)
    {
        addArg(L"-auto-binding-space");
        addArg(std::to_wstring(static_cast<uint32_t>(input.Frequency)));
    }
    addArg(L"-T");
    addArg(ToWide(targetProfile));

    auto hasFlag = [&](EShaderCompileFlags flag)
        {
            return (static_cast<uint32_t>(input.Flags) & static_cast<uint32_t>(flag)) != 0;
        };
    if (hasFlag(EShaderCompileFlags::DebugInfo))
    {
        addArg(L"-Zi");
        addArg(L"-Qembed_debug");
    }
    addArg(hasFlag(EShaderCompileFlags::DisableOptimize) ? L"-Od" : L"-O3");
    if (hasFlag(EShaderCompileFlags::WarningsAsError))
    {
        addArg(L"-WX");
    }
    for (const auto& define : input.Environment.Definitions)
    {
        addArg(ToWide("-D" + define.first + "=" + define.second));
    }

    DxcBuffer sourceBuffer{};
    sourceBuffer.Ptr = preprocessedSource.data();
    sourceBuffer.Size = preprocessedSource.size();
    sourceBuffer.Encoding = DXC_CP_UTF8;

    Microsoft::WRL::ComPtr<IDxcResult> result;
    HRESULT compileHr = dxcCompiler->Compile(
        &sourceBuffer,
        dxcArgs.data(),
        static_cast<uint32_t>(dxcArgs.size()),
        nullptr,
        IID_PPV_ARGS(&result));
    if (FAILED(compileHr) || result == nullptr)
    {
        out.ErrorMessage = "DXC compile invocation failed.";
        return;
    }

    Microsoft::WRL::ComPtr<IDxcBlobUtf8> errorBlob;
    result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errorBlob), nullptr);
    HRESULT compileStatus = S_OK;
    result->GetStatus(&compileStatus);
    if (FAILED(compileStatus))
    {
        out.ErrorMessage = errorBlob && errorBlob->GetStringLength() > 0
            ? errorBlob->GetStringPointer()
            : "DXC failed with no detailed error output.";
        return;
    }

    Microsoft::WRL::ComPtr<IDxcBlob> dxilBlob;
    if (FAILED(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&dxilBlob), nullptr)) || !dxilBlob)
    {
        out.ErrorMessage = "DXC did not return a DXIL object blob.";
        return;
    }

    Microsoft::WRL::ComPtr<IDxcContainerReflection> containerReflection;
    if (FAILED(DxcCreateInstance(CLSID_DxcContainerReflection, IID_PPV_ARGS(&containerReflection))) ||
        FAILED(containerReflection->Load(dxilBlob.Get())))
    {
        out.ErrorMessage = "Failed to load DXIL container for shader reflection.";
        return;
    }

    UINT32 dxilPartIndex = 0;
    if (FAILED(containerReflection->FindFirstPartKind(DXC_PART_DXIL, &dxilPartIndex)))
    {
        out.ErrorMessage = "DXIL container does not contain a shader part for reflection.";
        return;
    }

    if (targetProfile.rfind("lib_", 0) == 0)
    {
        Microsoft::WRL::ComPtr<ID3D12LibraryReflection> library;
        if (FAILED(containerReflection->GetPartReflection(dxilPartIndex, IID_PPV_ARGS(&library))))
        { out.ErrorMessage = "Failed to reflect DXIL library"; return; }
        D3D12_LIBRARY_DESC desc{};
        library->GetDesc(&desc);
        bool found = false;
        for (UINT i = 0; i < desc.FunctionCount; ++i)
        {
            auto* function = library->GetFunctionByIndex(i);
            D3D12_FUNCTION_DESC info{};
            function->GetDesc(&info);
            const std::string name = info.Name;
            if (name == input.EntryPoint || name.find("?" + input.EntryPoint + "@") != std::string::npos)
            {
                found = ReflectParameterMapFromDXIL<ID3D12FunctionReflection, D3D12_FUNCTION_DESC>(function, out.ParameterMap);
                break;
            }
        }
        if (!found) { out.ErrorMessage = "Failed to reflect the requested DXR entry point"; return; }
    }
    else
    {
        Microsoft::WRL::ComPtr<ID3D12ShaderReflection> shaderReflection;
        if (FAILED(containerReflection->GetPartReflection(dxilPartIndex, IID_PPV_ARGS(&shaderReflection))) ||
            !ReflectParameterMapFromDXIL<ID3D12ShaderReflection, D3D12_SHADER_DESC>(shaderReflection.Get(), out.ParameterMap))
        { out.ErrorMessage = "Failed to reflect DXIL shader parameters."; return; }
    }

    HLSLPackSource packSource;
    packSource.DXILCode.resize(dxilBlob->GetBufferSize());
    memcpy(packSource.DXILCode.data(), dxilBlob->GetBufferPointer(), dxilBlob->GetBufferSize());
    packSource.Frequency = input.Frequency;
    packSource.EntryPoint = input.EntryPoint;

    HLSLCompiledBinaryResultPacker packer;
    if (packer.Pack(&packSource, out.PackedBinaryData))
    {
        out.bSuccess = true;
    }
}


void ShaderCompiler::CompileToMetal(const std::string& preprocessedSource, const ShaderCompileInput& input, ShaderCompilationOutput& out)
{

}

void ShaderCompiler::CompileToOpenGL(const std::string& preprocessedSource, const ShaderCompileInput& input, ShaderCompilationOutput& out)
{
    out.Platform = ERHIShaderPlatform::OpenGL;
    out.bSuccess = false;
    out.PackedBinaryData.clear();

    int setId = 0;
    int shaderStageMaxBinding = 500;
    switch (input.Frequency)
    {
    case ERHIShaderFrequency::Compute:         setId = 0;  break;
    case ERHIShaderFrequency::Vertex:          setId = 0; break;
    case ERHIShaderFrequency::Fragment:        setId = 1; break;
    case ERHIShaderFrequency::Geometry:        setId = 2; break;
    case ERHIShaderFrequency::TessControl:     setId = 3; break;
    case ERHIShaderFrequency::TessEvaluation:  setId = 4; break;
    case ERHIShaderFrequency::Task:            setId = 0; break;
    case ERHIShaderFrequency::Mesh:            setId = 1; break;
    case ERHIShaderFrequency::RayGen:           setId = 0; break;
    case ERHIShaderFrequency::ClosestHit:       setId = 1; break;
    case ERHIShaderFrequency::Miss:             setId = 2; break;
    case ERHIShaderFrequency::AnyHit:           setId = 1; break;
    case ERHIShaderFrequency::Intersection:     setId = 3; break;
    case ERHIShaderFrequency::Callable:         setId = 4; break;
    default:
        out.ErrorMessage = "Unsupported shader stage";
        return;
    }
    int shaderBindingOffset = setId * shaderStageMaxBinding;
    auto hasFlag = [&](EShaderCompileFlags flag)
        {
            return (static_cast<uint32_t>(input.Flags) & static_cast<uint32_t>(flag)) != 0;
        };

    Microsoft::WRL::ComPtr<IDxcCompiler3> dxcCompiler;
    if (FAILED(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&dxcCompiler))))
    {
        out.ErrorMessage = "Failed to initialize DXC compiler.";
        return;
    }

    std::vector<std::wstring> argStorage;
    argStorage.reserve(64);
    std::vector<LPCWSTR> dxcArgs;
    auto addArg = [&](const std::wstring& arg)
        {
            argStorage.push_back(arg);
            dxcArgs.push_back(argStorage.back().c_str());
        };

    addArg(L"-spirv");
    // Fragment clip/discard must work without the optional Vulkan demote feature.
    addArg(input.Frequency == ERHIShaderFrequency::Fragment ? L"-fspv-target-env=vulkan1.2" : L"-fspv-target-env=vulkan1.3");
    addArg(L"-fvk-use-dx-layout");
    addArg(L"-fvk-auto-shift-bindings");
    //AddArg(L"-fvk-bind-globals"); AddArg(ToWide(std::to_string(shaderBindingOffset + 10))); AddArg(ToWide("0"));
    //AddArg(L"-fvk-b-shift"); AddArg(ToWide(std::to_string(shaderBindingOffset + 100))); AddArg(ToWide("0"));
    //AddArg(L"-fvk-t-shift"); AddArg(ToWide(std::to_string(shaderBindingOffset + 200))); AddArg(ToWide("0"));
    //AddArg(L"-fvk-s-shift"); AddArg(ToWide(std::to_string(shaderBindingOffset + 300))); AddArg(ToWide("0"));
    //AddArg(L"-fvk-u-shift"); AddArg(ToWide(std::to_string(shaderBindingOffset + 400))); AddArg(ToWide("0"));

    std::vector<uint32_t> spirv;
    CompileHLSLToSPIRV(preprocessedSource, input, argStorage, out, spirv);
    if (spirv.empty()) {
        return;
    }
    spirv_cross::CompilerGLSL compiler(spirv);
    // Reflect resources through SPIRV-Cross.
    ReflectParameterMapFromSPIRV(&compiler, out.ParameterMap);

    
    spirv_cross::CompilerGLSL::Options options;
    options.version = 430;
    options.es = false;

    compiler.set_common_options(options);
    const auto dummySampler = compiler.build_dummy_sampler_for_combined_images();
    if (dummySampler)
    {
        compiler.set_decoration(dummySampler, spv::DecorationBinding, UINT32_MAX);
    }
    compiler.build_combined_image_samplers();
    // Combined GLSL samplers use the original image unit. Dummy samplers have
    // no RHI binding; real samplers are paired through reflection at bind time.
    for (const auto& combined : compiler.get_combined_image_samplers())
    {
        compiler.set_decoration(combined.combined_id, spv::DecorationBinding,
                               compiler.get_decoration(combined.image_id, spv::DecorationBinding));
    }
    std::string glsl;
    try
    {
        glsl = compiler.compile();
    }
    catch (const spirv_cross::CompilerError& error)
    {
        throw std::runtime_error(input.VirtualSourceFilePath + ": " + error.what());
    }
    

    // Store the generated GLSL source.
    out.PackedBinaryData.resize(glsl.size() * sizeof(char));
    memcpy(out.PackedBinaryData.data(), glsl.data(), glsl.size() * sizeof(char));
    GLSLPackSource packSource;
    packSource.Compiler = &compiler;
    packSource.GLSLCode = glsl;
    packSource.Frequency = input.Frequency;
    packSource.EntryPoint = input.EntryPoint;

    GLSLCompiledBinaryResultPacker packer;
    std::vector<char> packedData;

    if (packer.Pack(&packSource, packedData))
    {
        out.PackedBinaryData = std::move(packedData);
        out.bSuccess = true;
    }
}


void ShaderCompiler::ReflectParameterMapFromSPIRV(spirv_cross::Compiler* compilerIn, ShaderParameterAllocationMap& out)
{
    // Reflect shader resources through SPIRV-Cross.
    spirv_cross::Compiler &compiler = *compilerIn;
    spirv_cross::ShaderResources resourcesSC = compiler.get_shader_resources();

    // ---------- Uniform Buffers ----------
    for (const auto& ub : resourcesSC.uniform_buffers)
    {
        std::string bufferName = compiler.get_name(ub.id);
        if (bufferName.empty()) {
            bufferName = compiler.get_name(ub.base_type_id); // fallback ($Globals)
        }

        uint32_t binding = compiler.get_decoration(ub.id, spv::DecorationBinding);
        uint32_t set = compiler.get_decoration(ub.id, spv::DecorationDescriptorSet);

        auto& type = compiler.get_type(ub.base_type_id);
        uint32_t bufferSize = static_cast<uint32_t>(compiler.get_declared_struct_size(type));

        bool bIsLooseDataBlock = (bufferName.find("$Global") != std::string::npos);

        // ============================================================
        // ⭐ 1. 记录整个 UniformBuffer（Descriptor 用）
        // ============================================================
        out.AddParameterAllocation(
            bufferName,
            static_cast<uint16_t>(set),       // UE语义：BufferIndex=Set
            static_cast<uint16_t>(binding),   // BaseIndex=Binding
            static_cast<uint16_t>(bufferSize),
            EShaderParameterType::UniformBuffer
        );

        // ============================================================
        // ⭐ 2. 展开所有成员（关键！！！）
        // ============================================================
        uint32_t memberCount = static_cast<uint32_t>(type.member_types.size());

        for (uint32_t i = 0; i < memberCount; i++)
        {
            std::string memberName = compiler.get_member_name(ub.base_type_id, i);

            uint32_t memberOffset = compiler.type_struct_member_offset(type, i);

            uint32_t memberSize = static_cast<uint32_t>(compiler.get_declared_struct_member_size(type, i));

            // ========================================================
            // ⭐ 构造“扁平路径名”（必须和你 HLSL 完全一致）
            // ========================================================
            std::string fullName;

            if (bIsLooseDataBlock)
            {
                // $Globals → 直接用成员名
                fullName = memberName;
            }
            else
            {
                // 普通UB → BufferName_Member
                fullName = memberName;
            }

            // ========================================================
            // ⭐ 写入 ParameterMap（成员级）
            // ========================================================
            out.AddParameterAllocation(
                fullName,
                static_cast<uint16_t>(binding),       // ⭐ 指向所属UB binding
                static_cast<uint16_t>(memberOffset),  // ⭐ offset（关键）
                static_cast<uint16_t>(memberSize),
                bIsLooseDataBlock
                ? EShaderParameterType::LooseData
                : EShaderParameterType::UniformBuffer
            );
        }
    }

    // ---------- Sampled Images (Texture + Sampler) ----------
    for (const auto& img : resourcesSC.sampled_images)
    {
        std::string name = compiler.get_name(img.id);

        uint32_t binding = compiler.get_decoration(img.id, spv::DecorationBinding);
        uint32_t set = compiler.get_decoration(img.id, spv::DecorationDescriptorSet);
        out.AddParameterAllocation(
            name,
            static_cast<uint32_t>(set),
            static_cast<uint32_t>(binding),
            1,
            EShaderParameterType::SRV
        );
    }

    // ---------- Separate Samplers ----------
    for (const auto& sb : resourcesSC.separate_samplers)
    {
        std::string name = compiler.get_name(sb.id);

        if (name.empty())
            continue;

        uint32_t binding = compiler.get_decoration(sb.id, spv::DecorationBinding);
        uint32_t set = compiler.get_decoration(sb.id, spv::DecorationDescriptorSet);
        auto& type = compiler.get_type(sb.type_id);

        uint32_t arraySize = 1;
        if (!type.array.empty())
            arraySize = type.array[0];

        out.AddParameterAllocation(
            name,
            static_cast<uint16_t>(set),
            static_cast<uint16_t>(binding),
            static_cast<uint16_t>(arraySize),   // ⭐数组支持
            EShaderParameterType::Sampler
        );
    }
    // ---------- Separate Images ----------
    for (const auto& img : resourcesSC.separate_images)
    {
        std::string name = compiler.get_name(img.id);
        uint32_t binding = compiler.get_decoration(img.id, spv::DecorationBinding);
        uint32_t set = compiler.get_decoration(img.id, spv::DecorationDescriptorSet);
        out.AddParameterAllocation(name, (uint32_t)set, (uint32_t)binding, 1, EShaderParameterType::SRV);
    }

    // ---------- Storage Images ----------
    for (const auto& img : resourcesSC.storage_images)
    {
        std::string name = compiler.get_name(img.id);

        uint32_t binding = compiler.get_decoration(img.id, spv::DecorationBinding);
        uint32_t set = compiler.get_decoration(img.id, spv::DecorationDescriptorSet);
        out.AddParameterAllocation(
            name,
            static_cast<uint32_t>(set),
            static_cast<uint32_t>(binding),
            1,
            EShaderParameterType::UAV
        );
    }

    // ---------- Storage Buffers ----------
    for (const auto& sb : resourcesSC.storage_buffers)
    {
        std::string name = compiler.get_name(sb.id);
        bool hasBinding = compiler.has_decoration(sb.id, spv::DecorationBinding);
        uint32_t binding = compiler.get_decoration(sb.id, spv::DecorationBinding);
        uint32_t set = compiler.get_decoration(sb.id, spv::DecorationDescriptorSet);
        auto& type = compiler.get_type(sb.base_type_id);
        uint32_t size = static_cast<uint32_t>(compiler.get_declared_struct_size(type));

        out.AddParameterAllocation(
            name,
            static_cast<uint32_t>(set),
            static_cast<uint32_t>(binding),
            1,
            EShaderParameterType::UAV
        );
    }

    // Reflect push constant blocks.
    for (const auto& pc : resourcesSC.push_constant_buffers)
    {
        // Read the push constant block type.
        auto& type = compiler.get_type(pc.base_type_id);

        // Enumerate members as loose data parameters.
        for (uint32_t i = 0; i < type.member_types.size(); i++)
        {
            std::string name = compiler.get_member_name(pc.base_type_id, i);
            uint32_t offset = compiler.type_struct_member_offset(type, i);
            uint32_t size = static_cast<uint32_t>(compiler.get_declared_struct_member_size(type, i));

            // Add this reflected member to the allocation map.
            out.AddParameterAllocation(
                name,
                0,      // Push constants use buffer index zero here.
                static_cast<uint16_t>(offset), // BaseIndex stores the byte offset in the push constant block.
                static_cast<uint16_t>(size),
                EShaderParameterType::LooseData // Record this member as loose data.
            );
        }
    }

    // ---------- Accelerations Structures ----------
    for (const auto& sb : resourcesSC.acceleration_structures)
    {
        std::string name = compiler.get_name(sb.id);
        bool hasBinding = compiler.has_decoration(sb.id, spv::DecorationBinding);
        uint32_t binding = compiler.get_decoration(sb.id, spv::DecorationBinding);
        uint32_t set = compiler.get_decoration(sb.id, spv::DecorationDescriptorSet);
        auto& type = compiler.get_type(sb.base_type_id);


        out.AddParameterAllocation(
            name,
            static_cast<uint32_t>(set),
            static_cast<uint32_t>(binding),
            1,
            EShaderParameterType::AccelerationStructure
        );
    }
}

void ShaderCompiler::CompileHLSLToSPIRV(const std::string& preprocessedSource, const ShaderCompileInput& input,
    const std::vector<std::wstring>& compileParams, ShaderCompilationOutput& out, std::vector<uint32_t>& spirvOut)
{

    std::string outProfile = "";
    switch (input.Frequency)
    {
    case ERHIShaderFrequency::Compute:        outProfile = "cs_6_5";     break;
    case ERHIShaderFrequency::Vertex:         outProfile = "vs_6_5";   break;
    case ERHIShaderFrequency::Fragment:       outProfile = "ps_6_5";   break;
    case ERHIShaderFrequency::Geometry:       outProfile = "gs_6_5";   break;
    case ERHIShaderFrequency::TessControl:    outProfile = "hs_6_5";   break;
    case ERHIShaderFrequency::TessEvaluation: outProfile = "ds_6_5";   break;
    case ERHIShaderFrequency::Task:           outProfile = "as_6_5";   break;
    case ERHIShaderFrequency::Mesh:           outProfile = "ms_6_5";   break;
    case ERHIShaderFrequency::RayGen:         outProfile = "lib_6_5";   break;
    case ERHIShaderFrequency::ClosestHit:     outProfile = "lib_6_5";   break;
    case ERHIShaderFrequency::Miss:           outProfile = "lib_6_5";   break;
    case ERHIShaderFrequency::AnyHit:         outProfile = "lib_6_5";   break;
    case ERHIShaderFrequency::Intersection:   outProfile = "lib_6_5";   break;
    case ERHIShaderFrequency::Callable:       outProfile = "lib_6_5";   break;
    default:
        out.ErrorMessage = "Unsupported shader stage";
        return;
    }

    std::string targetProfile = outProfile;
    if (targetProfile.empty())
    {
        out.ErrorMessage = "Unsupported shader stage for DXC.";
        return;
    }

    auto hasFlag = [&](EShaderCompileFlags flag)
        {
            return (static_cast<uint32_t>(input.Flags) & static_cast<uint32_t>(flag)) != 0;
        };

    Microsoft::WRL::ComPtr<IDxcCompiler3> dxcCompiler;
    if (FAILED(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&dxcCompiler))))
    {
        out.ErrorMessage = "Failed to initialize DXC compiler.";
        return;
    }

    std::vector<std::wstring> argStorage;
    argStorage.reserve(64);
    std::vector<LPCWSTR> dxcArgs;
    auto addArg = [&](const std::wstring& arg)
        {
            argStorage.push_back(arg);
            dxcArgs.push_back(argStorage.back().c_str());
        };

    for (auto& arg : compileParams) {
		addArg(arg);
    }

    addArg(L"-E");
    addArg(ToWide(input.EntryPoint));

    addArg(L"-T");
    addArg(ToWide(targetProfile));

    if (hasFlag(EShaderCompileFlags::DebugInfo))
    {
        addArg(L"-Zi");
        addArg(L"-Qembed_debug");
    }

    if (hasFlag(EShaderCompileFlags::DisableOptimize))
    {
        addArg(L"-Od");
    }
    else
    {
        addArg(L"-O3");
    }

    if (hasFlag(EShaderCompileFlags::WarningsAsError))
    {
        addArg(L"-WX");
    }

    for (const auto& define : input.Environment.Definitions)
    {
        std::string macro = "-D" + define.first + "=" + define.second;
        addArg(ToWide(macro));
    }
    DxcBuffer sourceBuffer = {};
    sourceBuffer.Ptr = preprocessedSource.data();
    sourceBuffer.Size = preprocessedSource.size();
    sourceBuffer.Encoding = DXC_CP_UTF8;

    Microsoft::WRL::ComPtr<IDxcResult> result;
    HRESULT compileHr = dxcCompiler->Compile(
        &sourceBuffer,
        dxcArgs.data(),
        static_cast<uint32_t>(dxcArgs.size()),
        nullptr,
        IID_PPV_ARGS(&result));

    if (FAILED(compileHr) || result == nullptr)
    {
        out.ErrorMessage = "DXC compile invocation failed.";
        return;
    }

    Microsoft::WRL::ComPtr<IDxcBlobUtf8> errorBlob;
    result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errorBlob), nullptr);

    HRESULT compileStatus = S_OK;
    result->GetStatus(&compileStatus);
    if (FAILED(compileStatus))
    {

        if (errorBlob && errorBlob->GetStringLength() > 0)
        {
            out.ErrorMessage = errorBlob->GetStringPointer();
        }
        else
        {
            out.ErrorMessage = "DXC failed with no detailed error output.";
        }
        const std::lock_guard lock(ShaderDumpMutex);
        std::ofstream fout("error.txt");
        fout << preprocessedSource;
        fout.close();
        return;
    }



    Microsoft::WRL::ComPtr<IDxcBlob> spirvBlob;
    if (FAILED(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&spirvBlob), nullptr)) || !spirvBlob)
    {
        out.ErrorMessage = "DXC did not return SPIR-V object blob.";
        return;
    }

    if ((spirvBlob->GetBufferSize() % sizeof(uint32_t)) != 0)
    {
        out.ErrorMessage = "DXC SPIR-V blob size is invalid.";
        return;
    }

    spirvOut.resize(spirvBlob->GetBufferSize() / sizeof(uint32_t));
    memcpy(spirvOut.data(), spirvBlob->GetBufferPointer(), spirvBlob->GetBufferSize());

    const uint32_t opTypeImage = 25;
    auto stripImageFormat = [](std::vector<uint32_t>& spirv)
        {
            if (spirv.size() <= 5)
                return;

            //
            const uint32_t opCapability = 17;

            // 在 header 后插入（第5个word后）
            size_t insertPos = 5;

            std::vector<uint32_t> capInst = {
                (2 << 16) | opCapability,
                spv::CapabilityStorageImageWriteWithoutFormat // StorageImageWriteWithoutFormat enum
            };
            ;
            spirv.insert(spirv.begin() + insertPos, capInst.begin(), capInst.end());

            // SPIR-V binary header is 5 words long:
            // magic, version, generator, bound, schema
            for (size_t i = 5; i < spirv.size(); )
            {
                uint32_t opword = spirv[i];
                uint32_t opcode = opword & 0xFFFF;
                uint32_t wc = opword >> 16;

                // 防止无效 SPIR-V 数据导致越界或死循环
                if (wc == 0)
                    break;

                if (i + wc > spirv.size())
                    break;

                if (opcode == opTypeImage && wc >= 9)
                {
                    if (spirv[i + 7] == 2) {
                        spirv[i + 8] = 0; // Unknown
                    }
                }

                i += wc;
            }
        };
    if (!input.Environment.bPreserveStorageImageFormats)
    {
        stripImageFormat(spirvOut);
    }
    auto writeSpirvToFile = [](const std::string& filePath, const std::vector<uint32_t>& spirvData) {
        if (spirvData.empty()) {
            LOG_ERROR("SPIR-V data is empty.");
            return false;
        }

        // 1. 以二进制覆盖模式打开文件
        std::ofstream outFile(filePath, std::ios::out | std::ios::binary);

        if (!outFile.is_open()) {
            LOG_ERROR("Failed to open file for writing: %s", filePath.c_str());
            return false;
        }

        // 2. 将 uint32_t 指针强转为 char*，并计算字节总数 (size * 4)
        outFile.write(reinterpret_cast<const char*>(spirvData.data()), spirvData.size() * sizeof(uint32_t));

        // 3. 检查写入状态并关闭
        outFile.close();

        if (outFile.good()) {
            LOG_INFO("Successfully wrote SPIR-V to: %s (%zu bytes)", filePath.c_str(), spirvData.size() * sizeof(uint32_t));
            return true;
        }
        else {
            LOG_ERROR("Error occurred during writing: %s", filePath.c_str());
            return false;
        }
        };
    const std::lock_guard lock(ShaderDumpMutex);
    writeSpirvToFile("test.spv", spirvOut);

}


void HLSLCompiledBinaryResultPacker::Depack(const std::vector<char>& packedResult)
{
    size_t offset = 0;
    auto read = [&](void* dst, size_t size)
        {
            if (offset + size > packedResult.size()) return false;
            memcpy(dst, packedResult.data() + offset, size);
            offset += size;
            return true;
        };

    uint32_t codeSize = 0;
    if (!read(&codeSize, sizeof(codeSize)) || codeSize > packedResult.size() - offset)
    {
        DepackedData = {};
        return;
    }
    DepackedData.DXILCode.resize(codeSize);
    if ((codeSize > 0 && !read(DepackedData.DXILCode.data(), codeSize)) ||
        !read(&DepackedData.HeaderData.Frequency, sizeof(DepackedData.HeaderData.Frequency)) ||
        !read(DepackedData.HeaderData.EntryPoint, sizeof(DepackedData.HeaderData.EntryPoint)) ||
        !read(&DepackedData.HeaderData.ShaderHash, sizeof(DepackedData.HeaderData.ShaderHash)))
    {
        DepackedData = {};
    }
}

bool HLSLCompiledBinaryResultPacker::Pack(void* packSource, std::vector<char>& packedResultOut)
{
    if (!packSource) return false;

    const auto* src = reinterpret_cast<const HLSLPackSource*>(packSource);
    if (src->DXILCode.empty()) return false;

    DepackedData.DXILCode = src->DXILCode;
    DepackedData.HeaderData.Frequency = src->Frequency;
    strncpy_s(DepackedData.HeaderData.EntryPoint, src->EntryPoint.c_str(), sizeof(DepackedData.HeaderData.EntryPoint) - 1);
    DepackedData.HeaderData.ShaderHash = std::hash<std::string>()(std::string(src->DXILCode.begin(), src->DXILCode.end()));

    packedResultOut.clear();
    auto write = [&](const void* data, size_t size)
        {
            const char* bytes = reinterpret_cast<const char*>(data);
            packedResultOut.insert(packedResultOut.end(), bytes, bytes + size);
        };

    uint32_t codeSize = static_cast<uint32_t>(DepackedData.DXILCode.size());
    write(&codeSize, sizeof(codeSize));
    write(DepackedData.DXILCode.data(), codeSize);
    write(&DepackedData.HeaderData.Frequency, sizeof(DepackedData.HeaderData.Frequency));
    write(DepackedData.HeaderData.EntryPoint, sizeof(DepackedData.HeaderData.EntryPoint));
    write(&DepackedData.HeaderData.ShaderHash, sizeof(DepackedData.HeaderData.ShaderHash));
    return true;
}

void SPIRVCompiledBinaryResultPacker::Depack(const std::vector<char>& packedResult)
{
    size_t offset = 0;

    auto read = [&](void* dst, size_t size)
        {
            memcpy(dst, packedResult.data() + offset, size);
            offset += size;
        };

    // =========================
    // SPIR-V code
    // =========================

    uint32_t codeSize = 0;
    read(&codeSize, sizeof(uint32_t));

    DepackedData.SpirvCode.resize(codeSize);

    read(DepackedData.SpirvCode.data(), codeSize * sizeof(uint32_t));

    // =========================
    // Header basic info
    // =========================

    read(&DepackedData.Header.Frequency, sizeof(ERHIShaderFrequency));

    read(DepackedData.Header.EntryPoint, sizeof(DepackedData.Header.EntryPoint));

    read(&DepackedData.Header.ShaderHash, sizeof(uint64_t));

    // =========================
    // Descriptor bindings
    // =========================

    uint32_t bindingCount = 0;
    read(&bindingCount, sizeof(uint32_t));

    DepackedData.Header.DescriptorBindings.resize(bindingCount);

    for (uint32_t i = 0; i < bindingCount; ++i)
    {
        read(&DepackedData.Header.DescriptorBindings[i], sizeof(DescriptorBindingInfo));
    }

    // =========================
    // Push constant
    // =========================

    read(&DepackedData.Header.bHasPushConstant, sizeof(bool));

    if (DepackedData.Header.bHasPushConstant)
    {
        read(&DepackedData.Header.PushConstant, sizeof(PushConstantInfo));
    }
    uint32_t uniformBufferCount = 0;
    read(&uniformBufferCount, sizeof(uint32_t));
    DepackedData.Header.UniformBufferBindings.resize(uniformBufferCount);
    for (uint32_t i = 0; i < uniformBufferCount; ++i)
    {
        read(&DepackedData.Header.UniformBufferBindings[i], sizeof(UniformBufferBindingInfo));
    }
}
bool SPIRVCompiledBinaryResultPacker::Pack(void* packSource, std::vector<char>& packedResultOut)
{
    if (!packSource)
        return false;

    SPIRVPackSource* src = reinterpret_cast<SPIRVPackSource*>(packSource);

    DepackedData.SpirvCode = *(src->SpirvCode);

    spirv_cross::Compiler* compiler = src->Compiler;

    DepackedData.Header.Frequency = src->Frequency;

    strncpy(DepackedData.Header.EntryPoint, src->EntryPoint.c_str(), sizeof(DepackedData.Header.EntryPoint));

    // Compute the shader hash.
    DepackedData.Header.ShaderHash =
        std::hash<std::string>()(
            std::string(
                reinterpret_cast<char*>(DepackedData.SpirvCode.data()),
                DepackedData.SpirvCode.size() * sizeof(uint32_t)));

    auto resources = compiler->get_shader_resources();

    DepackedData.Header.DescriptorBindings.clear();


    auto addBinding =
        [&](const spirv_cross::Resource& res, ESPIRVShaderResourceType type)
        {
            DescriptorBindingInfo info{};

            info.Binding = (uint16_t)compiler->get_decoration(res.id, spv::DecorationBinding);
            if (info.Binding == 0)
            {
                auto name = compiler->get_name(res.id);
                //return;//binding为0表示没有使用，直接跳过
            }
            info.Set = (uint16_t)compiler->get_decoration(res.id, spv::DecorationDescriptorSet);

            auto& typeInfo = compiler->get_type(res.type_id);

            if (!typeInfo.array.empty())
                info.Count = (uint16_t)typeInfo.array[0];
            else
                info.Count = 1;

            info.Type = type;

            std::string name = compiler->get_name(res.id);

            if (!name.empty())
            {
                strncpy(info.Name, name.c_str(), sizeof(info.Name));
            }
            if (type != ESPIRVShaderResourceType::UniformBuffer) {
                DepackedData.Header.DescriptorBindings.push_back(info);
            }
            else {
                UniformBufferBindingInfo uniBinding;
                uniBinding.Binding = info.Binding;
                uniBinding.Set = info.Set;
                if (name.empty()) {
                    name = compiler->get_name(res.base_type_id); // fallback ($Globals)
                }
                strncpy(uniBinding.Name, name.c_str(), sizeof(uniBinding.Name));
                const spirv_cross::SPIRType& type = compiler->get_type(res.base_type_id);

                uniBinding.Size = (uint32_t)compiler->get_declared_struct_size(type);
				DepackedData.Header.UniformBufferBindings.push_back(uniBinding);
            }

        };

    // =========================
    // Uniform buffers
    // =========================

    for (auto& ub : resources.uniform_buffers)
    {
        addBinding(ub, ESPIRVShaderResourceType::UniformBuffer);
    }

    // =========================
    // Storage buffers
    // =========================

    for (auto& sb : resources.storage_buffers)
    {
        addBinding(sb, ESPIRVShaderResourceType::StorageBuffer);
    }

    // =========================
    // Acceleration structures
    // =========================

    for (auto& as : resources.acceleration_structures)
    {
        addBinding(as, ESPIRVShaderResourceType::AccelerationStructure);
    }

    // =========================
    // Sampled images
    // =========================

    for (auto& img : resources.sampled_images)
    {
        addBinding(img, ESPIRVShaderResourceType::SampledImage);
    }
    // =========================
    // Separated images
    // =========================
    for (auto& img : resources.separate_images)
    {
        addBinding(img, ESPIRVShaderResourceType::SampledImage);
    }

    // =========================
    // Storage images
    // =========================

    for (auto& img : resources.storage_images)
    {
        addBinding(img, ESPIRVShaderResourceType::StorageImage);
    }

    // =========================
	// Samplers
    // =========================
    for (auto& sampler : resources.separate_samplers)
	{
		addBinding(sampler, ESPIRVShaderResourceType::Sampler);
	}

    // =========================
    // Push constants
    // =========================

    DepackedData.Header.bHasPushConstant = false;

    if (!resources.push_constant_buffers.empty())
    {
        auto& pcb = resources.push_constant_buffers[0];

        auto& type = compiler->get_type(pcb.base_type_id);

        DepackedData.Header.PushConstant.Size = (uint16_t)compiler->get_declared_struct_size(type);
        DepackedData.Header.bHasPushConstant = true;
    }

    // =========================
    // Sort descriptor declarations deterministically.
    // =========================

    std::sort(
        DepackedData.Header.DescriptorBindings.begin(),
        DepackedData.Header.DescriptorBindings.end(),
        [](const DescriptorBindingInfo& a, const DescriptorBindingInfo& b)
        {
            if (a.Set != b.Set)
                return a.Set < b.Set;

            return a.Binding < b.Binding;
        });

    // =========================
    // Serialize
    // =========================

    packedResultOut.clear();

    auto write = [&](const void* data, size_t size)
        {
            const char* c = reinterpret_cast<const char*>(data);
            packedResultOut.insert(packedResultOut.end(), c, c + size);
        };

    // SPIRV

    uint32_t codeSize = (uint32_t)DepackedData.SpirvCode.size();

    write(&codeSize, sizeof(uint32_t));

    write(DepackedData.SpirvCode.data(), codeSize * sizeof(uint32_t));

    // Header basic

    write(&DepackedData.Header.Frequency, sizeof(ERHIShaderFrequency));

    write(DepackedData.Header.EntryPoint, sizeof(DepackedData.Header.EntryPoint));

    write(&DepackedData.Header.ShaderHash, sizeof(uint64_t));

    // Descriptor bindings

    uint32_t bindingCount = (uint32_t)DepackedData.Header.DescriptorBindings.size();

    write(&bindingCount, sizeof(uint32_t));

    for (auto& b : DepackedData.Header.DescriptorBindings)
    {
        write(&b, sizeof(DescriptorBindingInfo));
    }

    // Push constant

    write(&DepackedData.Header.bHasPushConstant, sizeof(bool));

    if (DepackedData.Header.bHasPushConstant)
    {
        write(&DepackedData.Header.PushConstant, sizeof(PushConstantInfo));
    }
    uint32_t uniformBufferCount = (uint32_t)DepackedData.Header.UniformBufferBindings.size();
    write(&uniformBufferCount, sizeof(uint32_t));
    for (auto& b : DepackedData.Header.UniformBufferBindings)
    {
        write(&b, sizeof(UniformBufferBindingInfo));
    }
    return true;
}

void GLSLCompiledBinaryResultPacker::Depack(const std::vector<char>& packedResult)
{
    size_t offset = 0;

    auto read = [&](void* dst, size_t size) -> bool
        {
            if (offset + size > packedResult.size()) return false;
            memcpy(dst, packedResult.data() + offset, size);
            offset += size;
            return true;
        };

    uint32_t glslSize = 0;
    if (!read(&glslSize, sizeof(uint32_t))) return;

    DepackedData.GLSLCode.resize(glslSize);
    if (glslSize > 0 && !read(DepackedData.GLSLCode.data(), glslSize))
    {
        DepackedData.GLSLCode.clear();
        return;
    }

    if (!read(&DepackedData.HeaderData.Frequency, sizeof(RHI::ERHIShaderFrequency))) return;
    if (!read(DepackedData.HeaderData.EntryPoint, sizeof(DepackedData.HeaderData.EntryPoint))) return;
    if (!read(&DepackedData.HeaderData.ShaderHash, sizeof(uint64_t))) return;

    uint32_t resourceCount = 0;
    if (!read(&resourceCount, sizeof(uint32_t))) return;

    DepackedData.HeaderData.Resources.resize(resourceCount);
    for (uint32_t i = 0; i < resourceCount; ++i)
    {
        if (!read(&DepackedData.HeaderData.Resources[i], sizeof(ResourceBindingInfo)))
        {
            DepackedData.HeaderData.Resources.clear();
            return;
        }
    }

    uint32_t uniformBufferCount = 0;
    if (!read(&uniformBufferCount, sizeof(uint32_t))) return;

    DepackedData.HeaderData.UniformBuffers.resize(uniformBufferCount);
    for (uint32_t i = 0; i < uniformBufferCount; ++i)
    {
        if (!read(&DepackedData.HeaderData.UniformBuffers[i], sizeof(UniformBufferBindingInfo)))
        {
            DepackedData.HeaderData.UniformBuffers.clear();
            return;
        }
    }
	uint32_t combinedBindingCount = 0;
    if (!read(&combinedBindingCount, sizeof(uint32_t))) return;
    DepackedData.HeaderData.CombinedBindings.resize(combinedBindingCount);
    for (uint32_t i = 0; i < combinedBindingCount; ++i)
	{
		if (!read(&DepackedData.HeaderData.CombinedBindings[i], sizeof(CombinedBindingInfo)))
		{
			DepackedData.HeaderData.CombinedBindings.clear();
			return;
		}
	}

    if (!read(&DepackedData.HeaderData.bHasPushConstant, sizeof(bool))) return;

    if (DepackedData.HeaderData.bHasPushConstant)
    {
        if (!read(&DepackedData.HeaderData.PushConstant, sizeof(PushConstantInfo)))
        {
            DepackedData.HeaderData.bHasPushConstant = false;
            return;
        }
    }
}
bool GLSLCompiledBinaryResultPacker::Pack(void* packSource, std::vector<char>& packedResultOut)
{
    if (!packSource) return false;

    GLSLPackSource* src = reinterpret_cast<GLSLPackSource*>(packSource);
    if (!src->Compiler) return false;

    DepackedData.HeaderData.Frequency = src->Frequency;
    strncpy(DepackedData.HeaderData.EntryPoint, src->EntryPoint.c_str(), sizeof(DepackedData.HeaderData.EntryPoint) - 1);
    DepackedData.HeaderData.EntryPoint[sizeof(DepackedData.HeaderData.EntryPoint) - 1] = '\0';
    DepackedData.GLSLCode = src->GLSLCode;
    DepackedData.HeaderData.ShaderHash = std::hash<std::string>()(DepackedData.GLSLCode);

    spirv_cross::Compiler* compiler = src->Compiler;
    auto resources = compiler->get_shader_resources();

    DepackedData.HeaderData.Resources.clear();
    DepackedData.HeaderData.UniformBuffers.clear();
    DepackedData.HeaderData.bHasPushConstant = false;

    auto addResource = [&](const spirv_cross::Resource& res, EGLSLShaderResourceType resourceType)
        {
            ResourceBindingInfo info{};
            if (compiler->has_decoration(res.id, spv::DecorationBinding))
                info.Binding = compiler->get_decoration(res.id, spv::DecorationBinding);
            else
                info.Binding = 0;

            const auto& typeInfo = compiler->get_type(res.type_id);
            info.Count = !typeInfo.array.empty() ? static_cast<uint32_t>(typeInfo.array[0]) : 1;
            info.Type = resourceType;

            std::string name = compiler->get_name(res.id);
            if (name.empty()) name = compiler->get_name(res.base_type_id);
            if (!name.empty()) strncpy_s(info.Name, name.c_str(), sizeof(info.Name) - 1);

            DepackedData.HeaderData.Resources.push_back(info);
        };

    for (const auto& ub : resources.uniform_buffers)
    {
        addResource(ub, EGLSLShaderResourceType::UniformBuffer);

        UniformBufferBindingInfo info{};
        if (compiler->has_decoration(ub.id, spv::DecorationBinding))
            info.Binding = compiler->get_decoration(ub.id, spv::DecorationBinding);

        std::string name = compiler->get_name(ub.id);
        if (name.empty()) name = compiler->get_name(ub.base_type_id);
        if (!name.empty()) strncpy_s(info.Name, name.c_str(), sizeof(info.Name) - 1);

        const auto& type = compiler->get_type(ub.base_type_id);
        info.Size = static_cast<uint32_t>(compiler->get_declared_struct_size(type));

        DepackedData.HeaderData.UniformBuffers.push_back(info);
    }

    for (const auto& sb : resources.storage_buffers)
        addResource(sb, EGLSLShaderResourceType::StorageBuffer);

    for (const auto& img : resources.sampled_images)
        addResource(img, EGLSLShaderResourceType::Texture);

    for (const auto& img : resources.separate_images)
        addResource(img, EGLSLShaderResourceType::Texture);

    for (const auto& sampler : resources.separate_samplers)
        addResource(sampler, EGLSLShaderResourceType::Sampler);

    for (const auto& img : resources.storage_images)
        addResource(img, EGLSLShaderResourceType::StorageImage);


    auto combinedImageSamplers = compiler->get_combined_image_samplers();
    for (const auto& combined : combinedImageSamplers) {
        CombinedBindingInfo info{};
        info.TextureBinding = compiler->get_decoration(combined.image_id, spv::DecorationBinding); 
        info.SamplerBinding = compiler->get_decoration(combined.sampler_id, spv::DecorationBinding);
        info.CombinedBinding = compiler->get_decoration(combined.combined_id, spv::DecorationBinding);
        DepackedData.HeaderData.CombinedBindings.push_back(info);
        
    }


    if (!resources.push_constant_buffers.empty())
    {
        auto& pcb = resources.push_constant_buffers[0];
        const auto& type = compiler->get_type(pcb.base_type_id);

        DepackedData.HeaderData.bHasPushConstant = true;
        DepackedData.HeaderData.PushConstant.Size = static_cast<uint32_t>(compiler->get_declared_struct_size(type));
        DepackedData.HeaderData.PushConstant.Binding = 0;
        DepackedData.HeaderData.PushConstant.bIsMappedToUniformBuffer = false;
    }

    std::sort(DepackedData.HeaderData.Resources.begin(), DepackedData.HeaderData.Resources.end(), [](const ResourceBindingInfo& a, const ResourceBindingInfo& b) { return a.Binding < b.Binding; });

    packedResultOut.clear();

    auto write = [&](const void* data, size_t size) { const char* c = reinterpret_cast<const char*>(data); packedResultOut.insert(packedResultOut.end(), c, c + size); };

    uint32_t glslSize = static_cast<uint32_t>(DepackedData.GLSLCode.size());
    write(&glslSize, sizeof(uint32_t));
    if (glslSize > 0) write(DepackedData.GLSLCode.data(), glslSize);

    write(&DepackedData.HeaderData.Frequency, sizeof(RHI::ERHIShaderFrequency));
    write(DepackedData.HeaderData.EntryPoint, sizeof(DepackedData.HeaderData.EntryPoint));
    write(&DepackedData.HeaderData.ShaderHash, sizeof(uint64_t));

    uint32_t resourceCount = static_cast<uint32_t>(DepackedData.HeaderData.Resources.size());
    write(&resourceCount, sizeof(uint32_t));
    for (const auto& resource : DepackedData.HeaderData.Resources)
        write(&resource, sizeof(ResourceBindingInfo));

    uint32_t uniformBufferCount = static_cast<uint32_t>(DepackedData.HeaderData.UniformBuffers.size());
    write(&uniformBufferCount, sizeof(uint32_t));
    for (const auto& buffer : DepackedData.HeaderData.UniformBuffers)
        write(&buffer, sizeof(UniformBufferBindingInfo));

    uint32_t combinedBindingCount = static_cast<uint32_t>(DepackedData.HeaderData.CombinedBindings.size());
	write(&combinedBindingCount, sizeof(uint32_t));
    for (const auto& binding : DepackedData.HeaderData.CombinedBindings)
		write(&binding, sizeof(CombinedBindingInfo));

    write(&DepackedData.HeaderData.bHasPushConstant, sizeof(bool));
    if (DepackedData.HeaderData.bHasPushConstant)
        write(&DepackedData.HeaderData.PushConstant, sizeof(PushConstantInfo));
    return true;
}

} // namespace RenderCore
