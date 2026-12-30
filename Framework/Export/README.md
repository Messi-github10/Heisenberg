# 导出引擎

## 调用入口

桌面端通过 `ExportEngine` 启动任务，保留原有的 `ExportRequest` 和回调。默认导出完整时间线，使用软件编码、AAC 和 MP4。简化请求的 `videoCodec` 可留空，SDR 工程默认 H.264，托管 HDR 视频输出默认按工程的 PQ 或 HLG 制式使用 HEVC Main10。指定 H.264 与 HDR 默认制式冲突时，预检会拒绝。要从 HDR 工程导出 SDR，可在 `configuration` 中显式设置 SDR 目标。界面可以指定区间、单独输出画面或声音、暂停、继续和取消。更完整的配置由 C++ API 提供。

`ExportRequest::configuration` 一旦赋值，就接管旧请求中的输出字段和解码偏好。工程和效果图仍由请求提供。`freezeExport` 捕获计划、效果、LUT、素材版本及受保护路径。也可以直接传入已构建的 `ExportSessionConfig`，此时调用者应在 `protectedPaths` 中补充计划外的工程文档和其他素材。

```cpp
ExportRequest request;
request.snapshot = project.snapshot();
auto& config = request.configuration.emplace();
config.range = {300, 360};
auto& video = config.targets.emplace_back();
video.outputPath = "D:/Exports/film.mp4";
video.exportPreset = "1080p";
auto& audio = config.targets.emplace_back();
audio.outputPath = "D:/Exports/mix.m4a";
audio.video = false;

ExportSession session(freezeExport(std::move(request)));
auto report = session.preflight();
if (!report.ok()) throw std::runtime_error(report.errors.front().reason);
auto ready = session.start();
auto final = session.completion();
// 在控制线程保留会话。以下等待适用于非 UI 调用方。
const auto& startup = ready.get();
const auto& result = final.get();
session.wait();
```

- 区间采用工程帧号，包含起点，排除终点。省略终点表示导出到时间线结束。示例在 30 fps 下交付 60 帧和每声道 96,000 个 48 kHz 有效采样。输出从零开始。时间换算见 [ExportTimeline](Timing/ExportTimeline.cpp)。
- `resolveExport` 只计算规格。`preflight` 检查依赖及当前能力，不创建输出文件。`pending` 列出需要在实际打开或取帧时确认的项目。正式启动会重新检查。
- 每个会话只启动一次。`Ready` 表示输出端已准备好。写头、读取、编码、封装和提交仍可能失败。以 `completion()` 的终态为准。`wait()` 同时等待回调返回和线程回收。析构会请求取消并等待。
- 回调属于本次启动，在锁外执行。UI 应投递回主线程，并检查 `sessionId`。不要在回调中同步等待本次导出的 future。暂停请求由工作线程在安全边界确认，进入 `Committing` 后拒绝取消。

## 输出配置

| 项目 | 支持范围和限制 |
| --- | --- |
| 文件 | MP4、MOV，M4A 限纯音频。默认禁止覆盖。每目标写同目录临时文件，检查写尾和关闭，再按声明顺序提交。多文件可能部分提交，逐项查看 `result.targets` |
| 视频 | 不透明、限幅 4:2:0。SDR 使用 8 位 BT.709。托管视频 v3 可选择 HEVC Main10 PQ、HLG 或带核验静态元数据的 HDR10，详见[色彩管理](../RenderEngine/ColorManagement/README.md)。版本 1 预设支持 `project`、`1080p`、`720p`。目标尺寸覆盖预设，采用双线性缩放到指定宽高，保持工程像素宽高比。需要裁剪末帧显示时长的转换会在预检查失败 |
| 编码 | H.264、H.265。软件支持 CRF 或目标码率，峰值约束需提供目标码率。双遍要求组内全部目标选用软件 H.264 目标码率。第一遍只产生独立的 x264 统计文件，第二遍复核素材、重建游标并写成片 |
| 硬件 | NVENC、AMF、QSV 使用目标码率，SDR 接收 NV12，PQ 和 HLG 仅开放 NVENC 与 AMF 的 P010 路径。指定 LUID 为硬约束。HDR 硬编含 Auto 均需显式允许软件回退。HDR10 静态元数据由 x265 写入。启动结果记录实现、候选尝试、设备和传输路径。写头后故障终止当前任务 |
| 音频 | AAC-LC 双声道，44.1 或 48 kHz。可为每路设置码率、语言、标题和默认标记。总线为 `main` 或 `track:<轨道 ID>`。每路维护独立的重采样器和 FIFO |
| 附加内容 | UTF-8 文本字幕按工程区间裁剪，同一路事件须按时序排列且不重叠。MP4 支持 JPEG 封面。常用容器元数据的允许字段见 [配置解析](Configuration/ExportConfigurationResolver.cpp) |

## 运行与资源

调度器通过 `ThreadManager` 同时运行最多两个导出会话。等待队列不占用编码器。所有文件目标共享同一个消费线程，相同工程帧只渲染一次，相同尺寸、格式和制式的 CPU 目标共享转换结果。各目标独立编码和写包。慢盘可能阻塞同组其他目标。运行期任一必需目标失败会停止整组。未开启整组自动重跑。

调度上限可通过 `configureExportScheduler` 在空闲时调整，并可用 `RejectWhenBusy` 策略在满载时直接拒绝新会话；拒绝与排队取消都以启动结果或终态反映给调用端。每次导出失败在 `ExportResult::failures` 中保留首个致命原因（阶段、目标、流、位置、原生错误码与输入接收状态），后续取消或清理错误不会覆盖它。

默认视频窗口为两帧。NVENC 和 AMF 通过 RenderEngine/Interop 接收 GPU 上转换好的 NV12 或 P010。纯 GPU 输出跳过 CPU 下载。软件编码和 QSV 路径下载最终的 YUV420P、YUV420P10LE 或 NV12 平面。统计中的 readbackBytes 只计导出端下载。

`queueBytes` 与 `gpuFrameBytes` 分别限制导出队列和保留输出图像的估算预算。峰值按预留槽报告，驱动、解码器、编码器内部缓存和渲染图中间图像另计。默认分别为 512 MiB 与 256 MiB。取消时等待已提交的设备工作和第三方调用安全退出。

## 验证

框架测试中的 `ExportTimelineTest`、`ExportSessionTest`、`ExportEngineTest`、`EncodingTest` 以及多轨和调色测试覆盖输出边界。桌面测试见 `ExportUiTest`。

基准程序在 [Validation/Benchmarks/Export](../../Validation/Benchmarks/Export)。可独立构建 `ExportBenchmark`。配置 CMake 的 `DECODE_MLT_SOURCE` 和 `DECODE_MLT_BUILD` 后可额外构建 `ExportMLT`。产品不链接 MLT。以下示例需 FFmpeg 和 ffprobe，输出目录应尚未创建。

```powershell
cmake --build cmake-build-release --target ExportBenchmark ExportMLT
python Validation/Automation/run_export_benchmark.py --build cmake-build-release --size 1920x1080 --rounds 5 --out cmake-build-release/export-comparison --mlt-build build-decode/mlt
```

省略 `--mlt-build` 可单独运行 Heisenberg。A 为同步单帧，B 为异步双槽。C、C0、C2 分别使用 MLT 的 -1、0、-2 调度。脚本热身后交错运行，保存配置、原始耗时、日志、成片和 `report.json`。独立回读核对帧号、时间戳、音频有效时长、声道脉冲及 A/B 解码结果。成片条件或颜色路径不等价时不计算跨引擎提速。
