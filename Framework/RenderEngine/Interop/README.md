# 纹理互操作

设备和预算由 ResourceSystem 管理。Interop 负责图像交接、格式变换和同步。

| 来源 | 目标 | 处理方式 |
| --- | --- | --- |
| CPU 解码帧 | Vulkan | TextureInput 调用 SoftwareFrameUploader 上传 |
| 同卡 D3D11 解码帧 | Vulkan | 通过 NT 句柄导入共享纹理，必要时在 GPU 上裁剪或转换。共享失败直接报错 |
| Vulkan RGBA16F | NVENC | 计算着色器写入 NV12 缓冲区，CUDA 通过 NT 句柄映射同一分配，FFmpeg 接收 CUDA 帧 |
| Vulkan RGBA16F | AMF | GPU 生成 NV12 后复制到由 D3D11 共享的 Vulkan 双平面图像，FFmpeg 将同一纹理包装为 AMF 输入 |
| Vulkan RGBA16F | CPU | CpuDownload 仅在需要 CPU 像素时提交下载，软件导出目标共用同一帧 |

两个硬编路径都要求编码设备与 Vulkan 设备的 LUID 匹配。Windows 的 AMF 路径使用 D3D11 视图，规避本机 Radeon 驱动提交原生 Vulkan 表面时的崩溃。硬编输入为 8 位 BT.709 限幅 NV12。GPU 上有格式转换，CPU 仍等待 fence，但不映射像素。编码槽位通过 FFmpeg 引用保持存活，编码器释放帧后才允许复用。

异卡解码仅在主存中转策略允许时使用主存。使用 --no-host-transfer 可禁止这一路径。导出统计 readbackBytes 只涵盖渲染输出下载。QSV 沿用 CPU 输入。验证硬编时应指定后端并禁用软件回退，同时检查实际编码器名称。
