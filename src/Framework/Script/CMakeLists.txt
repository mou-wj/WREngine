find_package(Python 3.11 REQUIRED COMPONENTS Interpreter Development.Embed)
find_package(pybind11 3.1.0 EXACT CONFIG REQUIRED)

file(GLOB_RECURSE MODULE_SOURCES CONFIGURE_DEPENDS Private/*.cpp Private/*.h PublicHeader/*.h)
add_library(Script SHARED ${MODULE_SOURCES})
target_include_directories(Script PUBLIC PublicHeader PRIVATE Private)
target_link_libraries(Script PUBLIC Engine PRIVATE pybind11::embed)
_define_export_macro(Script)
_3rds_copy_runtime_deps(Script "${BINARY_DIR}")

if(MSVC)
    target_compile_options(Script PRIVATE /W4 /permissive- /bigobj)
endif()

# Use the standard library of the interpreter selected by FindPython.
set(SCRIPT_HOME "${BINARY_DIR}/Python")
get_filename_component(PYTHON_PREFIX "${Python_STDLIB}" DIRECTORY)
file(COPY "${Python_STDLIB}/" DESTINATION "${SCRIPT_HOME}/Lib"
    PATTERN "site-packages" EXCLUDE PATTERN "__pycache__" EXCLUDE
    PATTERN "test" EXCLUDE PATTERN "idlelib" EXCLUDE PATTERN "ensurepip" EXCLUDE)
file(COPY "${PYTHON_PREFIX}/DLLs" "${PYTHON_PREFIX}/LICENSE.txt" DESTINATION "${SCRIPT_HOME}")
configure_file(Private/Python/SceneOperations.py "${SCRIPT_HOME}/SceneOperations.py" COPYONLY)
configure_file(Private/Python/Runtime.py "${SCRIPT_HOME}/Runtime.py" COPYONLY)

add_executable(ScriptTests EXCLUDE_FROM_ALL Tests/ScriptTests.cpp)
target_link_libraries(ScriptTests PRIVATE Script)
