# Validation

在仓库根目录使用 Python 3.8 及以上版本的标准库运行。CMake 负责构建 GoogleTest 程序和生成素材，CTest 负责发现与执行用例。[解码脚本](Automation/run_decode_benchmark.py) 调用原生程序、用 FFmpeg 校验音画，Python 汇总 [Performance](../Utiles/Performance/README.md) 采集的数据。

## 模块布局

| 目录 | 内容 |
| --- | --- |
| [UnitTests/Framework](UnitTests/Framework/) | 框架、渲染、媒体、设备与 CPU 图像算子的 GoogleTest 用例 |
| [UnitTests/App](UnitTests/App/) | Qt 离屏 UI 测试和手动验证步骤 |
| [UnitTests/Utiles](UnitTests/Utiles/) | Performance 接口、Tracy 录制、校验与故障测试 |
| [Benchmarks](Benchmarks/) | Decode、Export、Resources 的独立程序和 Render 的调色性能场景 |
| [Automation](Automation/) | 统一入口的 Python 实现与可独立运行的验证脚本 |
| [Fixtures](Fixtures/) | FFmpeg 素材生成规则、HDR 辅助代码、JSON 配置和测试专用着色器 |

## 快速开始

按[构建说明](../README.md#windows-builds)准备 Windows x64 MSVC、Ninja、依赖和本地 Release 预设。更新 C++ 后先构建，`DecodeBenchmark` 是单独的可选目标。

```powershell
cmake --preset release
cmake --build --preset release --target all DecodeBenchmark
python validate.py unit
python validate.py benchmark --module decode
python validate.py all
python validate.py compare
```

目录迁移后需重新配置和构建一次。默认使用 `build/release`，缺少该目录的 CMake 缓存时尝试 `cmake-build-release`。可用 `--build` 指定其他构建目录。Visual Studio 多配置生成器可加 `--config Release`。程序优先读取构建缓存里的 CTest 路径，随后查找 `PATH`。

CMake 在构建目录下的 `Validation/UnitTests/<模块>` 和 `Validation/Benchmarks/<模块>` 生成程序，在 `Validation/Fixtures/media` 生成共享素材。UI 测试单独部署 Qt 和 FFmpeg。调色性能场景继续由 `HeisenbergFrameworkTests` 注册，支持 `--filter ColorGradePerformanceTest`。

单独构建 `DecodeBenchmark` 时会自动生成[解码素材](Fixtures/Decode.cmake)。C++ 采集计时和进程指标，`HEISENBERG_ENABLE_PERFORMANCE` 控制 Tracy 录制支持。自动化脚本的回归用例可用 `python -m unittest Validation.Automation.test_validation` 运行。

| 命令 | 执行范围 |
| --- | --- |
| `unit` | 串行执行所选构建注册的 CTest 用例，包含已启用的框架、设备、Performance 和 UI 测试。支持 `--filter` 正则表达式。 |
| `benchmark --module decode` | 运行 `default`、`cache`、`skip`、`prefetch`、`shared`、`native`。预热 1 轮，正式 5 轮。可用 `--rounds` 调整，`--gpu` 追加两种禁止软件回退的 D3D11VA 路径。 |
| `all` | 依次执行完整 `unit` 和解码基准。默认使用最近一次可比的成功报告。首次没有可比基线时，报告明确标记对比跳过。指定 `--baseline` 后对比必跑。 |
| `compare` | 读取最近一次成功的基准和之前最近的可比基线。可用 `--baseline` 和 `--candidate` 传入两次运行的目录或 `report.json`。 |

只运行 CPU 测试、快速检查解码或固定对比输入时，可分别使用以下命令。

```powershell
python validate.py unit --build build/cpu-debug --filter '^EffectGraph[.]'
python validate.py benchmark --module decode --rounds 1 --gpu
python validate.py benchmark --out build/reference
python validate.py all --baseline build/reference --out build/candidate
python validate.py compare --baseline build/reference --candidate build/candidate
```

## 独立验证脚本

`all` 默认执行已注册的 CTest 和解码基准，再进行历史对比。导出、资源、HDR 和 MLT 等专项验证按需运行。以下命令使用单配置 Release 构建，导出和资源脚本需要在 `PATH` 中找到 FFmpeg 和 ffprobe。HDR 脚本需要 Python 3.10 或更高版本。

```powershell
cmake --build --preset release --target ExportBenchmark ResourceBenchmark ResourcePlayback
python Validation/Automation/run_decode_benchmark.py --rounds 1 --out build/decode-check
python Validation/Automation/run_decode_integration.py --rounds 1 --out build/decode-integration
python Validation/Automation/compare_decode_throughput.py build/release/Validation/Benchmarks/Decode/DecodeBenchmark.exe --out build/decode-throughput
python Validation/Automation/run_export_benchmark.py --rounds 1 --out build/export-check
python Validation/Automation/run_resource_playback.py build/release/Validation/Benchmarks/Resources/ResourcePlayback.exe build/playback-check --rounds 1
python Validation/Automation/verify_hdr_outputs.py build/hdr-check --generate
```

更多参数见[解码](Benchmarks/Decode/DecodeBenchmark.md)、[导出](../Framework/Export/README.md)、[资源](../Framework/Resources/README.md)和 [HDR](../Framework/RenderEngine/ColorManagement/README.md)。

## 结果与退出码

每次运行写入独立的 `build/validation/<UTC 时间>-<命令>/`。自定义 `--out` 指向新目录。自动查找基线的范围是 `build/validation` 下的运行目录。

- `report.md` 汇总测试计数、异常用例、绝对指标和变化百分比。`report.json` 保存机器可读的结果和环境信息。
- `unit/ctest.log` 和 `unit/junit.xml` 保留逐例输出。单个用例按 CTest 规则跳过时会列出名称，零用例、全部跳过、缺失程序均视为执行错误。
- `decode/` 保留逐请求 CSV、标准错误日志、进程指标、`environment.json` 和 `summary.json`。每种模式每轮验证 300 次顺读和 209 次定位。汇总排除第 0 轮，峰值工作集取最大值，其他指标取各轮中位数。详见[解码测量边界](Benchmarks/Decode/DecodeBenchmark.md)。

对比核对素材、请求和音画摘要、构建配置、操作系统、CPU、FFmpeg、场景及轮数。GPU 场景还核对显卡和驱动。允许源码和程序摘要不同。变化按 `(本次值 - 基线值) / 基线值` 计算，基线为零时百分比留空。目前只报告变化，未设性能回归阈值。

退出码 `0` 表示必跑项完成并通过，`1` 表示测试或解码校验失败，`2` 表示参数、环境、执行或对比输入错误。缺少必跑项时，`all` 返回非零并保留已完成阶段的结果。
