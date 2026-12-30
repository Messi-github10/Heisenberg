# Performance 性能分析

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

CTest 在 `build/perf-on/Validation/UnitTests/Utiles/Captures` 保留独立的 CPU、GPU 和合并录制文件。校验器通过 TracyServer 回读事件，只有测试工具链接该库。支持 Vulkan 1.1、时间戳和有效设备 LUID 的 Windows 机器可执行完整测试。缺少这些条件时检查 CTest 的跳过项。

构建 `PerformanceTest` 时还会生成仅供故障测试使用的 `PerformanceCaptureStub`。它能模拟进程启动后不连接，以及让真实采集工具在应用退出前主动断开。其他用例覆盖重复注册、GPU 作用域提前释放、拒绝覆盖已有文件、无效输出目录和录制结束时写盘失败。运行这些用例时出现对应的标准错误输出是预期行为。

也可在以下目录手动运行，输出文件需使用新名称。

```powershell
Set-Location build/perf-on/Validation/UnitTests/Utiles/RelWithDebInfo
./PerformanceTest.exe --PerformanceAnalyze --out=sample.tracy
./PerformanceVerify.exe sample.tracy all
```

## 模块与生命周期

[Benchmark.hpp](Benchmark.hpp) 为独立基准程序提供同步测量。`BenchmarkTimer` 使用单调时钟，`lapUs()` 让相邻区间共享同一计时边界。`processMetrics()` 返回当前进程的 CPU 时间、峰值工作集、私有提交和句柄数。`localVideoBytes()` 查询指定 D3D11 设备的 DXGI 本地段用量。两项查询失败时返回空值。基准程序可在 Tracy 录制开关关闭时使用这些接口。

业务目标链接 `Performance`，包含 `<Utiles/Performance/IPerformance.hpp>`。启用分析的可执行程序需要在同目录部署客户端 DLL 和采集程序。只有后端目标 `PerformanceTracy` 编译 `TracyContext.cpp` 时需要 Tracy SDK。测试校验器单独使用 TracyServer。

```cpp
#include <Utiles/Performance/IPerformance.hpp>

void decode() {
    PERF_FUNCTION();
    {
        PERF_SCOPE("DecodeFrame");
        // 执行解码
    }
    PERF_FRAME();
}
```

- 主线程调用 `Performance::initialize(argc, argv)`。无启动参数时不注册实例。传入 `--PerformanceAnalyze` 时由模块内部创建并注册默认实现。注册层和后端均拒绝重复启动。关闭编译选项时显式录制请求返回 false。
- `Performance::active()` 表示存在已注册的实例。`Performance::isConnected()` 表示采集端仍在连接。录制中断后，前者仍为 true，后者变为 false，模块报告一次断开并停止内存采样。此时仍需调用 `shutdown()` 清理，返回 false 表示未完整录制。当前会话不会自动重连。
- 测试可改用 `Performance::registerInstance(std::move(instance), options)` 注入 `IPerformance` 实现。注册接口取得所有权，初始化成功后才发布实例。重复注册会被拒绝，初始化失败会调用该实例的 `shutdown()`。
- 结束工作线程、计时作用域和 GPU 上下文后，主线程调用 `Performance::shutdown()`。仍有作用域或 GPU 句柄持有实例时会返回 false 并保留注册。释放后可再次关闭。若已注销但返回 false，请检查录制进程和输出文件。
- 默认实现将事件分发给 CPU、GPU、内存和显存组件。两个内存组件共用一个采样线程，关闭时先停止线程，再退出采集并等待文件写完。

## 埋点约定

- 作用域宏独占一行，放在花括号内。区间、内存池和曲线名称使用静态字符串。分配与释放使用同一池名地址。仅上报真实分配，不能用逻辑别名重复计数。
- Vulkan 调用方额外链接 `volk` 并包含 `<Utiles/Performance/GpuPerformance.hpp>`。用 `Performance::monitorAdapter` 绑定当前设备的 LUID，使用可重置的独立主命令缓冲构造 `Performance::GpuPerformance`，传入实际队列族的 `timestampValidBits`。由调用方同步队列，在必定提交的录制区间使用 `PERF_GPU_SCOPE`，定期调用 `collect`，最终回收也需要提交。销毁 GPU 对象前等待相关命令完成，之后再销毁设备。
- `PERF_GPU_SCOPE` 持有计时上下文直到写完结束时间戳。调用方仍须保持 GPU 对象、命令池和设备有效，直至命令执行和最终回收完成。
- 每 500 毫秒采样当前进程工作集、私有提交量和选中适配器的 DXGI 本地段用量与预算。四条曲线以字节记录，Tracy Profiler 按内存格式显示。集显可能使用共享内存。上述数值与显式上报的分配存在重叠，不能相加。
