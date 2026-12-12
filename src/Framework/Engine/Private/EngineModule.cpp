#include "EngineModule.h"
#include "IEngine.h"
#include "DistanceFieldMgr.h"
#include "AssetManager.h"
#include "AssetResourceMgr.h"
#include "EnvironmentLightResourceManager.h"
#include "RenderThread.h"
namespace Engine {

    std::unique_ptr<Engine> EngineObj;
    EngineModule::EngineModule() {

    }
    EngineModule::~EngineModule() {

    }

    void EngineModule::StartupModule()
    {
        EngineObj = std::make_unique<IEngine>();
        EngineObj->Init();
        RenderCore::StartRenderThread();
        m_bLoaded = true;
        RenderCore::ExecuteSync("Initialize engine render resources", [] { GDistanceFieldMgr.Initialize(); });
    }

    void EngineModule::ShutdownModule()
    {
        AssetManager::Get().Shutdown();
        if (EngineObj)
        {
            EngineObj->Shutdown();
            EngineObj.reset();
        }
        RenderCore::EnqueueRenderCommand("Release engine render resources", []
        {
            EnvironmentLightResourceManager::Get().Clear();
            AssetResourceMgr::Clear();
            GDistanceFieldMgr.Release();
        });
        RenderCore::StopRenderThread();
        m_bLoaded = false;
    }

    bool EngineModule::IsLoaded() const {
        return m_bLoaded;
    }


    IMPLEMENT_SIMPLE_MODULE(EngineModule, "Engine")

    Engine* GetEngineInstance() {
        return EngineObj.get();
    }
}
