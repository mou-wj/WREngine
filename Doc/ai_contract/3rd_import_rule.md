# 第三方库引入约定

新增、升级或调整依赖前，阅读 [BuildDeps.py](../../BuildDeps.py)、[同类配置](../../config/3rds)、[根 CMake](../../CMakeLists.txt) 和实际消费模块的 CMake。本文按当前脚本的行为说明字段，修改脚本时同步核对本约定。代码和文档变更仍遵守 [代码契约](code_rule.md) 和 [文档契约](doc_rule.md)。

## 1. 先选引入方式

| 需要的产物 | `type` | 脚本生成的 CMake 信息 | 参考配置 |
| --- | --- | --- | --- |
| 上游可安装的 CMake 包，含提供导入目标的纯头文件库 | `remote_source_prebuild` | 按配置追加 `CMAKE_PREFIX_PATH` | [tinygltf](../../config/3rds/tinygltf.json)、[pybind11](../../config/3rds/pybind11.json) |
| 从远端选取文件，交给工程目标编译 | `remote_source_imported` | 头文件、源文件列表和目录变量 | [imgui](../../config/3rds/imgui.json) |
| 从已有本地目录选取文件 | `local_source_imported` | 同上 | [glad](../../config/3rds/glad.json) |
| 已安装的 SDK、预编译库或仅运行时 DLL | `manual` | 按组件生成导入目标，按需生成运行库变量 | [Vulkan](../../config/3rds/vulkan.json)、[DXC](../../config/3rds/directx-shader-compiler.json)、[RenderDoc](../../config/3rds/renderdoc.json) |

优先选现有方式。新增依赖先写一份 `config/3rds/<库名>.json`，再修改消费模块。不要在模块里重复下载，不把本机绝对路径写入配置，也不要手改生成文件。若上游没有安装目标，先核对其源码能否按文件导入。

## 2. 配置发现、顺序与路径

1. 从根目录执行 `python BuildDeps.py`。脚本以自身目录为项目根，读取 `config/3rds` 直属的 UTF-8 JSON 文件。文件名用于定位，`name` 才是依赖键和远端源码目录名。名称须唯一，注意大小写。脚本按字典建图，重复名可能覆盖。引用现有库时沿用配置中的实际名称，例如 [nlohmann_json.json](../../config/3rds/nlohmann_json.json) 使用 `nlohmnn_json`。
2. 显式填写 `type`、`ignore` 和顶层 `dependencies`。省略 `type` 时准备阶段默认预构建，但生成阶段没有相同默认值。未知类型也不会生成可用条目。没有前置依赖用 `[]`。拓扑排序先于 `ignore` 过滤，缺失依赖和循环都会报错。被忽略的项参与排序但不安装、不生成配置，不能依赖它提供产物。
3. 顶层 `dependencies` 只决定准备顺序。[SPIRV-Cross](../../config/3rds/spirv-cross.json) 依赖 [SPIRV-Tools](../../config/3rds/spirv-tools.json)，[glslang](../../config/3rds/glslang.json) 当前被忽略。上游 CMake 如需前置库的搜索路径，应通过配置参数传递。CMake 链接和应用启动依赖分别由消费目标与 [apps.json](../../src/Lancher/apps.json) 表达。
4. `install_layout.root` 指定安装前缀。脚本读取的子目录为相对路径时拼到 root，绝对路径直接使用。明确设置 root，避免空路径落到工作目录。路径占位符只在脚本调用 `expand_placeholders` 的位置生效。

| 写法 | 含义 |
| --- | --- |
| `${PROJECT_DIR}` | 仓库根目录 |
| `${INSTALL_DIR}` | 仓库下的 `deps/install` |
| `${CONFIG}` | 当前 Debug 或 Release，未传配置的展开调用默认 Release |
| `${ENV:变量名}` | 当前进程环境变量，缺失时展开为空，运行前检查路径 |
| `${SYSTEM_PATH}` | 仅用于手动库的系统路径查找，见第 5 节 |

远端库共用 `clone_remote_source`。设置 `source.git`，固定版本优先用 `source.tag`，其次取 `source.branch`，均未设置时取 main。脚本按单分支、深度 1 克隆到 `deps/<name>`。额外仓库写在 `source.extra_repos` 数组，每项提供 `git`、`branch`、相对主库的 `path`。该分支直接读取 `branch`，不读取 `tag`。已有主库目录时不会重新拉取或补齐附加仓库。

## 3. 远端 CMake 安装包

- `compiler` 可按 `windows`、`linux`、`macos` 填写。非空 `cmake_generator` 和 `cmake_toolset` 分别传给 `-G`、`-T`。`preferred` 只设置子进程环境变量 `BUILD_PREFERRED_COMPILER`。工程根 CMake 当前仅在 Windows 继续配置。
- 脚本分别在 `deps/build/<name>/Debug`、`Release` 配置，自动传入 `CMAKE_INSTALL_PREFIX` 和 `CMAKE_BUILD_TYPE`，再追加 `build_config.configure_args` 中的字符串。不要重复指定冲突的安装前缀。`cmake_options` 当前未读取。按需关闭示例、测试，保留安装规则。脚本调用 `cmake --build` 并指定配置和 `install` 目标，按主机 CPU 数并行。
- 通常用 `${INSTALL_DIR}/<name>/${CONFIG}` 分开安装。前缀目录只要非空就跳过该配置，不校验版本、文件完整性或参数变化。升级时先检查本地源码版本和修改，再分别核对源码、构建目录、安装前缀及消费端 CMake 缓存。不要直接清理整个依赖目录。
- 生成文件只按 `CMAKE_BUILD_TYPE` 的 Debug、Release 条件追加前缀。消费模块调用 `find_package` 并链接上游导入目标。Visual Studio 的 `--config` 决定构建配置，配置阶段仍需指定匹配的 `-DCMAKE_BUILD_TYPE`，建议分开构建目录。检查包目录是否指向预期安装树，防止命中其他版本。

### pybind11 示例

[pybind11.json](../../config/3rds/pybind11.json) 固定 [v3.1.0](https://github.com/pybind/pybind11/tree/v3.1.0)。上游安装目标会一起安装完整的头文件树、版本文件和 CMake 目标。预构建阶段设 `PYBIND11_INSTALL=ON`、`PYBIND11_TEST=OFF`、`PYBIND11_NOPYTHON=ON`，此时只准备包。消费端单独查找与目标架构匹配的 Python 解释器和嵌入开发组件。引擎 DLL 嵌入解释器使用以下配置。

```cmake
find_package(Python 3.11 REQUIRED COMPONENTS Interpreter Development.Embed)
find_package(pybind11 3.1.0 EXACT CONFIG REQUIRED)
target_link_libraries(Script PUBLIC Engine PRIVATE pybind11::embed)
```

部署细节见 [Script 的构建与部署](../specification/script_spec.md#构建与部署)。安装 pybind11 不会安装 CPython。嵌入验证要检查 Python 运行库、标准库导入和解释器关闭。生成供 Python 导入的扩展属于另一种消费场景，不要将引擎的模块 DLL 当作 Python 扩展。

## 4. 按文件导入源码

远端使用第 2 节的 Git 配置。本地使用 `source.location`，推荐以 `${PROJECT_DIR}` 为起点。源目录必须存在。两种方式均使用以下规则。

- `import_info.headers`、`import_info.sources` 逐个列出源目录内的相对文件路径。复制阶段不展开列表中的占位符、通配符或目录。缺少文件会失败。保留子目录层级，使用 `copy2` 复制到 `install_layout.include`、`install_layout.source`。每次执行都会复制清单文件，不会自动清除旧文件。
- 变量前缀将 `name` 中的连字符和点替换为下划线后转大写。生成 `<前缀>_SOURCE_ROOT`、`_INCLUDE_DIR`、`_HEADER_FILES`、`_SOURCE_FILES`。SOURCE_ROOT 对应安装 root。前两个目录变量会切换 Debug，两个文件列表始终按 Release 路径生成，因此当前做法是两种配置共享同一份源码安装目录。
- 消费方显式加入编译文件和 include 目录。核对同一实现只编译一次，过滤不用的后端。参见 [ImGuiSlate](../../src/Framework/ImGUISlate/CMakeLists.txt) 和 [RHIOpenGL](../../src/Framework/RHIOpenGL/CMakeLists.txt)。

## 5. 手动导入已有库

`manual` 只生成 CMake 声明。先确认 SDK、库文件、环境变量和运行库已就绪。

- `manual_info.include_dirs` 相对 Release 根目录拼接，条目本身没有通用占位符展开。`common_defines` 和头文件目录作为可链接导入目标的接口属性发布。把环境变量放在 `install_layout.root` 中。
- `manual_info.components` 用组件名作键。每个组件分别设置 `lib` 和 `runtime`，其中 `debug`、`release` 是路径数组。每个配置的目标属性只取首个非空文件，多份链接库应拆分组件。组件的 `dependencies` 写入 `INTERFACE_LINK_LIBRARIES`，使用 CMake 可识别的目标名或库名。
- 有链接库才创建 `Deps::<name>::<组件名>`。同时提供运行库时为 SHARED，仅提供链接库时为 STATIC。Windows 的链接库写入 `IMPORTED_IMPLIB_<配置>`，运行库写入 `IMPORTED_LOCATION_<配置>`。当前 STATIC 分支也写入前者，引入纯静态库时须验证实际链接。脚本在非 Windows 上将两者都写入 LOCATION，不能据此推定其他平台已可用。
- `lib.PathMode` 与 `runtime.PathMode` 独立，默认 relative。absolute 使用展开后的路径，脚本也兼容旧拼写 absolite。system_path 或 absolute 下含 `${SYSTEM_PATH}` 的条目按 PATH 顺序搜索，先检查相对路径，再检查文件名。找不到时会返回候选路径，生成成功不代表文件存在。缺少后缀时 Windows 补 `.lib`、`.dll`，其他平台补 `.a`、`.so`。
- 只要有运行库条目，就汇总所有非空运行库并生成 `<前缀>_INCLUDE_DIRS`、`_DLLS_RELEASE`、`_DLLS_DEBUG` 和 `_DLLS`。最后一项在 Debug 选 Debug，其余选 Release。仅运行库的组件不产生链接目标。示例见 [RHI 使用 RenderDoc](../../src/Framework/RHI/CMakeLists.txt)、[RenderCore 使用 DXC](../../src/Framework/RenderCore/CMakeLists.txt) 和 [RHIVulkan 使用 Vulkan](../../src/Framework/RHIVulkan/CMakeLists.txt)。

## 6. 消费、验证与提交检查

1. 核对版本、拓扑顺序和安装树。执行 `python BuildDeps.py`，确认末尾成功并检查生成的 `cmake/Find3rdsGenerated.cmake`。生成文件由根 CMake 引入。[忽略规则](../../.gitignore) 已排除该文件和 `deps`。提交配置及消费端的必要变动，遵守仓库提交授权约定。
2. 按[构建与模块启动](../key_implemetion/performance/09-module-build-and-startup.md)区分构建依赖和运行时模块。具体实现依赖优先 PRIVATE，只有公共接口确实暴露依赖时才传播。按需使用 [Functions.cmake](../../cmake/Functions.cmake) 的 `_3rds_copy_runtime_deps` 复制目标运行库，或用 `_3rds_postbuild_copy_dlls` 传入已展开的 DLL 列表。后者的[复制脚本](../../cmake/private/_3rds_copy_dll_set.cmake)对缺失文件仅告警。
3. 分别配置、编译实际消费端，验证使用的包和运行目录中的 DLL。动态模块另外检查加载、注册、启动、调用和逆序关闭。只验证编译不能推断运行结果。以下以 Script 的 Debug 构建为例，Release 使用独立目录并同时更换两个配置参数。

```powershell
python BuildDeps.py
cmake -S . -B out/build/script-debug -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=Debug
cmake --build out/build/script-debug --config Debug --target Script
```
