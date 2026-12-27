# 纹理互操作

设备和预算由 ResourceSystem 管理。Interop 负责图像交接与同步，Backend/LibPlacebo/PlaceboConverter 负责导出时的缩放、色度采样和 RGB 到 YUV 转换。

| 来源 | 目标 | 处理方式 |
| --- | --- | --- |
| CPU 解码帧 | Vulkan | TextureInput 调用 SoftwareFrameUploader 上传 |
| 同卡 D3D11 解码帧 | Vulkan | 通过 NT 句柄导入共享纹理，必要时在 GPU 上裁剪或转换。共享失败直接报错 |
| Vulkan RGBA16F | NVENC | Vulkan 将 libplacebo 的 Y、UV 平面复制到带行对齐的 NV12 缓冲区，CUDA 通过 NT 句柄映射同一分配，FFmpeg 接收 CUDA 帧 |
| Vulkan RGBA16F | AMF | AMF 分配 Vulkan NV12 表面，渲染设备通过 NT 句柄导入图像内存和信号量，写入 Y、UV 后提交同一 AMFSurface |
| Vulkan RGBA16F | CPU | 软件导出只下载最终 YUV420P，QSV 下载 NV12。同帧同尺寸同格式共用一次下载，显式 RGB 读取仍使用 CpuDownload |

两个硬编路径都要求编码设备与 Vulkan 设备的 LUID 匹配。Windows 版 FFmpeg 创建 AMF 设备时默认初始化 DX11。编码前结束默认上下文的设备绑定，然后在同一物理适配器上用独立的 Vulkan 逻辑设备初始化 AMF。FFmpeg 接收 AV_PIX_FMT_AMF_SURFACE，data[0] 指向 AMFSurface。编码路径不分配 D3D11 纹理。解码可独立使用 D3D11VA。

AMF 需要支持线性 NV12 表面和 OPAQUE_WIN32 图像内存、二进制信号量导出。共享失败会报告错误，是否允许切换编码器取决于导出配置。

硬编输入为 8 位 BT.709 限幅 NV12。GPU 上有格式转换，CPU 仍等待 fence，但不映射像素。编码槽位通过 FFmpeg 引用保持存活，编码器释放帧后才允许复用。

异卡解码仅在主存中转策略允许时使用主存。使用 --no-host-transfer 可禁止这一路径。导出统计 readbackBytes 只涵盖渲染输出下载。QSV 沿用 CPU 输入。验证硬编时应指定后端并禁用软件回退，同时检查实际编码器名称。
