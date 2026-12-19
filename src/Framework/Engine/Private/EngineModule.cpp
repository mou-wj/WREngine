#include "EngineModule.h"
#include <thread>
#include "IEngine.h"
#include "DistanceFieldMgr.h"
#include "AssetManager.h"
#include "AssetResourceMgr.h"
#include "EnvironmentLightResourceManager.h"
#include "RenderThread.h"
namespace Engine {

    // Engine.dll is loaded on the host control thread before any worker is started.
    static const auto EngineThread = std::this_thread::get_id();
    bool IsInEngineThread() { return std::this_thread::get_id() == EngineThread; }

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
