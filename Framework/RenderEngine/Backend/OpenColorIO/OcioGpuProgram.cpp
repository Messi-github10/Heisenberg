#include "OcioProcessor.hpp"

namespace heisenberg::renderer::color {
namespace {

template <class T> void put(std::vector<std::byte>& bytes, size_t offset, const T& value) {
    if (offset > bytes.size() || sizeof(T) > bytes.size() - offset) {
        throw std::runtime_error("OCIO uniform offset exceeds its declared buffer size");
    }
    std::memcpy(bytes.data() + offset, &value, sizeof(T));
}

} // namespace

ColorProcessor::ColorProcessor() = default;
ColorProcessor::~ColorProcessor() = default;
ColorProcessor::ColorProcessor(const ColorProcessor&) = default;
ColorProcessor& ColorProcessor::operator=(const ColorProcessor&) = default;

ColorProcessor::operator bool() const {
    return bool(impl_);
}

void ColorProcessor::applyRGBA(float* pixels, size_t count) const {
    if (!impl_ || (!pixels && count)) {
        throw std::invalid_argument("Invalid ColorProcessor/pixel buffer");
    }

    for (size_t i = 0; i < count; ++i) {
        impl_->cpu->applyRGB(pixels + i * 4);
    }
}

GpuProgram ColorProcessor::gpuProgram() const {
    return *gpuProgramSnapshot();
}

std::shared_ptr<const GpuProgram> ColorProcessor::gpuProgramSnapshot() const {
    if (!impl_) {
        throw std::invalid_argument("Empty ColorProcessor");
    }

    std::lock_guard lock(impl_->gpuMutex);
    if (impl_->gpuSnapshot) {
        return impl_->gpuSnapshot;
    }

    auto desc = OCIO::GpuShaderDesc::CreateShaderDesc();
    desc->setLanguage(OCIO::GPU_LANGUAGE_GLSL_VK_4_6);
    desc->setFunctionName("heisenbergColor");
    desc->setResourcePrefix("heisenberg_ocio_");
    desc->setDescriptorSetIndex(1, 1);
    desc->setAllowTexture1D(false);
    impl_->processor->getDefaultGPUProcessor()->extractGpuShaderInfo(desc);

    GpuProgram result;
    result.cacheId = desc->getCacheID();
    result.shaderText = desc->getShaderText();
    result.functionName = desc->getFunctionName();
    result.uniformData.resize(desc->getUniformBufferSize());

    if (desc->getNumUniforms()) {
        result.uniformUpdate = [desc] {
            std::vector<std::byte> bytes(desc->getUniformBufferSize());

            for (unsigned i = 0; i < desc->getNumUniforms(); ++i) {
                OCIO::GpuShaderDesc::UniformData data;
                desc->getUniform(i, data);
                const auto offset = data.m_bufferOffset;

                switch (data.m_type) {
                case OCIO::UNIFORM_DOUBLE:
                    put(bytes, offset, float(data.m_getDouble()));
                    break;

                case OCIO::UNIFORM_BOOL:
                    put(bytes, offset, int32_t(data.m_getBool() ? 1 : 0));
                    break;

                case OCIO::UNIFORM_FLOAT3: {
                    const auto& value = data.m_getFloat3();
                    for (size_t j = 0; j < 3; ++j) {
                        put(bytes, offset + j * 4, value[j]);
                    }
                    break;
                }

                case OCIO::UNIFORM_VECTOR_FLOAT: {
                    const int size = data.m_vectorFloat.m_getSize();
                    const float* values = data.m_vectorFloat.m_getVector();

                    if (size < 0 || (size && !values)) {
                        throw std::runtime_error("Invalid OCIO uniform array");
                    }

                    for (int j = 0; j < size; ++j) {
                        put(bytes, offset + size_t(j) * 16, values[j]);
                    }
                    break;
                }

                case OCIO::UNIFORM_VECTOR_INT: {
                    const int size = data.m_vectorInt.m_getSize();
                    const int* values = data.m_vectorInt.m_getVector();

                    if (size < 0 || (size && !values)) {
                        throw std::runtime_error("Invalid OCIO uniform array");
                    }

                    for (int j = 0; j < size; ++j) {
                        put(bytes, offset + size_t(j) * 16, int32_t(values[j]));
                    }
                    break;
                }

                default:
                    throw std::runtime_error("Unsupported OCIO uniform type");
                }
            }

            return bytes;
        };
        result.uniformData = result.uniformUpdate();
    }

    for (unsigned i = 0; i < desc->getNumTextures(); ++i) {
        const char *texture, *sampler;
        OCIO::GpuShaderCreator::TextureType channel;
        OCIO::GpuShaderCreator::TextureDimensions dimensions;
        OCIO::Interpolation interpolation;
        GpuLut lut;

        desc->getTexture(i, texture, sampler, lut.width, lut.height, channel, dimensions, interpolation);
        if (dimensions != OCIO::GpuShaderCreator::TEXTURE_2D) {
            throw std::runtime_error("OCIO generated an unexpected 1D texture");
        }

        lut.channels = channel == OCIO::GpuShaderCreator::TEXTURE_RED_CHANNEL ? 1 : 3;
        lut.binding = desc->getTextureShaderBindingIndex(i);
        lut.linearInterpolation = interpolation != OCIO::INTERP_NEAREST;

        const float* values = nullptr;
        desc->getTextureValues(i, values);
        lut.values.assign(values, values + size_t(lut.width) * lut.height * lut.channels);
        result.luts.push_back(std::move(lut));
    }

    for (unsigned i = 0; i < desc->getNum3DTextures(); ++i) {
        const char *texture, *sampler;
        OCIO::Interpolation interpolation;
        GpuLut lut;

        desc->get3DTexture(i, texture, sampler, lut.width, interpolation);
        lut.height = lut.depth = lut.width;
        lut.is3D = true;
        lut.binding = desc->get3DTextureShaderBindingIndex(i);
        // Tetrahedral interpolation is emitted as explicit shader sampling;
        // hardware filtering remains nearest for that path.
        lut.linearInterpolation = interpolation == OCIO::INTERP_LINEAR;

        const float* values = nullptr;
        desc->get3DTextureValues(i, values);
        lut.values.assign(values, values + size_t(lut.width) * lut.height * lut.depth * 3);
        result.luts.push_back(std::move(lut));
    }

    impl_->gpuSnapshot = std::make_shared<GpuProgram>(std::move(result));
    return impl_->gpuSnapshot;
}

} // namespace heisenberg::renderer::color
