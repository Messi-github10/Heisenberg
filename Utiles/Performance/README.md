# Performance 第一阶段

Windows x64，C++20。只在独立测试程序中接入。保留仓库中的 `Dependence/Tracy`（Tracy 0.15.0，提交 `2388205c734a67141f124e3c68e8f0eb5793432e`），使用同版本的 Tracy Profiler 查看文件。

## 构建与自测

在可使用 Visual Studio 2026 和 CMake 的 PowerShell 中，从项目根目录执行以下命令。

```powershell
cmake -S . -B build/perf-on -G "Visual Studio 18 2026" -A x64 -DHEISENBERG_BUILD_UI=OFF -DBUILD_TESTING=ON -DHEISENBERG_ENABLE_PERFORMANCE=ON
cmake --build build/perf-on --config RelWithDebInfo --target PerformanceTest --parallel 6
ctest --test-dir build/perf-on -C RelWithDebInfo -R '^Performance[.]' --output-on-failure
```

关闭验证使用独立目录 `build/perf-off` 和 `-DHEISENBERG_ENABLE_PERFORMANCE=OFF`，重复以上步骤。默认关闭，埋点参数不会求值。

首次配置需要获取 GoogleTest。启用录制测试还需要 Tracy 源码、Capstone、Zstd 和 PPQSort。已有源码时，可设置 CMake 变量 `FETCHCONTENT_SOURCE_DIR_GOOGLETEST`、`FETCHCONTENT_SOURCE_DIR_TRACY_TOOLS`、`FETCHCONTENT_SOURCE_DIR_CAPSTONE`、`FETCHCONTENT_SOURCE_DIR_ZSTD`、`FETCHCONTENT_SOURCE_DIR_PPQSORT` 指向各自源码根目录。对应版本为 v1.15.2、上述 Tracy 提交、6.0.0-Alpha11、v1.6.0、v1.0.6。

## 查看结果

CTest 在 `build/perf-on/Tests/Performance/Captures` 保留独立的 CPU、GPU 和合并录制文件。校验器通过 TracyServer 回读事件，只有测试工具链接该库。支持 Vulkan 1.1、时间戳和有效设备 LUID 的 Windows 机器可执行完整测试。缺少这些条件时检查 CTest 的跳过项。

也可在以下目录手动运行，输出文件需使用新名称。

```powershell
Set-Location build/perf-on/Tests/Performance/RelWithDebInfo
./PerformanceTest.exe --PerformanceAnalyze --out=sample.tracy
./PerformanceVerify.exe sample.tracy all
```

## 接口约定

- 链接 `Performance`，包含 `<Utiles/Performance/Performance.hpp>`。将客户端 DLL 和采集程序部署到调用方可执行文件旁。单个进程使用一次录制会话，主线程调用 `Performance::initialize(argc, argv)`，退出前结束所有埋点、线程及 GPU 上下文，再调用 `Performance::shutdown()` 并检查返回值。
- 作用域宏独占一行，放在花括号内。区间、内存池和曲线名称使用静态字符串。分配与释放使用同一池名地址。仅上报真实分配，不能用逻辑别名重复计数。
- GPU 使用 `<Utiles/Performance/Gpu.hpp>`。绑定正确设备的 LUID，使用可重置的独立主命令缓冲初始化上下文。由调用方同步队列，在必定提交的录制区间使用 `PERF_GPU_SCOPE`，定期调用 `collect`，最终回收也需要提交。测试使用队列等待以便重复利用单个缓冲。
- 每 500 毫秒采样当前进程工作集、私有提交量和选中适配器的 DXGI 本地段用量与预算，单位为字节。集显可能使用共享内存。上述数值与显式上报的分配存在重叠，不能相加。
