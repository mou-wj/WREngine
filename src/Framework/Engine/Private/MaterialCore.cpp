#include "MaterialCore.h"
#include "MaterialShaderParameter.h"
#include "VertexFactory.h"
#include "RHIApi.h"
#include "ShaderCompiler.h"
#include "Log.h"
#include <stdexcept>
#include <algorithm>
using namespace RenderCore;
namespace Engine {

    namespace
    {
        constexpr const char* ShadingModelNames[] = {"Unlit", "Lit", "Subsurface", "ClearCoat", "Anisotropic", "Cloth"};
        static_assert(std::size(ShadingModelNames) == static_cast<size_t>(EShadingModel::COUNT_MAX));
    }

    namespace
    {
        constexpr const char* BlendModeNames[] = {"Opaque", "Masked", "Translucent", "Additive"};
    }

    const char* GetBlendModeName(EBlendMode mode)
    {
        return BlendModeNames[static_cast<uint8_t>(mode)];
    }

    EBlendMode ParseBlendMode(std::string_view name)
    {
        for (size_t i = 0; i < std::size(BlendModeNames); ++i)
        {
            if (name == BlendModeNames[i])
            {
                return static_cast<EBlendMode>(i);
            }
        }
        throw std::invalid_argument("Unknown blend mode: " + std::string(name));
    }

    const char* GetShadingModelName(EShadingModel model)
    {
        const auto index = static_cast<size_t>(model);
        if (index >= std::size(ShadingModelNames))
        {
            throw std::invalid_argument("Invalid material shading model");
        }
        return ShadingModelNames[index];
    }

    EShadingModel ParseShadingModel(std::string_view name)
    {
        for (size_t index = 0; index < std::size(ShadingModelNames); ++index)
        {
            if (name == ShadingModelNames[index])
            {
                return static_cast<EShadingModel>(index);
            }
        }
        throw std::invalid_argument("Unknown material shading model: " + std::string(name));
    }

    void ModifyShaderCompilerEnvironment(
        const MaterialPermutationParameters& parameters,
        RenderCore::ShaderCompilerEnvironment& outEnvironment) {

        outEnvironment.SetDefine("MATERIAL_SHADING_MODEL", static_cast<int32_t>(parameters.ShadingModel));
    }

    namespace
    {
        void SetShaderJobInput(ShaderCompileJob& job, ShaderType& type, uint32_t permutationId,
            ERHIShaderPlatform platform, ShaderCompilerEnvironment environment)
        {
            job.Type = &type;
            job.PermutationId = permutationId;
            job.Input.VirtualSourceFilePath = type.SourceFile;
            job.Input.EntryPoint = type.EntryPoint;
            job.Input.Frequency = type.Frequency;
            job.Input.Platform = platform;
            job.Input.Environment = std::move(environment);
        }

        bool PrepareShaderJob(const MeshMaterialShaderKey& key, ShaderCompileJob& job,
            std::vector<const ShaderParametersMetadata*>& metadata)
        {
            auto* type = key.ShaderType;
            if (!type)
            {
                job.ErrorMessage = "Material shader type is null";
                return false;
            }

            MeshMaterialShaderPermutationParameters permutation{};
            permutation.Platform = static_cast<uint32_t>(key.Platform);
            permutation.PermutationId = static_cast<uint32_t>(key.PermutationId);
            permutation.MaterialParams = key.MaterialParameter;
            permutation.VFType = key.VF;
            if (type->ShouldCompilePermutation && !type->ShouldCompilePermutation(permutation))
            {
                job.ErrorMessage = "Material shader permutation is unsupported";
                return false;
            }

            ShaderCompilerEnvironment environment;
            environment.IncludePaths.push_back(Core::GetShaderFilesRootDir());
            if (key.VF)
            {
                VertexFactoryShaderPermutationParameters vfPermutation{key.VF, type, key.VertexFactoryFlags, key.Platform};
                if (!key.VF->ShouldCompile(vfPermutation))
                {
                    job.ErrorMessage = "VertexFactory permutation is unsupported";
                    return false;
                }
                metadata.push_back(key.VF->RootParametersMetadata);
                key.VF->ModifyCompilationEnvironment(vfPermutation, environment);
            }
            if (type->ModifyCompilationEnvironment)
            {
                type->ModifyCompilationEnvironment(permutation, environment);
            }

            metadata.push_back(type->RootParametersMetadata);
            SetShaderJobInput(job, *type, permutation.PermutationId, key.Platform, std::move(environment));
            job.ConstructCompiled = [factory = key.VF](const ShaderCompiledInitializer& initializer)
            {
                MeshMaterialShaderType::ShaderCompiledInitializer meshInitializer(
                    initializer.Type, initializer.Code, initializer.ParameterMap, initializer.PermutationId, factory);
                meshInitializer.bDeferRHIInitialization = initializer.bDeferRHIInitialization;
                return initializer.Type->ConstructCompiled(meshInitializer);
            };
            return true;
        }

        bool PrepareShaderJob(const MaterialShaderKey& key, ShaderCompileJob& job,
            std::vector<const ShaderParametersMetadata*>& metadata)
        {
            auto* type = key.ShaderType;
            if (!type)
            {
                job.ErrorMessage = "Material shader type is null";
                return false;
            }

            MaterialShaderPermutationParameters permutation{};
            permutation.Platform = static_cast<uint32_t>(key.Platform);
            permutation.PermutationId = static_cast<uint32_t>(key.PermutationId);
            permutation.MaterialParams = key.MaterialParameter;
            if (type->ShouldCompilePermutation && !type->ShouldCompilePermutation(permutation))
            {
                job.ErrorMessage = "Material shader permutation is unsupported";
                return false;
            }

            ShaderCompilerEnvironment environment;
            environment.IncludePaths.push_back(Core::GetShaderFilesRootDir());
            if (type->ModifyCompilationEnvironment)
            {
                type->ModifyCompilationEnvironment(permutation, environment);
            }

            metadata.push_back(type->RootParametersMetadata);
            SetShaderJobInput(job, *type, permutation.PermutationId, key.Platform, std::move(environment));
            return true;
        }

        bool InitMaterialShaderRHI(ShaderCompileJob& job)
        {
            if (!job.Result)
            {
                return false;
            }
            if (!job.Result->InitShaderRHI())
            {
                job.ErrorMessage = "Failed to initialize material RHI shader";
                LOG_ERROR("%s for %s (Permutation %u)", job.ErrorMessage.c_str(), job.Type->Name.c_str(), job.PermutationId);
                return false;
            }
            return true;
        }

        template<typename Key>
        void InitializeMaterialShaders(const std::vector<Key>& keys, std::unordered_map<Key, ShaderSP>& shaderMap)
        {
            std::vector<const ShaderParametersMetadata*> metadata;
            std::vector<ShaderCompileJob> jobs;
            std::vector<const Key*> jobKeys;
            for (const auto& key : keys)
            {
                if (shaderMap.contains(key))
                {
                    continue;
                }
                ShaderCompileJob job;
                if (PrepareShaderJob(key, job, metadata))
                {
                    jobs.push_back(std::move(job));
                    jobKeys.push_back(&key);
                }
            }

            ShaderCompiler::GenerateShaderParameterMetaDataSF(metadata);
            ShaderCompiler::CompileShaderJobs(jobs);
            for (size_t index = 0; index < jobs.size(); ++index)
            {
                if (InitMaterialShaderRHI(jobs[index]))
                {
                    shaderMap.emplace(*jobKeys[index], std::move(jobs[index].Result));
                }
            }
        }

        template<typename Key>
        Shader* CompileMaterialShader(const Key& key, std::unordered_map<Key, ShaderSP>& shaderMap, std::string& lastError)
        {
            std::vector<const ShaderParametersMetadata*> metadata;
            std::vector<ShaderCompileJob> jobs(1);
            auto& job = jobs.front();
            if (!PrepareShaderJob(key, job, metadata))
            {
                lastError = std::move(job.ErrorMessage);
                return nullptr;
            }

            ShaderCompiler::GenerateShaderParameterMetaDataSF(metadata);
            ShaderCompiler::CompileShaderJobs(jobs);
            if (!InitMaterialShaderRHI(job))
            {
                lastError = std::move(job.ErrorMessage);
                return nullptr;
            }

            auto* result = job.Result.get();
            shaderMap.emplace(key, std::move(job.Result));
            return result;
        }
    }

    void MeshMaterialShaderMap::Initialize()
    {
        const auto& shaderTypes = ShaderType::GetRegisterMap()[ShaderType::EShaderTypeFlag::MeshMaterial];
        const auto& factoryTypes = VertexFactoryType::GetRegisterMap();
        std::vector<MeshMaterialShaderKey> keys;
        for (const auto& [shaderName, shaderType] : shaderTypes)
        {
            auto* type = static_cast<MeshMaterialShaderType*>(shaderType);
            for (const auto& [factoryName, factory] : factoryTypes)
            {
                for (uint8_t model = 0; model < static_cast<uint8_t>(EShadingModel::COUNT_MAX); ++model)
                {
                    MaterialPermutationParameters material;
                    material.ShadingModel = static_cast<EShadingModel>(model);
                    for (int32_t permutation = 0; permutation < type->TotalPermutationCount; ++permutation)
                    {
                        for (uint32_t flags = 0; flags < factory->PermutationTotalCount; ++flags)
                        {
                            keys.emplace_back(type, factory, permutation, flags, material);
                        }
                    }
                }
            }
        }
        InitializeMaterialShaders(keys, m_ShaderMap);
    }

    void MeshMaterialShaderMap::Clear()
    {
        MaterialShaderParameterManager::Get().Release();
        m_ShaderMap.clear();
    }

    RenderCore::Shader* MeshMaterialShaderMap::GetShader(const MeshMaterialShaderKey& key)
    {
        m_LastError.clear();
        const auto it = m_ShaderMap.find(key);
        if (it != m_ShaderMap.end())
        {
            return it->second.get();
        }
        return CompileMaterialShader(key, m_ShaderMap, m_LastError);
    }

    void MaterialShaderMap::Initialize()
    {
        const auto& shaderTypes = ShaderType::GetRegisterMap()[ShaderType::EShaderTypeFlag::Material];
        std::vector<MaterialShaderKey> keys;
        for (const auto& [name, shaderType] : shaderTypes)
        {
            auto* type = static_cast<MaterialShaderType*>(shaderType);
            for (uint8_t model = 0; model < static_cast<uint8_t>(EShadingModel::COUNT_MAX); ++model)
            {
                MaterialPermutationParameters material;
                material.ShadingModel = static_cast<EShadingModel>(model);
                for (int32_t permutation = 0; permutation < type->TotalPermutationCount; ++permutation)
                {
                    keys.emplace_back(type, permutation, material);
                }
            }
        }
        InitializeMaterialShaders(keys, m_ShaderMap);
    }

    void MaterialShaderMap::Clear()
    {
        m_ShaderMap.clear();
    }

    RenderCore::Shader* MaterialShaderMap::GetShader(const MaterialShaderKey& key)
    {
        m_LastError.clear();
        const auto it = m_ShaderMap.find(key);
        if (it != m_ShaderMap.end())
        {
            return it->second.get();
        }
        return CompileMaterialShader(key, m_ShaderMap, m_LastError);
    }

    RenderCore::ShaderSP MeshMaterialShaderMap::GetShaderShared(const MeshMaterialShaderKey& key)
    {
        if (!GetShader(key)) return nullptr;
        return m_ShaderMap.at(key);
    }

    RenderCore::Shader* MaterialResource::GetMeshShader(MeshMaterialShaderKey key)
    {
        key.MaterialParameter.ShadingModel = m_ShadingModel;
        auto shader = GMeshMaterialShaderMap.GetShaderShared(key);
        if (!shader)
        {
            m_LastCompileState = EMaterialCompileState::Failed;
            m_LastError = GMeshMaterialShaderMap.GetLastError();
            if (m_LastError.empty()) m_LastError = "Material shader is unavailable";
            throw std::runtime_error(m_LastError);
        }
        m_LastCompileState = EMaterialCompileState::Ready;
        m_LastError.clear();
        auto* result = shader.get();
        if (std::find(m_ShaderReferences.begin(),m_ShaderReferences.end(),shader) == m_ShaderReferences.end())
            m_ShaderReferences.push_back(std::move(shader));
        return result;
    }

}