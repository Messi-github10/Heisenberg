# HDR 色彩管理、监看与交付

## 在编辑器里使用

1. 从 **Edit → Color Settings** 进入工程设置。新工程默认用 `Managed video (SDR)`。选择 `Managed video (HDR)` 后可设图形白、PQ 峰值、默认交付制式和曲线。初始值分别为 203 nit、1000 nit、PQ 和 Spline。HLG 按 1000 nit 参考显示、系统伽马 1.2 解释。导入素材不改变工程模式。
2. 在素材表的 `Source metadata` 逐项设置原色、传递函数、矩阵、范围和色度位置。自动模式优先取有效帧字段，再取流默认值。`Input color space` 指定的 OCIO 变换优先于原色和传递函数推断，矩阵、范围和色度位置仍控制解包。修改对相同素材的所有引用生效。`Reference` 选择自动、显示或场景参考，`Exposure (stops)` 以档为单位调整 RGB。相机 Log 素材应选匹配的输入变换。
3. 图片可以放在视频轨道上，默认时长 5 秒。`Timeline → Add Title` 和 `Add Subtitle` 生成可编辑的文字图层，颜色按 sRGB 解释。在 `Speed and Reverse` 设置正速度倍数、倒放和可选的线性光相邻帧混合。图层的透明度关键帧可用于交叉淡化。
4. 播放器上方可选 `Full`、`1/2`、`1/4` 预览分辨率及独立监看模式。按 F11 进入或退出全屏，Esc 退出全屏。导出始终使用冻结的工程设置和交付分辨率。
5. 导出对话框的 `Delivery` 可选择 SDR、PQ、HLG 或 HDR10。HDR10 需填写并核验本次交付的母版、白点、亮度范围、MaxCLL 和 MaxFALL。示例工程的数值仅供回归测试。

旧工程保持 v1 或 v2 的输入策略、素材覆盖和输出视图。只有明确选择迁移才更新语义。v2 的成片 Rec.709 视频在符合条件的预览中保持原码值。v3 的输出意图固定，增删局部图形或 HDR 素材不切换曲线。

## 信号与执行方

| 环节 | 输入、输出与执行约束 |
| --- | --- |
| 解码 | [VideoMetadata](../../Common/VideoMetadata.cpp) 分别保存原始字段、流默认值、帧号与静态、动态信息。硬件位深由底层格式确定。10 位、P010 或 BT.2020 本身都不表示 HDR。 |
| 解包 | libplacebo 处理范围、色度重建和 YUV 矩阵。高位深 YUV 在写入 RGBA16F 前显式就近舍入，避免设备截断使相邻 PQ 码值合并。 |
| 逐层解释 | [InputTransform](Input/InputTransform.cpp) 选择 OCIO 输入空间、原色、曝光。显示参考视频在 ACEScg 中按 L/100 解释，普通 SDR 成片白保留 100 nit。HDR 工程的 SDR 图形白默认 203 nit。PQ 不重复增益。场景线性 EXR 和已声明的 Log 先执行输入变换，再由曝光和工程参考白确定亮度。 |
| 编辑 | 在 ACEScg 线性浮点空间保留负值和超白，按预乘 Alpha 滤波、混合相邻帧和合成。调色按算子声明临时切换到 ACEScct 或 LUT 输入域，再回到 ACEScg。 |
| 输出准备 | [ColorPipeline](Core/ColorPipeline.cpp) 选择处理器。视频路径由 OCIO 转换 AP1 至 D65 线性 BT.2020，RGB 乘 100/203，Alpha 不变。此处 1.0 对应 203 nit。显式 ACES 输出视图走 OCIO 直出路径。 |
| 显示与文件 | [TransformPlan](Core/TransformPlan.hpp) 保留每层来源、覆盖、处理步骤和信号描述。每个目标基于同一浮点画面适配一次。已完成 ACES 视图的画面禁止再次进入视频映射或转作 HDR 交付。 |

[视频映射](../Backend/LibPlacebo/PlaceboHDR.cpp) 固定信号上限为 10000 nit，关闭逐帧峰值估计。SDR 目标为 100 nit。默认 [Spline](Mapping/ToneMapping.cpp) 在 SDR 目标的 82 nit 前保持单位斜率，用平滑肩部和对数高光段为超白预留空间。100 nit 输入映射到约 91 nit，18 nit 中灰保持原亮度。另可选 BT.2390。预览为全范围 sRGB，文件为 BT.709 限幅 YUV，显示伽马 2.4。8 位输出使用非时变抖动，精度对照时关闭。

| 目标 | 格式 | 信令 |
| --- | --- | --- |
| SDR | H.264 或 H.265，8 位 4:2:0 | BT.709，清除源 HDR 信息 |
| PQ / HLG | HEVC Main10，x265 接收 YUV420P10LE，NVENC / AMF 接收 P010 | BT.2020 NCL，限幅，分别用 ST 2084 或 STD-B67 |
| HDR10 | x265 Main10，PQ | 附加已核验的交付静态数据 |

硬编按目标码率运行。预检检查格式和设备匹配，首个共享槽位在封装写头前准备。只有明确允许回退时才尝试同制式 10 位软件候选。写头后发生故障会终止任务。约束与调用示例见[导出引擎](../../Export/README.md)。

## 动态元数据

[PacketMetadata](../../Media/Decoder/PacketMetadata.cpp) 按编码访问单元跟踪标记，避免 B 帧重排或某帧缺失附加数据时沿用上帧标记。缓存命中后绑定当前素材版本和请求代次。倒放、变速、插帧和转场按实际采样帧分别解释输入，合成后清除源动态信息。[MetadataResolver](DynamicMetadata/MetadataResolver.cpp) 仅允许可独立解释的基础层并报告降级。缺少可靠基础层或要求生成 HDR10+、HDR Vivid、Dolby Vision 时拒绝任务。

[测试素材生成器](../../../Validation/Fixtures/HdrMotionFixture.hpp) 在无损 HEVC 中写入可区分的逐帧 SEI，并故意留空一帧。标记识别对应 FFmpeg 的 [ITU-T T.35 解析](https://ffmpeg.org/doxygen/trunk/itut35_8c_source.html) 和 [HDR Vivid 解析](https://ffmpeg.org/doxygen/trunk/dynamic__hdr__vivid_8c_source.html)。这组测试不覆盖专用 Dolby 重建或动态格式创作。

## Windows 监看

`Auto` 在 HDR 工程、当前屏幕已启用 Windows HDR 且表面可用时进入原生 HDR。`SDR monitor` 固定 SDR。`HDR monitor` 请求原生 HDR，优先用 scRGB 浮点表面，1.0 表示 80 nit，保留负值和超白。其次尝试全范围 BT.2020 PQ 10 位表面。无法使用时回到已核验的 SDR 表面并显示原因。连 SDR 也无法确认时暂停呈现，定时重新协商。

程序按窗口覆盖面积最大的显示器重查 Windows 显示配置、DXGI 输出和 Vulkan 格式。系统 SDR 界面白与工程参考白分开。呈现前逐帧检查实际格式、位深、范围、原色和传递函数。暂停时切屏可重画保留的帧，不更改播放位置、工程或导出设置。程序不会修改 Windows HDR 开关。

## 复验

在仓库根目录使用已构建的 Release 测试程序。以下脚本要求 Python 3.10 或更新版本及仓库中的 FFmpeg。生成目录必须是新目录。仅检查现有样片时去掉 `--generate`。生成时指定 `--hardware` 会要求混剪使用 D3D11VA 硬解，并生成 NVENC 和 AMF 两套硬编样片。缺少对应设备时可去掉 `--hardware` 生成软件交付样片。仅检查现有样片时，该选项要求两套硬编文件齐全，无需本机安装两种显卡。

```powershell
python Validation/Automation/verify_hdr_outputs.py --build cmake-build-release cmake-build-release/HDR-Check --generate --hardware
```

- [框架测试](../../../Validation/UnitTests/Framework/hdr_test.cpp)覆盖工程保存重开、灰阶、图形、调色曝光、变速、时间线和多目标输出。`Mixed.berg` 是可整体移动的 9 秒工程，包含相对路径素材、文字、反向画中画和两段交叉淡化。
- [像素回读](../../../Validation/UnitTests/Framework/video_presenter_test.cpp)比较 16 个独立冻结的 D65 参考色块和 6 个宽色域回归色块。比较预览和编码前平面前先还原范围、矩阵和传递函数。
- [设备测试](../../../Validation/UnitTests/Framework/ResourceSystem/DeviceInteropTests.cpp)核对软硬解、跨设备传输、P010 共享、零像素回读和失败回退。独立脚本解析 MP4 的 `nclx`、`mdcv`、`clli`，再对 MP4 和抽出的 Annex B 码流逐帧解码。结果写入 `verification.json`。
- 实屏验收需在已经启用 HDR 的显示器上核对实际路径、参考白和高光。另需在播放与暂停状态下跨 HDR / SDR 双屏、切换全屏和系统 HDR、热插拔，核对实际路径、播放位置、画面恢复及相同输出设置下的文件。离屏读数仅验证信号，不能代替实屏亮度测量。
