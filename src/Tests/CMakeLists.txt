# Generic file variable names so this template is reusable for other libraries.
# Place your public headers in PublicHeader/ and private sources/headers in Private/
file(GLOB_RECURSE HEADERS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.hpp"
)

file(GLOB_RECURSE MODULE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp" # top-level cpp if any
)
add_executable(Tests ${HEADERS} ${MODULE_SOURCES})
target_link_libraries(Tests PRIVATE Engine SlateCore Application Core RHIVulkan Renderer RHIOpenGL RHIDirectX12)
# Exercise the same visualization passes without loading the Editor or ImGui.
target_sources(Tests PRIVATE ../Editor/GIViewer/Private/GIViewerDebugPasses.cpp)
target_include_directories(Tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ../Editor/GIViewer/Private ../Framework/Renderer/Private)

# Volume benchmarks use the native Vulkan queue for timestamp markers.
set_source_files_properties(VolumeRenderTest.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/../Framework/RHIVulkan/Private")
