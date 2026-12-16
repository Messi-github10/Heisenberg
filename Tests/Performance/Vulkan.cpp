#include <Utiles/Performance/GpuPerformance.hpp>
#include <gtest/gtest.h>
#include <thread>
#include <vector>

namespace {
struct Device {
    ~Device() {
        if (device) {
            vkDeviceWaitIdle(device);
            vkDestroyCommandPool(device, pool, nullptr);
            vkDestroyBuffer(device, buffer, nullptr);
            vkFreeMemory(device, memory, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }

    VkInstance instance{};
    VkDevice device{};
    VkCommandPool pool{};
    VkBuffer buffer{};
    VkDeviceMemory memory{};
};
}

void runVulkan() {
    Device d;
    if (volkInitialize() != VK_SUCCESS || volkGetInstanceVersion() < VK_API_VERSION_1_1)
        GTEST_SKIP() << "Vulkan 1.1 unavailable";
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create.pApplicationInfo = &app;
    ASSERT_EQ(vkCreateInstance(&create, nullptr, &d.instance), VK_SUCCESS);
    volkLoadInstance(d.instance);
    uint32_t n = 0;
    ASSERT_EQ(vkEnumeratePhysicalDevices(d.instance, &n, nullptr), VK_SUCCESS);
    if (!n) GTEST_SKIP() << "No Vulkan devices";
    std::vector<VkPhysicalDevice> devices(n);
    ASSERT_EQ(vkEnumeratePhysicalDevices(d.instance, &n, devices.data()), VK_SUCCESS);
    VkPhysicalDevice physical{};
    uint32_t family = 0, bits = 0;
    for (auto candidate : devices) {
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &n, nullptr);
        std::vector<VkQueueFamilyProperties> props(n);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &n, props.data());
        for (uint32_t i=0; i<n; ++i) {
            if (!(props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !props[i].timestampValidBits) continue;
            physical = candidate;
            family = i;
            bits = props[i].timestampValidBits;
            break;
        }
        if (physical) break;
    }
    if (!physical) GTEST_SKIP() << "No graphics queue supporting timestamps";
    VkPhysicalDeviceIDProperties ids{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &ids};
    vkGetPhysicalDeviceProperties2(physical, &props);
    std::cout << props.properties.deviceName << '\n';
    if (!ids.deviceLUIDValid) GTEST_SKIP() << "No DXGI adapter LUID";
    ASSERT_TRUE(Performance::monitorAdapter(ids.deviceLUID));
    float priority = 1;
    VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    q.queueFamilyIndex = family;
    q.queueCount = 1;
    q.pQueuePriorities = &priority;
    VkDeviceCreateInfo ci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    ci.queueCreateInfoCount = 1;
    ci.pQueueCreateInfos = &q;
    ASSERT_EQ(vkCreateDevice(physical, &ci, nullptr, &d.device), VK_SUCCESS);
    volkLoadDevice(d.device);
    VkQueue queue{};
    vkGetDeviceQueue(d.device, family, 0, &queue);
    VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pc.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pc.queueFamilyIndex = family;
    ASSERT_EQ(vkCreateCommandPool(d.device, &pc, nullptr, &d.pool), VK_SUCCESS);
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = d.pool;
    ca.commandBufferCount = 1;
    VkCommandBuffer cmd{};
    ASSERT_EQ(vkAllocateCommandBuffers(d.device, &ca, &cmd), VK_SUCCESS);
    VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bc.size = 16*1024*1024;
    bc.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    ASSERT_EQ(vkCreateBuffer(d.device, &bc, nullptr, &d.buffer), VK_SUCCESS);
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(d.device, d.buffer, &req);
    VkPhysicalDeviceMemoryProperties mem{};
    vkGetPhysicalDeviceMemoryProperties(physical, &mem);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    for (; alloc.memoryTypeIndex < mem.memoryTypeCount; ++alloc.memoryTypeIndex) {
        auto i = alloc.memoryTypeIndex;
        if ((req.memoryTypeBits & (1u<<i)) &&
            (mem.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) break;
    }
    ASSERT_LT(alloc.memoryTypeIndex, mem.memoryTypeCount);
    ASSERT_EQ(vkAllocateMemory(d.device, &alloc, nullptr, &d.memory), VK_SUCCESS);
    ASSERT_EQ(vkBindBufferMemory(d.device, d.buffer, d.memory, 0), VK_SUCCESS);
    Performance::GpuPerformance gpu(physical, d.device, queue, cmd, bits);
    ASSERT_NE(gpu.get(), nullptr);
    for (unsigned round=0; round<5; ++round) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        ASSERT_EQ(vkResetCommandBuffer(cmd, 0), VK_SUCCESS);
        ASSERT_EQ(vkBeginCommandBuffer(cmd, &begin), VK_SUCCESS);
        gpu.collect(cmd);
        if (round < 4) {
            PERF_GPU_SCOPE(gpu, cmd, "FillBuffer");
            vkCmdFillBuffer(cmd, d.buffer, 0, VK_WHOLE_SIZE, round);
        }
        ASSERT_EQ(vkEndCommandBuffer(cmd), VK_SUCCESS);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        ASSERT_EQ(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE), VK_SUCCESS);
        // The test uses a single buffer. Wait before re-recording it and retrieving timestamps.
        ASSERT_EQ(vkQueueWaitIdle(queue), VK_SUCCESS);
        PERF_FRAME();
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}
