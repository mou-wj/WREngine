
#include "Loop.h"
#include <exception>
#include "Log.h"
int main(int argc, char** argv) {
    try {
        if (Loop::Init(argc, argv)) Loop::Run();
        Loop::Shutdown();
        return 0;
    }
    catch (const std::exception& error) {
        LOG_ERROR("Launcher failed: %s", error.what());
        Loop::Shutdown();
        return 1;
    }
}
