# Windows 资源管理

应用在启动线程服务后创建 `ResourceSystem`，通过 `ApplicationResources` 绑定到现有框架入口。单独使用框架的客户端会得到一个进程默认实例。绑定期间应先关闭预览和导出，停止采样，再调用 `shutdown`，最后关闭线程服务。单个会话只能释放自己的引用。

## 选卡与核对

从 **Playback → GPU and Memory** 查看本次运行的设备 ID、可用 API、最近一次渲染输入的传输方式、DXGI 本地用量和 CPU 池容量。预览和导出共用最近输入的记录。设备名称有可能相同，重启系统后应重新确认 ID。

```powershell
.\MainApp.exe --decode-device <解码设备ID> --render-device <渲染设备ID> <媒体文件或项目目录>
```

- 不提供参数时自动选卡。解码参数约束硬解，播放菜单仍能关闭硬解。编码器沿用导出目标指定的后端和适配器。
- `--no-host-transfer` 禁止硬解到渲染之间的主存中转。明确指定的异卡组合没有可用路径时返回 `NoTransferPath`。软件帧上传与硬件帧回读分别显示。硬解底层纹理大于可见区时，先在同一块 GPU 上复制可见区域，避免填充区改变采样坐标。
- 同时允许多个 D3D11 适配器和一个活动 Vulkan 逻辑设备。只在有效 LUID 唯一匹配、节点掩码为 1 时合并。Vulkan-only 设备使用 UUID 派生的运行期 ID。选择结果是候选，业务层仍须验证首帧、呈现及编码结果。
- `DeviceLease` 及其导出的类型化上下文都持有原代。已失效的引用不能重新提交。Vulkan 的原生客户端仍有全局分发调用，因此旧代的客户端和分配必须全部归还，才能取得下一代。调用方通过资源服务取得设备。

## 模块职责

| 目录 | 职责 |
| --- | --- |
| `Resources/Device` | 设备选择、租约、代次与失效协调。通过 `IDeviceProvider` 调用设备实现 |
| `Resources/Budget`、`Software`、`Monitor` | 内存与并发额度、CPU 缓冲池、统计汇总和压力通知 |
| `Resources/Runtime` | 设备提供者、DXGI 枚举与预算通知、D3D11 和 Vulkan 设备、队列同步、VMA、libplacebo 会话与[着色器缓存](../RenderEngine/Backend/LibPlacebo/README.md#着色器缓存) |
| `Resources/Pool`、`Memory`、`Streaming` | 按驱动隔离的纹理和缓冲区池、回读槽位、环形缓冲区与驻留缓存 |
| `Resources/Lifetime`、`Interface` | 外部图像租约、延迟回收、句柄与完成凭证、录制接口 |
| `RenderEngine/RenderHardwareInterface/Driver` | 驱动对象登记、在途引用、上传命令与提交完成通知 |
| `RenderEngine/RenderGraph/TransientAllocator` | 根据 Pass 依赖规划临时资源复用和别名 |
| `RenderEngine/Backend/LibPlacebo` | 借用会话渲染器执行图像处理 |
| `RenderEngine/Interop` | D3D11 纹理共享、软件帧上传、GPU 编码表面和显式 CPU 下载 |

资源池和提交生命周期见 [GPU 资源管理](GpuResources.md)。

桌面程序用 `ResourceSystem(config, renderer::createGpuDeviceProvider())` 注入设备实现。独立调用 `applicationResources()` 的客户端链接 `HeisenbergGpuRuntime`，使用带 GPU 提供者的进程默认实例。直接构造不带提供者的 `ResourceSystem` 只管理 CPU 和预算，设备列表为空。

`HeisenbergResourceSystem` 不链接图形 SDK。渲染、预览和导出调用 `RenderEngine::initialize()`，渲染结果通过 `RenderedFrame::extent()` 查询尺寸。原生上下文注入和图像访问仅供渲染实现与后端集成测试使用。

## 内存与释放

`reserve` 一次提交一批预算域。默认非阻塞，传入单调时钟截止时间和停止令牌可用于控制线程等待。按域调用 `commit` 得到共享计费引用。取消或销毁凭证会撤销未兑现部分。应在底层对象真正归还后释放最后一份计费引用。

导出在确认启动前为每种目标尺寸和像素格式取得一个编码输入缓冲及其槽位。同规格的多个目标共用转换结果。仅当所有工作线程和编解码器都归还引用后才复用该缓冲。额外在途帧仍需单独申请。

CPU 池默认上限 2 GiB，最多缓存 128 MiB 空闲块，30 秒后可回收。切片和 FFmpeg 引用延长缓冲寿命。普通池不接管驱动映射区。GPU 预算按适配器、节点和内存段分开。VMA 在底层块的分配和释放处记账，解码纹理数组按对齐后的容量估算。D3D11 共享纹理只计一次，按 Vulkan 导入要求补齐差额。裁剪副本另行计费。DXGI 进程用量与 VMA 块字节存在重叠，不能直接相加。

桌面程序订阅 DXGI 预算变化并每秒采样，压力门槛为 80% 和 95%，降至 70% 恢复。升压时停止可选预读，清理空闲 CPU 缓冲，导出按顺序排空已接收的帧并将队列限制为一帧。订阅回调在发布线程、内部锁以外执行。保留返回的订阅句柄，涉及业务对象的回调应捕获弱引用。处理失效事件时保留设备键和原始错误码。预览在渲染线程释放旧代画面与呈现资源，重新绑定仍有效的窗口并按当前计划重画。旧代仍被占用时通过采样或恢复事件重试，每次失效最多尝试三次。窗口解绑和退出会撤销重试。关闭报告中的数字是仍在使用的代次引用数。

## 回归入口

| 目标 | 运行内容 |
| --- | --- |
| HeisenbergResourceSystemTests | 模拟枚举、并发创建与取消、拔卡、代次、预算、内存池、真实 D3D11 设备、VMA 读写与注入失效 |
| HeisenbergResourceInteropTests | 核显硬解到独显渲染的 8 位与 10 位像素参考、预览与导出共享设备 |
| HeisenbergGpuResourceManagementTests、HeisenbergRenderHardwareInterfaceInteropTests | 原有池、回收和外部图像同步 |
| ResourceBenchmark | 记录当前进程第一次申请、并发借还、CPU 池复用与直接分配、采样耗时和压力回收 |
| ResourcePlayback | 1080p 与 4K 多轨预览、定位、并发导出及单进程长稳测试 |

从构建目录的 `Validation/Benchmarks/Resources` 运行 `.\ResourceBenchmark.exe samples.csv`。每个并发度下每线程借还 10,000 次。冷启动从首次请求计时，包含枚举、创建设备与分配器。热样本按已知设备 ID 申请，不包含角色排序。验证 Vulkan 时设置 `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` 并检查验证层日志。

## 并发与长稳复测

在仓库根目录执行，输出目录需未占用。脚本需要 PATH 可找到 ffmpeg。测试使用 96 帧、24 fps 的生成素材。多轨重复打开同一素材，每路独立解码。导出要求硬解成功，使用四线程 libx264 ultrafast。预览先顺放 24 帧，再来回定位 24 次。计时到 RGBA 浮点回读完成。测试将保留视频、逐请求 CSV、日志、可执行文件散列及 JSONL 汇总。

```powershell
cmake --build cmake-build-release --target ResourcePlayback ResourceBenchmark
python Validation/Automation/run_resource_playback.py cmake-build-release/Validation/Benchmarks/Resources/ResourcePlayback.exe cmake-build-release/playback-run
```

可追加 `--baseline <旧版可执行文件>`。旧版需要用同一份 ResourcePlayback.cpp 链接旧版 HeisenbergFramework，定义 RESOURCE_BASELINE，使用相同构建选项并部署运行库。脚本默认交替执行五轮。每轮将输出逐帧解码并保存校验值，检查帧数、重复帧和相同参数下的多次输出一致性。基线或候选任一失败，整组脚本以非零退出。

在同一个进程中持续测试时，第五个参数指定秒数，以下示例为八小时。每轮关闭执行器、预览和导出，保留资源服务。等待 250 ms 后记录句柄、工作集、私有字节、空闲 CPU 容量、账本及 DXGI 本地用量。每轮保留预览原始数据，删除本轮临时导出视频。最后检查关闭报告和账本。

```powershell
.\cmake-build-release\Validation\Benchmarks\Resources\ResourcePlayback.exe cmake-build-release/playback-run/resource-1080.mp4 1080 4 cmake-build-release/playback-run/soak 28800
```

[本机验证范围与结果](VALIDATION.md)
