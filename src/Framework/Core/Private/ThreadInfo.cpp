#include "ThreadInfo.h"
namespace Core {

	namespace
	{
		thread_local bool bRenderThread = false;
	}

	void InitRenderThreadId()
	{
		bRenderThread = true;
	}
	bool IsInRenderThread()
	{
		return bRenderThread;
	}

}

