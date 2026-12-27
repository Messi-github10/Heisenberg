# RenderHardwareInterface

公共入口为 `<RenderEngine/RenderHardwareInterface/DriverApi/DriverApi.hpp>`，命名空间为 `heisenberg::RenderHardwareInterface`。
单独使用时链接 `HeisenbergRenderHardwareInterface`。该目标把 Taskflow 所在的线程系统传给调用方，原生设备、volk 和 VMA 的编译设置留在 `HeisenbergGpuRuntime` 和 `HeisenbergVulkanDriver` 内。

## 创建与关闭

在应用所属线程启动 `ThreadManager`，再按实例创建 `DriverApi`。构造函数登记 `ThreadRole::Driver`，等待该线程建立后端并返回设备能力。初始化失败时会移除登记并抛出异常。
每个实例只允许一个生产者录制和提交命令。可以在初始化后把录制权交给渲染线程。

```cpp
heisenberg::ThreadManager threads;
threads.start();
heisenberg::RenderHardwareInterface::DriverApi api(threads, 1);
using namespace heisenberg::RenderHardwareInterface;

auto input = std::make_shared<Bytes>(64, std::byte{42});
auto output = std::make_shared<Bytes>();
auto buffer = api.createBuffer({64, Usage::CopySrc | Usage::CopyDst}, "roundtrip");
api.upload({buffer, input});
api.readback({buffer, output, 64});
api.destroy(buffer);
auto point = api.submit();
point.wait(); // 本例在外部线程同步验证，UI 可使用 CallbackHandler
api.close();
threads.shutdown();
```

- `submit()` 把一批命令交给有界队列。容量按命令条数计，默认 4096 条。单批超限会抛出异常，已提交但尚未消费的批次占满队列时，提交者等待空位。CPU 数据通过共享所有权传递，提交后不要修改上传内容。
- `cancel()` 只丢弃当前未提交批次，撤销其中的销毁请求并使本批预留的句柄失效。已经发布的批次按 FIFO 执行。
- `close()` 停止发布并取消未提交命令。已发布批次由驱动排空。需要在应用运行中复用实例号时，在管理器所属线程调用 `threads.stopThread({heisenberg::ThreadRole::Driver, 1})` 等待退出并移除登记。正常应用关闭可以统一调用 `threads.shutdown()`。
- `Completion::wait()` 会重新抛出后端异常，`ready()` 表示结果已确定。传给 `submit` 的 `CallbackHandler::post` 应把闭包非阻塞地放到所属线程的队列。完成点不等待回调执行。发生录制或设备错误时关闭队列，所有依赖该批次的后续批次均返回异常，需回收驱动实例后重建。
- 通过 `debug()` 查询名称、分配和回收数量、失效引用及未回收句柄。销毁请求立即关闭前端句柄，GPU 完成后才回收槽位。视图和管线分别持有底层纹理和程序的引用。

## 后端约定

计算程序使用 SPIR-V、单个描述符集、每个绑定一个资源。调用方提供与着色器匹配的绑定声明。特化常量按 32 位原始值传递。布局由程序固定，管线缓存按程序句柄和已排序的特化参数检索。纹理支持单平面 2D 和 3D 彩色格式，像素拷贝支持行跨度、平面行数、偏移和 mip 范围。

驱动复用 ResourceSystem 运行时创建的图形队列，要求该队列支持计算。每批用时间线信号量确认完成，完成后再复用命令池、释放临时描述符、处理回读和资源回收。首版在 GPU 端按批次串行，使用保守的全局屏障和通用图像布局。

外部图像通过平台适配器取得一次性 `ExternalImage`。导入、使用、销毁视图和销毁借入纹理必须在同一批次内完成。原提供方继续持有显存，直至取消或完成前禁止复用该图像。D3D11 适配器当前按单个活动槽位交接，归还前不要在同一适配器上处理下一帧。libplacebo 的 GPU 和纹理必须存活到完成或取消。后端等待就绪点并恢复借入布局，GPU 完成后才归还。

## 测试

构建 `HeisenbergRenderHardwareInterfaceTests` 和 `HeisenbergRenderHardwareInterfaceInteropTests`，使用 `ctest -R "^RenderHardwareInterface" --output-on-failure`。多配置生成器还需指定 `-C Release` 或 `-C Debug`。安装 Vulkan 验证层后可设置环境变量 `RENDER_HARDWARE_INTERFACE_VALIDATE=1` 启用验证。
