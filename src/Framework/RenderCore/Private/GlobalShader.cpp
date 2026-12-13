#include "GlobalShader.h"
#include "ShaderCompiler.h"
#include "RHIApi.h"
#include "PathInfo.h"
#include "Log.h"

namespace RenderCore{

    // static members

    GlobalShaderMap GShaderMap;

    Shader* GlobalShaderMap::GetShader(ShaderType* shaderType, ShaderPermutationId id)
    {
        auto it = m_ShaderMap.find(shaderType);
        if (it != m_ShaderMap.end()) {
            auto shaderIt = it->second.find(id);
            if (shaderIt != it->second.end()) {
                return shaderIt->second.get();
            }
        }
        return nullptr;
    }

    bool GlobalShaderMap::Initialize()
    {
        if (m_bIsInitialized)
        {
            return true;
        }

        const auto platform = GShaderPlatform;
        const auto& globalTypes = ShaderType::GetRegisterMap()[ShaderType::EShaderTypeFlag::Global];
        std::vector<const ShaderParametersMetadata*> parameterHeaders;
        parameterHeaders.reserve(globalTypes.size());
        for (const auto& [name, shaderType] : globalTypes)
        {
            if (shaderType && shaderType->TotalPermutationCount > 0 && shaderType->RootParametersMetadata)
            {
                parameterHeaders.push_back(shaderType->RootParametersMetadata);
            }
        }
        ShaderCompiler::GenerateShaderParameterMetaDataSF(parameterHeaders);

        std::vector<ShaderCompileJob> jobs;
        const auto shaderRoot = Core::GetShaderFilesRootDir();
        for (const auto& [name, shaderType] : globalTypes)
        {
            if (!shaderType)
            {
                continue;
            }

            for (int32_t permutationId = 0; permutationId < shaderType->TotalPermutationCount; ++permutationId)
            {
                ShaderPermutationParameters permutation{static_cast<uint32_t>(platform), static_cast<uint32_t>(permutationId)};
                if (shaderType->ShouldCompilePermutation && !shaderType->ShouldCompilePermutation(permutation))
                {
                    continue;
                }

                auto& job = jobs.emplace_back();
                job.Type = shaderType;
                job.PermutationId = permutation.PermutationId;
                job.Input.VirtualSourceFilePath = shaderType->SourceFile;
                job.Input.EntryPoint = shaderType->EntryPoint;
                job.Input.Frequency = shaderType->Frequency;
                job.Input.Platform = platform;
                job.Input.Environment.IncludePaths.push_back(shaderRoot);
                if (shaderType->ModifyCompilationEnvironment)
                {
                    shaderType->ModifyCompilationEnvironment(permutation, job.Input.Environment);
                }
            }
        }

        ShaderCompiler::CompileShaderJobs(jobs);

        // All CPU work has completed. Create backend resources on the initialization thread.
        for (auto& job : jobs)
        {
            if (!job.Result)
            {
                continue;
            }
            if (!job.Result->InitShaderRHI())
            {
                LOG_ERROR("Failed to initialize RHI shader %s (Permutation %u)", job.Type->Name.c_str(), job.PermutationId);
                continue;
            }
            m_ShaderMap[job.Type][job.PermutationId] = std::move(job.Result);
        }

        m_bIsInitialized = true;
        return true;
    }

    void GlobalShaderMap::Clear()
    {
        m_ShaderMap.clear();
        m_bIsInitialized = false;
    }

} // namespace RenderCore

