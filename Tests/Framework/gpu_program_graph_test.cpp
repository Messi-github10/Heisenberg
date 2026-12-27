#include <volk.h>
#include <RenderEngine/RenderHardwareInterface/DriverApi/ProgramLibrary.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanPixelFormat.hpp>
#include <Composition/EffectGraph/EffectManifest.hpp>
#include <sstream>
#include <RenderEngine/FrameGraph.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanInterop.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanImageResource.hpp>
#include <RenderEngine/Color/ColorPipeline.hpp>
#include <ResourceSystem/Runtime/Vulkan/VulkanContext.hpp>
#include <ResourceSystem/Runtime/Vulkan/VulkanQueueSync.hpp>
#include <gtest/gtest.h>
#include <array>
#include <bit>
#include <cstring>
#include <stdexcept>

namespace {
using namespace heisenberg::effects;
using namespace heisenberg::vulkan;
namespace rhi = heisenberg::RenderHardwareInterface;
namespace renderer = heisenberg::renderer;
namespace color = heisenberg::renderer::color;
constexpr GraphImageContract cctContract{ImageType::RGBA16F,
    ColorPrimaries::aces_ap1, ColorTransfer::acescct, AlphaMode::straight};

std::shared_ptr<GpuProgram> gainProgram(float gain = 1.0f) {
    auto result = std::make_shared<GpuProgram>();
    result->cacheId = "graph-test-gain";
    result->functionName = "gain";
    result->shaderText = "layout(std140,set=1,binding=0) uniform Params {float gainValue;};"
        "vec4 gain(vec4 c){return vec4(c.rgb*gainValue,0.0);}";
    result->uniformData.resize(sizeof(float));
    std::memcpy(result->uniformData.data(), &gain, sizeof(float));
    return result;
}
void check(VkResult result) {
    if (result != VK_SUCCESS) throw std::runtime_error("GPU graph test VkResult " + std::to_string(int(result)));
}
float halfFloat(uint16_t value) {
    const uint32_t sign = uint32_t(value & 0x8000u) << 16;
    uint32_t exponent = (value >> 10) & 31u, mantissa = value & 1023u, bits;
    if (!exponent) {
        if (!mantissa) bits = sign;
        else { int shift = 0; while (!(mantissa & 1024u)) { mantissa <<= 1; ++shift; }
            bits = sign | (uint32_t(113-shift) << 23) | ((mantissa & 1023u) << 13); }
    } else if (exponent == 31) bits = sign | 0x7f800000u | (mantissa << 13);
    else bits = sign | ((exponent+112u) << 23) | (mantissa << 13);
    return std::bit_cast<float>(bits);
}
class GpuProgramGraphTest : public testing::Test {
protected:
    VulkanImageContext context{};
    VkCommandPool pool = VK_NULL_HANDLE;
    uint64_t validationBaseline = 0;
    void SetUp() override {
        auto& shared = heisenberg::renderer::VulkanContext::instance();
        try {
            shared.initLoader();
            if (!shared.vkInstance()) shared.createInstance(false);
            if (!shared.device()) shared.createDevice();
            context = {shared.vkInstance(), shared.physicalDevice(), shared.device(),
                shared.graphicsQueue(), shared.graphicsQueueFamily()};
            validationBaseline = shared.validationErrorCount();
            VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            info.queueFamilyIndex = context.queueFamilyIndex;
            check(vkCreateCommandPool(context.device, &info, nullptr, &pool));
        } catch (const std::exception& e) { GTEST_SKIP() << "No Vulkan GPU: " << e.what(); }
    }
    void TearDown() override {
        if (context.device) {
            heisenberg::renderer::synchronizedQueueWaitIdle(context.queue);
            if (pool) vkDestroyCommandPool(context.device, pool, nullptr);
            EXPECT_EQ(heisenberg::renderer::VulkanContext::instance().validationErrorCount(), validationBaseline);
        }
    }
    template<class Record> void submit(Record record) {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = pool; alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; alloc.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(context.device, &alloc, &cmd));
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        check(vkBeginCommandBuffer(cmd, &begin)); record(cmd); check(vkEndCommandBuffer(cmd));
        VkFence fence = VK_NULL_HANDLE;
        VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(context.device, &info, nullptr, &fence));
        VkSubmitInfo submission{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submission.commandBufferCount = 1; submission.pCommandBuffers = &cmd;
        check(heisenberg::renderer::synchronizedQueueSubmit(context.queue, 1, &submission, fence));
        check(vkWaitForFences(context.device, 1, &fence, VK_TRUE, UINT64_MAX));
        vkDestroyFence(context.device, fence, nullptr);
        vkFreeCommandBuffers(context.device, pool, 1, &cmd);
    }
    static void transition(VkCommandBuffer cmd, VulkanImageRef ref, VkImageLayout next) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.image = ref.image; barrier.oldLayout = ref.layout; barrier.newLayout = next;
        barrier.srcAccessMask = ref.layout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            0, 0, nullptr, 0, nullptr, 1, &barrier);
    }
    std::unique_ptr<VulkanImageResource> image(std::array<float,4> pixel) {
        auto result = std::make_unique<VulkanImageResource>(context);
        if (!result->ensure({17,19}, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT
                | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, kWorkingImageContract))
            throw std::runtime_error("Could not allocate graph input");
        auto ref = result->ref();
        submit([&](VkCommandBuffer cmd) {
            transition(cmd, ref, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkClearColorValue clear{}; std::memcpy(clear.float32, pixel.data(), sizeof(clear.float32));
            VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            vkCmdClearColorImage(cmd, ref.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
            ref.layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            transition(cmd, ref, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        });
        result->setLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        return result;
    }
    std::vector<float> download(VulkanImageRef ref) {
        if (ref.ready.valid()) {
            VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            wait.semaphoreCount = 1; wait.pSemaphores = &ref.ready.semaphore; wait.pValues = &ref.ready.value;
            check(vkWaitSemaphores(context.device, &wait, UINT64_MAX));
        }
        const size_t count = size_t(ref.extent.width)*ref.extent.height*4;
        VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE;
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = count*sizeof(uint16_t); info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        check(vkCreateBuffer(context.device, &info, nullptr, &buffer));
        VkMemoryRequirements req{}; vkGetBufferMemoryRequirements(context.device, buffer, &req);
        VkPhysicalDeviceMemoryProperties props{}; vkGetPhysicalDeviceMemoryProperties(context.physicalDevice, &props);
        uint32_t type = UINT32_MAX;
        for (uint32_t i=0;i<props.memoryTypeCount;++i)
            if ((req.memoryTypeBits & (1u<<i)) && (props.memoryTypes[i].propertyFlags
                & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
                == (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) { type=i; break; }
        if (type == UINT32_MAX) throw std::runtime_error("No readback memory type");
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = req.size; alloc.memoryTypeIndex = type;
        check(vkAllocateMemory(context.device, &alloc, nullptr, &memory));
        check(vkBindBufferMemory(context.device, buffer, memory, 0));
        submit([&](VkCommandBuffer cmd) {
            transition(cmd, ref, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
            copy.imageExtent = {ref.extent.width,ref.extent.height,1};
            vkCmdCopyImageToBuffer(cmd, ref.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
            auto restore = ref; restore.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            transition(cmd, restore, ref.layout);
        });
        void* mapped = nullptr; check(vkMapMemory(context.device,memory,0,info.size,0,&mapped));
        std::vector<float> result(count);
        for (size_t i=0;i<count;++i) result[i]=halfFloat(static_cast<uint16_t*>(mapped)[i]);
        vkUnmapMemory(context.device,memory); vkDestroyBuffer(context.device,buffer,nullptr);
        vkFreeMemory(context.device,memory,nullptr);
        return result;
    }
    std::unique_ptr<renderer::RenderSession> session;
    std::unique_ptr<VulkanImageResource> destination;

    VulkanImageRef run(const EffectGraph& document, VulkanImageRef input,
                       renderer::EffectRuntime* runtime = nullptr, VulkanImageRef aux = {}) {
        if (!session) session = std::make_unique<renderer::RenderSession>();
        if (!destination) destination = image({});
        renderer::FrameGraph graph(*session);
        auto source = graph.input(rhi::borrowSynchronous(input,
            {{17,19,1},rhi::Format::RGBA16F,rhi::Usage::Sampled},false),
            {"ACEScg",renderer::rg::AlphaMode::Straight});
        if (aux.valid()) {
            auto table = graph.input(rhi::borrowSynchronous(aux,
                {{17,19,1},rhi::Format::RGBA16F,rhi::Usage::Sampled},false),
                {"ACEScg",renderer::rg::AlphaMode::Straight});
            graph.setLutImage(3,table);
        }
        auto result = graph.effects(source, document, {}, runtime);
        graph.renderTo(result,rhi::borrowSynchronous(destination->ref(),graph.outputSpec(result).texture,true));
        return destination->ref();
    }

    static void expectPixels(const std::vector<float>& actual, std::array<float,4> expected, float tolerance=0.003f) {
        for (size_t i=0;i<actual.size();++i) EXPECT_NEAR(actual[i],expected[i%4],tolerance) << i;
    }
};

TEST(GpuProgramGraphDocumentTest, ValidatesMixedDomainEdgesAndFixedEndpoints) {
    auto document = EffectGraph::emptyStage();
    const auto encode = document.addProgramNode(gainProgram(), kWorkingImageContract, cctContract);
    const auto contrast = document.addNode("grade_contrast_acescct", {{"contrast",1.4f}}, {}, cctContract, cctContract);
    const auto decode = document.addProgramNode(gainProgram(), cctContract, kWorkingImageContract);
    ASSERT_NE(encode,0u); ASSERT_NE(contrast,0u); ASSERT_NE(decode,0u);
    ASSERT_TRUE(document.connect({1,0},{encode,0}));
    ASSERT_TRUE(document.connect({encode,0},{contrast,0}));
    ASSERT_TRUE(document.connect({contrast,0},{decode,0}));
    ASSERT_TRUE(document.connect({decode,0},{2,0}));
    std::string error; EXPECT_TRUE(document.validate(&error)) << error;
    auto mismatch = EffectGraph::emptyStage();
    const auto wrong = mismatch.addProgramNode(gainProgram(), cctContract, kWorkingImageContract);
    ASSERT_TRUE(mismatch.connect({1,0},{wrong,0})); ASSERT_TRUE(mismatch.connect({wrong,0},{2,0}));
    EXPECT_FALSE(mismatch.validate(&error)); EXPECT_NE(error.find("contracts"),std::string::npos);
}

TEST_F(GpuProgramGraphTest, DynamicUniformSnapshotsAndReplacementInputsKeepResources) {
    auto document = EffectGraph::emptyStage();
    const auto id = document.addProgramNode(gainProgram(),kWorkingImageContract,kWorkingImageContract);
    ASSERT_TRUE(document.connect({1,0},{id,0})); ASSERT_TRUE(document.connect({id,0},{2,0}));
    auto source = image({-0.125f,0.25f,2.0f,0.75f});
    auto replacement = image({0.5f,-0.25f,1.0f,0.5f});
    VkImage firstOutput = VK_NULL_HANDLE;
    for (const float gain : {1.0f,2.0f,0.5f}) {
        auto program = gainProgram(gain);
        program->uniformUpdate = [data=program->uniformData] { return data; };
        ASSERT_TRUE(document.setProgram(id,program));
        auto output = run(document,source->ref());
        EXPECT_EQ(session->programCount(),1u);
        if (!firstOutput) firstOutput=output.image; EXPECT_EQ(output.image,firstOutput);
        expectPixels(download(output),{-0.125f*gain,0.25f*gain,2.0f*gain,0.75f});
    }
    auto invalidUniforms = gainProgram();
    invalidUniforms->uniformUpdate = [] { return std::vector<std::byte>(8); };
    ASSERT_TRUE(document.setProgram(id,invalidUniforms));
    EXPECT_THROW(run(document,source->ref()),std::invalid_argument);
    ASSERT_TRUE(document.setProgram(id,gainProgram(0.5f)));
    EXPECT_NO_THROW(run(document,source->ref()));
    auto changed = gainProgram(); changed->cacheId += "new"; EXPECT_FALSE(document.setProgram(id,changed));
    EXPECT_FALSE(document.setProgram(1,gainProgram()));
    auto output = run(document,replacement->ref());
    expectPixels(download(output),{0.25f,-0.125f,0.5f,0.5f});
}

TEST_F(GpuProgramGraphTest, AbandonedGraphReturnsLoanAndDiscardsUnsubmittedPrograms) {
    auto source = image({0.5f,0.25f,1.0f,1.0f});
    renderer::RenderSession local;
    int returns = 0;
    {
        renderer::FrameGraph graph(local);
        auto input = graph.input(rhi::borrowSynchronous(source->ref(),
            {{17,19,1},rhi::Format::RGBA16F,rhi::Usage::Sampled},false,
            [&](auto) { ++returns; }), {"ACEScg",renderer::rg::AlphaMode::Straight});
        graph.color(input,*gainProgram(2),graph.spec(input).contract);
        EXPECT_EQ(local.programCount(),1u);
    }
    EXPECT_EQ(returns,1);
    EXPECT_EQ(local.programCount(),0u);
    EXPECT_EQ(local.stats().compilations,0u);
}

TEST_F(GpuProgramGraphTest, SharedPipelineKeepsSeparateConstantsInOneBatch) {
    auto document = EffectGraph::emptyStage();
    auto first = document.addProgramNode(gainProgram(2), kWorkingImageContract, kWorkingImageContract);
    auto second = document.addProgramNode(gainProgram(3), kWorkingImageContract, kWorkingImageContract);
    ASSERT_TRUE(document.connect({1,0},{first,0}));
    ASSERT_TRUE(document.connect({first,0},{second,0}));
    ASSERT_TRUE(document.connect({second,0},{2,0}));
    auto source = image({0.125f,-0.25f,0.5f,0.75f});
    expectPixels(download(run(document,source->ref())),{0.75f,-1.5f,3.0f,0.75f});
    EXPECT_EQ(session->programCount(),1u);
}

TEST_F(GpuProgramGraphTest, MixedConversionAndOperatorNodesMatchCpuReference) {
    color::ColorPipeline pipeline;
    auto document = EffectGraph::emptyStage();
    const auto encode = document.addProgramNode(pipeline.processor("ACEScg","ACEScct").gpuProgramSnapshot(),kWorkingImageContract,cctContract);
    const auto contrast = document.addNode("grade_contrast_acescct",{{"contrast",1.4f}},{},cctContract,cctContract);
    const auto decode = document.addProgramNode(pipeline.processor("ACEScct","ACEScg").gpuProgramSnapshot(),cctContract,kWorkingImageContract);
    ASSERT_TRUE(document.connect({1,0},{encode,0})); ASSERT_TRUE(document.connect({encode,0},{contrast,0}));
    ASSERT_TRUE(document.connect({contrast,0},{decode,0})); ASSERT_TRUE(document.connect({decode,0},{2,0}));
    auto source=image({0.125f,0.25f,0.5f,0.75f});

    std::array<float,4> expected{0.125f,0.25f,0.5f,0.75f};
    pipeline.processor("ACEScg","ACEScct").applyRGBA(expected.data(),1);
    for (int c=0;c<3;++c) expected[c]=(expected[c]-0.4135884024924423f)*1.4f+0.4135884024924423f;
    pipeline.processor("ACEScct","ACEScg").applyRGBA(expected.data(),1);
    auto output = run(document,source->ref()); EXPECT_EQ(output.contract,kWorkingImageContract);
    expectPixels(download(output),expected,0.006f);
}

TEST_F(GpuProgramGraphTest, Float2DAnd3DLutsUseSuppliedBindingsAndSurviveWarmFrames) {
    auto program=gainProgram(); program->cacheId="graph-test-textures";
    program->shaderText = "layout(std140,set=1,binding=0) uniform Params {float gainValue;};"
        "layout(set=1,binding=3) uniform sampler2D shaper;"
        "layout(set=1,binding=7) uniform sampler3D cube;"
        "vec4 gain(vec4 c){return vec4((texture(shaper,vec2(0.5)).rgb+texture(cube,vec3(0.5)).rgb)*gainValue,0.0);}";
    GpuLut two; two.binding=3; two.width=3; two.height=2; two.values.resize(18);
    for (size_t i=0;i<two.values.size();++i) two.values[i]=std::array{-0.125f,0.5f,2.0f}[i%3];
    GpuLut three; three.binding=7; three.width=three.height=three.depth=3; three.is3D=true; three.values.resize(81);
    for (size_t i=0;i<three.values.size();++i) three.values[i]=std::array{0.25f,0.125f,-0.5f}[i%3];
    program->luts={two,three};
    program->sharedLuts = std::make_shared<const std::vector<GpuLut>>(std::move(program->luts));
    auto document=EffectGraph::emptyStage();
    const auto id=document.addProgramNode(program,kWorkingImageContract,kWorkingImageContract);
    ASSERT_TRUE(document.connect({1,0},{id,0})); ASSERT_TRUE(document.connect({id,0},{2,0}));
    auto source=image({0.1f,0.2f,0.3f,0.75f});
    for (const float gain : {1.0f,2.0f,0.5f}) {
        auto update=std::make_shared<GpuProgram>(*program);
        EXPECT_EQ(update->sharedLuts, program->sharedLuts);
        EXPECT_EQ(update->textures().front().values.data(), program->textures().front().values.data());
        std::memcpy(update->uniformData.data(),&gain,sizeof(float)); ASSERT_TRUE(document.setProgram(id,update));
        auto output = run(document,source->ref());
        expectPixels(download(output),{0.125f*gain,0.625f*gain,1.5f*gain,0.75f});
    }
}

TEST_F(GpuProgramGraphTest, DirectAliasReturnsInputLeaseWithoutDispatch) {
    auto source = image({0.25f,0.5f,1,0.75f});
    renderer::RenderSession local;
    EXPECT_FALSE(local.capabilities().device.empty());
    EXPECT_EQ(local.backend(),"Vulkan");
    renderer::EffectRuntime runtime;
    namespace media = heisenberg::media;
    runtime.setImage(media::VideoFormat{17,19,24,media::imageFormatFromName("rgba16f")});
    std::atomic<int> returned = 0;
    renderer::FrameGraph frame(local);
    auto input = frame.input(rhi::borrowSynchronous(source->ref(),
        {{17,19,1},rhi::Format::RGBA16F,rhi::Usage::Sampled},false,[&](auto){ ++returned; }),
        {"ACEScg",renderer::rg::AlphaMode::Straight});
    auto output = frame.effects(input,EffectGraph::passthrough(),{},&runtime);
    ASSERT_EQ(output,input);
    frame.submitAlias(output).wait();
    EXPECT_EQ(returned,1);
    EXPECT_EQ(local.programCount(),0u);
    expectPixels(download(source->ref()),{0.25f,0.5f,1,0.75f});
}

TEST_F(GpuProgramGraphTest, ProgramRoundTripThroughFloat32Intermediate) {
    auto doc = EffectGraph::emptyStage();
    auto fp32 = kWorkingImageContract;
    fp32.format = ImageType::RGBA32F;
    auto up = doc.addProgramNode(gainProgram(2.f),kWorkingImageContract,fp32);
    auto down = doc.addProgramNode(gainProgram(0.5f),fp32,kWorkingImageContract);
    ASSERT_TRUE(doc.connect({1,0},{up,0}) && doc.connect({up,0},{down,0}) && doc.connect({down,0},{2,0}));
    EXPECT_FALSE(doc.setEnabled(up,false));
    EXPECT_EQ(doc.indexOf(up),2u);
    ASSERT_TRUE(doc.nodeAt(2));
    EXPECT_EQ(doc.nodeAt(2)->inputCount(),1);
    EXPECT_EQ(doc.nodeAt(2)->outputCount(),1);
    EXPECT_EQ(doc.nodeAt(2)->displayName(),"gain");
    renderer::EffectRuntime runtime;
    auto source = image({-0.125f,0.625f,1.5f,0.75f});
    expectPixels(download(run(doc,source->ref(),&runtime)),{-0.125f,0.625f,1.5f,0.75f});
    auto middle = runtime.port({up,0},true);
    ASSERT_TRUE(middle.has_value());
    EXPECT_EQ(middle->texture.format,rhi::Format::RGBA32F);
}

TEST_F(GpuProgramGraphTest, ManifestMultiPassHistogramFrameTimeAndBypass) {
    EffectGraph document;
    std::string error;
    ASSERT_TRUE(document.loadManifest(EFFECT_FIXTURE_DIR "/effects.json",&error)) << error;
    std::istringstream json(R"({
        "version":1,
        "nodes":[{"id":1,"type":"input"},{"id":2,"type":"output"},
                 {"id":3,"type":"test.steps","parameters":{"activeFlag":true,"directionX":9}},
                 {"id":4,"type":"test.bins"}],
        "edges":[
          {"output":{"nodeId":1,"pinIndex":0},"input":{"nodeId":3,"pinIndex":0}},
          {"output":{"nodeId":3,"pinIndex":0},"input":{"nodeId":4,"pinIndex":0}},
          {"output":{"nodeId":4,"pinIndex":0},"input":{"nodeId":2,"pinIndex":0}}]})");
    ASSERT_TRUE(document.loadFromJson(json,&error)) << error;
    EXPECT_FALSE(document.updateParameter(3,{{"activeFlag",1.f}}));
    EXPECT_FALSE(document.updateParameter(3,{{"gain",1.25f}}));
    auto source = image({0.125f,0.25f,1.25f,0.5f});
    renderer::EffectRuntime runtime;
    int formats = 0;
    runtime.onFormatChanged = [&](const auto& spec) {
        ++formats;
        EXPECT_EQ(spec.texture.size.width,17u);
    };
    runtime.time.frameIndex = 12;
    runtime.prepare = [](auto id,const auto& time,auto& params) {
        if (id == 3) params.at("gain") = float(time.frameIndex)/32;
    };
    std::array<uint32_t,256> bins{};
    for (bool enabled : {true,false,true}) {
        ASSERT_TRUE(document.setEnabled(3,enabled));
        auto out = run(document,source->ref(),&runtime);
        expectPixels(download(out),enabled ? std::array{0.5f,0.625f,1.25f,0.5f} : std::array{0.125f,0.25f,1.25f,0.5f});
        ASSERT_TRUE(runtime.histogramBins(4,bins));
        EXPECT_EQ(bins[enabled ? 128 : 32],17*19);
        EXPECT_EQ(bins[enabled ? 32 : 128],0);
    }
    EXPECT_EQ(formats,1);
    EXPECT_TRUE(runtime.port({4,0},false).has_value());
    EXPECT_FALSE(runtime.port({4,1},false).has_value());
    EXPECT_TRUE(document.setVisible(3,false));
    EXPECT_TRUE(document.setEnabled(4,false));
    expectPixels(download(run(document,source->ref(),&runtime)),{0.125f,0.25f,1.25f,0.5f});
    EXPECT_FALSE(runtime.histogramBins(4,bins));
    runtime.declaredInput = runtime.port({1,0},true);
    runtime.declaredInput->texture.size.width++;
    EXPECT_THROW(run(document,source->ref(),&runtime),std::invalid_argument);
}

TEST_F(GpuProgramGraphTest, AuxiliaryTextureIdentityAndSecondOutput) {
    auto source = image({0.5f,0.125f,2,0.25f});
    auto lut = image({1,2,3,1});
    for (bool identity : {false,true}) {
        auto doc = EffectGraph::emptyStage();
        ASSERT_TRUE(doc.loadManifest(EFFECT_FIXTURE_DIR "/effects.json"));
        auto id = doc.addNode(identity ? "test.identity" : "test.lookup");
        ASSERT_EQ(id,3u);
        EXPECT_FALSE(doc.setVisible(id,false));
        ASSERT_TRUE(doc.connect({1,0},{id,0}));
        ASSERT_TRUE(doc.connect({id,1},{2,0}));
        if (!identity) EXPECT_THROW(run(doc,source->ref()),std::invalid_argument);
        auto out = run(doc,source->ref(),nullptr,identity ? VulkanImageRef{} : lut->ref());
        expectPixels(download(out),identity ? std::array{0.f,0.f,0.f,0.25f} : std::array{1.f,2.f,3.f,0.25f});
    }
}

TEST_F(GpuProgramGraphTest, V1LogNumbersAndTransparentBlur) {
    auto source = image({0.18f,0.18f,0.18f,1.f});
    auto doc = EffectGraph::emptyStage();
    doc.setProjectV1(true);
    auto id = doc.addNode("grade_contrast_acescct",{{"contrast",1.4f}});
    ASSERT_TRUE(doc.connect({1,0},{id,0}) && doc.connect({id,0},{2,0}));
    expectPixels(download(run(doc,source->ref())),{0.08656f,0.08656f,0.08656f,1.f});
    doc.clearLines();
    ASSERT_TRUE(doc.removeNode(id));
    id = doc.addNode("grade_gaussian_blur_acescg");
    ASSERT_TRUE(doc.connect({1,0},{id,0}) && doc.connect({id,0},{2,0}));
    auto hidden = image({1,0,0,0});
    expectPixels(download(run(doc,hidden->ref())),{0,0,0,0});
    expectPixels(download(run(EffectGraph::passthrough(),hidden->ref())),{1,0,0,0});
}

TEST_F(GpuProgramGraphTest, ManifestResizeAndAsyncSubmit) {
    auto doc = EffectGraph::emptyStage();
    ASSERT_TRUE(doc.loadManifest(EFFECT_FIXTURE_DIR "/effects.json"));
    auto id = doc.addNode("test.size",{{"width",int32_t(13)},{"height",int32_t(11)}});
    ASSERT_TRUE(doc.connect({1,0},{id,0}) && doc.connect({id,0},{2,0}));
    auto source = image({0.25f,0.75f,1.f,1.f});
    VulkanImageResource target(context);
    ASSERT_TRUE(target.ensure({13,11},VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT,kWorkingImageContract));
    renderer::RenderSession local;
    renderer::FrameGraph frame(local);
    auto input = frame.input(rhi::borrowSynchronous(source->ref(),
        {{17,19,1},rhi::Format::RGBA16F,rhi::Usage::Sampled},false),{"ACEScg",renderer::rg::AlphaMode::Straight});
    auto result = frame.effects(input,doc);
    auto desc = frame.spec(result).texture;
    EXPECT_EQ(desc.size.width,13u);
    EXPECT_EQ(desc.size.height,11u);
    auto ready = frame.submitTo(result,rhi::borrowDestination(target.ref(),desc));
    ready.wait();
    target.setLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    expectPixels(download(target.ref()),{0.25f,0.75f,1.f,1.f});
}

TEST(EffectProgramContract, ChecksAllBuiltInShadersAgainstDriverLayouts) {
    for (auto id : {"color.contrast","color.saturation","color.exposure","filter.gaussian_blur",
                    "blend.layer","blend.normal","mask.crop","transform.resize","generator.black",
                    "temporal.denoise","temporal.denoise.preview","image.copy16","image.copy32"}) {
        SCOPED_TRACE(id);
        auto desc = rhi::imageOperatorProgram(id);
        ++desc.localSize.x;
        EXPECT_THROW(rhi::validateOperatorProgram(desc),std::invalid_argument);
    }
}

TEST(EffectProgramContract, RejectsBindingAndOffsetDrift) {
    EffectManifest library(EFFECT_FIXTURE_DIR "/effects.json");
    auto d = library.find("test.steps");
    ASSERT_TRUE(d);
    using enum rhi::BindingType;
    std::vector<rhi::Binding> bindings{{0,StorageImage},{1,StorageImage},{2,UniformBuffer}};
    auto desc = rhi::manifestProgram(d->binary,bindings,16,d->resources);
    EXPECT_EQ(desc.localSize.x,16u);
    auto invalid = d->resources;
    auto pos = invalid.find("\"gain\":8");
    ASSERT_NE(pos,std::string::npos);
    invalid.replace(pos,8,"\"gain\":0");
    EXPECT_THROW(rhi::manifestProgram(d->binary,bindings,16,invalid),std::invalid_argument);
    bindings[0].type = rhi::BindingType::SampledImage;
    EXPECT_THROW(rhi::manifestProgram(d->binary,bindings,16,d->resources),std::invalid_argument);
}

TEST(EffectProgramContract, PixelFormatMetadataAndNativeMapping) {
    namespace media = heisenberg::media;
    auto planar = media::imageFormatGetDesc(media::imageFormatFromName("yuv420p"));
    EXPECT_EQ(planar.numPlanes,3);
    EXPECT_EQ(planar.chromaXs,1);
    EXPECT_EQ(planar.chromaYs,1);
    auto half = media::imageFormatFromName("rgba16f");
    EXPECT_EQ(toVulkanFormat(half),VK_FORMAT_R16G16B16A16_SFLOAT);
    EXPECT_EQ(fromVulkanFormat(toVulkanFormat(half)),half);
    EXPECT_EQ(media::imageFormatFromAvPixelFormat(media::imageFormatToAvPixelFormat(half)),half);
}
} // namespace
