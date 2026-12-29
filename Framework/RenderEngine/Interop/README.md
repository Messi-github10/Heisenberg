# 纹理互操作

跨 API 的共享实现按视频帧流向命名为 `来源To目标Factory`。命名描述像素的传递方向，底层句柄可以由接收端导出。

| 具体工厂 | 创建参数 | 传输接口 |
| --- | --- | --- |
| `CpuToVulkanFactory` | `UploadDesc` | `IPlaneUpload` 上传的软件帧平面在下次上传前有效 |
| `VulkanToCpuFactory` | `DownloadDesc` | `ITextureDownload` 返回取回函数，取回的只读帧持有回读槽位 |
| `D3D11ToVulkanFactory` | `D3D11ImportDesc` | `ITextureImport` 按尺寸管理共享图像，借用结束时调用 `releaseFrame` |
| `VulkanToCudaFactory` | `VulkanExportDesc` | `ITextureExport` 提供 CUDA 设备指针和行距 |
| `VulkanToAmfFactory` | `VulkanExportDesc` | `ITextureExport` 提供 AMFSurface 句柄 |

`TextureTransferRegistry::find` 按源和目标 API 查找无状态工厂，未注册的方向返回空指针。每次调用 `create` 都创建独立的传输对象。未注册的方向或不匹配的描述会抛出 `std::invalid_argument`。

```cpp
auto download = TextureTransferRegistry::create<ITextureDownload>(
    TextureApi::Vulkan, TextureApi::Cpu, DownloadDesc{2}
);
auto collect = download->submit(input);
auto frame = collect();
```

Vulkan 导出从上下文取得设备标识。传输对象可按尺寸创建多个独立的 `SharedTexture`。`create420(width, height, p010)` 选择 NV12 或 P010，输入为 Y 和 UV 两个平面。

`recordCopy` 录制复制和所有权转移命令。调用方负责提交命令、等待输入就绪和处理共享信号量，复制完成后设置 `copied`。通过 `nativeView()` 取得的指针或句柄只在共享资源持有期间有效。复用前须确认上一位使用者已释放资源。

## 在媒体管线中的使用

`Media/Encoder/Backend/EncoderSurface` 负责将编码器名映射到目标 API、申请编码槽位、绑定 FFmpeg 帧和管理复用。独立创建共享资源无需构造编码器或申请编码槽位。

设备和预算由 ResourceSystem 管理。Interop 负责图像交接与同步，Backend/LibPlacebo/PlaceboConverter 负责导出时的缩放、色度采样和 RGB 到 YUV 转换。

| 来源 | 目标 | 处理方式 |
| --- | --- | --- |
| CPU 解码帧 | Vulkan | TextureInput 通过 IPlaneUpload 上传，D3D11 的 VideoNormalizer 单独复用底层 PlaneUploader |
| 同卡 D3D11 解码帧 | Vulkan | 通过 NT 句柄导入共享纹理，必要时在 GPU 上裁剪或转换。共享失败直接报错 |
| Vulkan RGBA16F | NVENC | Vulkan 将 libplacebo 的 Y、UV 平面复制到带行对齐的 NV12 或 P010 缓冲区，CUDA 通过 NT 句柄映射同一分配，FFmpeg 接收 CUDA 帧 |
| Vulkan RGBA16F | AMF | AMF 分配 Vulkan NV12 或 P010 表面，渲染设备通过 NT 句柄导入图像内存和信号量，写入 Y、UV 后提交同一 AMFSurface |
| Vulkan RGBA16F | CPU | 显式 RGB 读取走 ITextureDownload。软件导出和 QSV 仍由 PlaceboConverter 下载最终 YUV420P、YUV420P10LE 或 NV12 |

两个硬编路径都要求编码设备与 Vulkan 设备的 LUID 匹配。Windows 版 FFmpeg 创建 AMF 设备时默认初始化 DX11。编码前结束默认上下文的设备绑定，然后在同一物理适配器上用独立的 Vulkan 逻辑设备初始化 AMF。FFmpeg 接收 AV_PIX_FMT_AMF_SURFACE，data[0] 指向 AMFSurface。编码路径不分配 D3D11 纹理。解码可独立使用 D3D11VA。

AMF 需要支持所选的线性 NV12 或 P010 表面和 OPAQUE_WIN32 图像内存、二进制信号量导出。共享失败会报告错误，是否允许切换编码器取决于导出配置。

SDR 硬编输入为 8 位 BT.709 限幅 NV12。PQ 和 HLG 硬编输入为 10 位 BT.2020 NCL 限幅 P010，16 位存储字的低 6 位为零。Vulkan 复制提交统一等待源图像归还与 Y、UV 平面就绪，CPU 只等复制 fence，不映射像素。编码槽位通过 FFmpeg 引用保持存活，编码器释放帧后才允许复用。其他[同步边界](../Backend/LibPlacebo/README.md#同步边界)见渲染后端说明。

异卡解码仅在主存中转策略允许时使用主存。使用 --no-host-transfer 可禁止这一路径。导出统计 readbackBytes 只涵盖渲染输出下载。QSV 沿用 CPU 输入。验证硬编时应指定后端并禁用软件回退，同时检查实际编码器名称。
