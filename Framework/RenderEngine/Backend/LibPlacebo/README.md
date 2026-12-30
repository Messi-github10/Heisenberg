# libplacebo 渲染后端

项目使用随仓库发布的 API 365。通用成像由 `PlaceboRenderer::render` 执行，托管视频分支使用 [renderVideo](PlaceboHDR.cpp)。两条路径均由 [PlaceboRenderConfig.cpp](PlaceboRenderConfig.cpp) 根据处理阶段从 `pl_render_default_params` 生成独立副本。每个会话单独持有渲染器，帧的色彩、裁剪和透明度语义仍由调用方描述。

| 阶段 | 调用方 | 需要保持的行为 |
| --- | --- | --- |
| `Unpack` | `TextureInput`、`D3D11ToVulkanFactory` | 软件帧和硬件帧使用相同的解包策略，保留直通透明度，交给 OCIO 处理输入变换 |
| `Normalize` | `VideoNormalizer` | 保留 D3D11 预先填充的黑边，8 位全范围用 0，限幅用 16 |
| `Present` | `VideoPresenter` | 校验实际表面，从托管浮点 RGB 直接输出 sRGB、scRGB 或 PQ。显式 OCIO 视图仅做必要的表面适配 |
| `Export` | `PlaceboConverter` | 按目标生成限幅 BT.709 8 位或 BT.2020 NCL 10 位 YUV |

高位深 YUV 解包通过输出着色器显式就近舍入到 RGBA16F。带透明度的 RGB 图形跳过该步骤，避免影响后续视频帧。10 位交付使用可复用的全分辨率 RGBA32F 纹理存储未量化的 YUV，按每个 2×2 块的中心采样色度，最后一次舍入写入 16 位存储字。YUV420P10LE 使用低 10 位，P010 使用高 10 位，低 6 位清零。浮点中间纹理属于转换器内部资源，按目标尺寸占用每像素 16 字节。

## 着色器缓存

[PlaceboShaderCache](../../../Resources/Runtime/LibPlacebo/PlaceboShaderCache.cpp) 在创建 Vulkan 或 D3D11 GPU 后、首次创建渲染器前，通过 `pl_gpu_set_cache` 接入。相同缓存路径的并发会话共享线程安全的 `pl_cache`。最后一个会话释放 GPU 后，只有对象数或缓存签名发生变化时才写盘。

- 默认目录为 `%LOCALAPPDATA%\Heisenberg\Cache\libplacebo`。环境变量 `HEISENBERG_LIBPLACEBO_CACHE_DIR` 可指定其他目录，取值 `off` 时仅使用内存。
- 文件按序列化版本、libplacebo 版本、图形后端和设备信息隔离。Vulkan 包含驱动版本、设备 UUID 和管线缓存 UUID。D3D11 包含特性级别及驱动版本，驱动无法提供版本时使用适配器 LUID。
- 每份缓存最多 32 MiB，单个对象最多 8 MiB，带头部和对齐数据的文件最大 36 MiB。读取前检查长度和校验值。损坏的缓存会被忽略，下一次生成着色器后可重建。
- 写入同目录的临时文件并替换旧文件。写入失败不影响渲染。多个进程独立维护快照，最后一次成功写入的快照生效。

## 同步边界

预览以 timeline semaphore 跟踪源图像读取完成和布局归还，最多保留与交换链深度相同的 3 帧。重复显示同一图像时，GPU 等待上次读取完成。所有槽位仍在使用时，CPU 只等即将复用的槽位。配置了渲染槽位上限或显存上限时，每次呈现返回前回收当前帧，防止占用下一帧所需的资源。关闭和无法归还图像的错误路径仍会调用 `pl_gpu_finish`。

D3D11 导入按共享纹理槽位保存获取和归还命令缓冲。槽位复用前先查询完成值，尚未完成才等待。归一化回读让绘制和复制一起提交，在 `Map` 处等待数据可读。

NV12 或 P010 硬件导出在一次 Vulkan 复制提交中等待源图像归还、Y 和 UV 平面就绪。AMF 复用表面时还需等待额外的二进制信号量。编码器接手前仍等待复制完成。软件导出先下载最终平面，随后检查源图像归还信号。

## 复测

在构建目录的 `Validation/UnitTests/Framework` 下执行。计时使用关闭 Vulkan 验证层的独立运行。排查同步错误时再启用 `VK_LAYER_KHRONOS_validation` 和同步验证。

```powershell
.\HeisenbergFrameworkTests.exe '--gtest_filter=Placebo*.*:MixedResolutionInteropTest.*'
.\HeisenbergResourceInteropTests.exe '--gtest_filter=OutputSystemTest.PresentReturnsTheOnlyRenderSlotBeforeTheNextFrame'
.\HeisenbergRenderHardwareInterfaceInteropTests.exe
```

`PlaceboPipelineTest.PresentRepeatedAndTransientFrames` 使用 1920×1080 隐藏窗口，轮换 4 张预先渲染的输入图像。默认预热 8 帧后统计 64 帧。设置测试进程的 `HEISENBERG_TEST_PLACEBO_TIMING` 可选择较长样本。取值 `24fps` 时按 24 帧每秒送入 120 帧，取值 `sustained` 时预热 24 帧后连续提交 512 帧。

`mean_us` 测量整次 `presentFrame` 调用，排除定时送帧的休眠时间。`mean_explicit_wait_us` 只计源图像的显式同步。`mean_acquire_us` 计获取交换链图像，`mean_submit_swap_us` 计提交和换帧。这些都是 CPU 侧的调用耗时，受 FIFO 节流影响，计时结束时可能仍有在途帧。

### 本机同步对照

在 RTX 5070 Ti 上使用 Release 构建，关闭验证层，交替运行原有每帧 `pl_gpu_finish` 和新的信号量路径。表中为各轮平均值的中位数，单位为毫秒。

| 送帧方式 | 原呈现耗时 | 新呈现耗时 | 原显式等待 | 新显式等待 |
| --- | ---: | ---: | ---: | ---: |
| 24 fps，3 轮，每轮 120 帧 | 0.625 | 0.354 | 0.287 | 0 |
| 连续提交，5 轮，每轮 512 帧 | 8.334 | 8.334 | 8.075 | 0 |

连续提交时，提交和换帧耗时从约 0.115 毫秒增至 8.158 毫秒，吞吐量仍由交换链节流决定。该测试未包含解码、效果图执行或屏幕显示延迟。

`PlaceboPipelineTest.Nv12PlaneHandoff` 分别记录进入消费回调前、以及等待三个就绪信号后的 CPU 时间。该测试不包含真实编码耗时。
