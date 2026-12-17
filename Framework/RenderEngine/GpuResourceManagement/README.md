# GpuResourceManagement

业务侧链接 `HeisenbergGpuResourceManagement`，使用命名空间 `heisenberg::GpuResourceManagement`。
生命周期代码单独编入 `HeisenbergGpuLifetime`，由驱动后端使用。只有后端和分配器实现接触原生资源。
所有资源池、动态缓冲区和流式管理操作与对应 `DriverApi` 在同一个录制线程执行。相同设备上的不同驱动可以共享分配器，但不能互换句柄或完成点。

## 分配与回收

- `DriverApi::capabilities().readStats(false)` 读取每个显存堆的快照。传入 `true` 还会计算详细统计和最大空闲区间，适合诊断。驱动关闭后不要继续采样。
- 默认由 VMA 选择内存类型和是否需要独立分配。设置纹理或缓冲区描述中的 `dedicated` 可强制独立分配。`HostAccess` 描述内存偏好，公共接口通过上传与回读传递数据。
- 单个驱动按录制顺序查找对象。销毁命令让对象退出可查找集合，录制批次继续持有它。提交成功后引用转入 `InFlightResources`。GPU 完成且依赖对象或消费者放开最后一个引用后，才通知句柄分配器回收槽位。
- 外部图像借用按提供者、槽位及代次校验。未提交时取消按原就绪点归还，提交后只能在完成点满足后归还一次。外部显存始终由提供方释放。

## 资源池与动态缓冲区

```cpp
namespace gpu = heisenberg::GpuResourceManagement;
namespace hw = heisenberg::RenderHardwareInterface;

// api 是已启动的 hw::DriverApi。
gpu::ResourcePool pool(api);
auto loan = pool.buffer({4096, hw::Usage::CopySrc | hw::Usage::CopyDst});
api.upload({loan.handle, std::make_shared<hw::Bytes>(4096)});
auto done = api.submit();
pool.release(loan, done, hw::Access::TransferWrite);
auto stats = pool.collect();
```

归还时传入最后一次使用的提交及实际访问状态。空闲后再次借用可从 `previous` 取得原状态。池只复用自有对象，纹理匹配单采样的 2D 或 3D 规格，缓冲区选择符合用途、对齐和主机访问要求的最小可用容量。`trim(bytes)` 录制空闲资源销毁命令，调用方提交批次后生效。取消该批次会恢复空闲记录。

动态缓冲区按 `allocate → write → api.submit → commit(slice, done)` 使用。每个切片只用于分配时的录制批次，空间不足会返回空值。放弃已经写入的切片时先 `api.cancel()` 再 `ring.cancel(slice)`。若需要保留环形缓冲区，先单独提交其创建命令。回收只推进连续完成或取消的区间。

## 临时分配

向 `TransientAllocator::plan` 提供所有相关 Pass 依赖以及资源的实际存储大小、对齐和内存类型掩码。首次和末次访问必须覆盖该资源的所有使用。无法保证访问顺序或存在额外消费者时将 `allowAlias` 设为 false。每个组是一笔独立分配，组内成员在偏移零处重叠。方案只描述共享关系和切换依赖，后续 RenderGraph 负责安排实际绑定与屏障。

## 显存压力与流式上传

每个逻辑设备持有一份 `MemoryBudget`。按堆输入可收缩的池容量、可淘汰的驻留容量和外部共享分配标识。设备报告的总用量、VMA 块占用、有效分配和外部图像占用分开显示。外部图像按物理分配身份去重。缺少设备预算扩展时 `deviceBudget` 为 false，估算值可能未覆盖第三方分配。池与缓存按逻辑字节估算回收量，驱动实际释放的字节数以重新采样为准。

默认从 80% 开始限制预取，95% 进入高压，回落至 70% 恢复。先收缩空闲资源，再淘汰可重建内容。将建议交给 `streaming.reclaim(pool, advice)` 后，本轮调用 `pump` 时应将已执行的 `evictCache` 置零。减少在途帧的建议供帧调度器使用。

- `request` 接收素材、内容版本和异步数据提供函数。视频帧的素材键应包含帧身份。版本号单调增加。相同版本共用一次上传。提供函数应快速返回 future，像素数据为紧密排列的单级纹理，可包含 3D LUT 的所有切片。
- 在渲染批次之间调用 `pump`。它轮询数据和 GPU 完成点，在当前线程通知调用者。每次默认最多上传两个资源，提交受驱动队列背压限制。优先处理按需请求，默认预览优先级 100，导出 50，同优先级按需求时间排序。
- 取消单个请求只移除对应消费者。保留返回的 `Pin` 直到最后一次使用提交完成，持有期间不会淘汰。应用负责停止自身的数据提供任务。

关闭时先归还借用并释放所有 Pin。依次关闭流式管理和资源池，确认动态切片已完成后调用 `ring.close()` 并提交销毁批次。最后关闭驱动与线程管理器。
