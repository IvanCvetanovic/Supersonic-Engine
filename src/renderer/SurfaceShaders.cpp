#include "renderer/SurfaceShaders.hpp"
#include "core/AssetIO.hpp"

#include "core/Log.hpp"

#include <algorithm>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>

namespace Supersonic {

namespace {

constexpr uint32_t kSpirvMagic = 0x07230203u;
constexpr size_t kSpirvHeaderWords = 5;
constexpr uint32_t kOpEntryPoint = 15u;
constexpr uint32_t kOpFunction = 54u;
constexpr uint32_t kOpFunctionEnd = 56u;
constexpr uint32_t kOpFunctionCall = 57u;
constexpr uint32_t kFragmentExecutionModel = 4u;

// Why the module's instructions cannot be all of one, or "": every instruction fits, every function is closed, the fragment
// "main" is one of its functions and every function it calls is one of them. Any module cut off part-way (a partly written
// file) fails one of these, and the driver must not be handed one: lavapipe dies on it instead of refusing it.
std::string walkRefusal(const std::vector<uint32_t>& words) {
    std::vector<uint32_t> defined;
    std::vector<uint32_t> called;
    uint32_t main = 0;
    bool open = false;
    size_t at = kSpirvHeaderWords;
    while (at < words.size()) {
        const uint32_t count = words[at] >> 16;
        const uint32_t opcode = words[at] & 0xFFFFu;
        if (count == 0 || count > words.size() - at) return "cut off or corrupt: an instruction runs past the end";
        // Execution model, function id, then the name as bytes, terminated by a zero.
        if (opcode == kOpEntryPoint && count >= 5 && words[at + 1] == kFragmentExecutionModel) {
            char name[8] = {};
            std::memcpy(name, &words[at + 3], sizeof(name));
            if (std::strcmp(name, "main") == 0) main = words[at + 2];
        } else if (opcode == kOpFunction && count >= 5) {
            if (open) return "cut off or corrupt: a function inside a function";
            open = true;
            defined.push_back(words[at + 2]);
        } else if (opcode == kOpFunctionEnd) {
            if (!open) return "cut off or corrupt: a function ends that never began";
            open = false;
        } else if (opcode == kOpFunctionCall && count >= 4) {
            called.push_back(words[at + 3]);
        }
        at += count;
    }
    if (main == 0) return "no fragment entry point named main (was a .frag compiled into it?)";
    if (open) return "cut off: its last function is not ended";
    const auto has = [&defined](uint32_t id) { return std::find(defined.begin(), defined.end(), id) != defined.end(); };
    if (!has(main) || !std::all_of(called.begin(), called.end(), has)) return "cut off: it calls a function it does not have";
    return {};
}

} // namespace

std::string SurfaceShaderRefusal(const std::vector<char>& code) {
    if (code.size() % 4 != 0 || code.size() < kSpirvHeaderWords * 4) {
        return "not SPIR-V: " + std::to_string(code.size()) + " bytes, which is not a whole number of words of a module";
    }
    std::vector<uint32_t> words(code.size() / 4);
    std::memcpy(words.data(), code.data(), code.size());
    if (words[0] != kSpirvMagic) return "not SPIR-V: the first word is not its magic number";
    return walkRefusal(words);
}

size_t SurfaceShaders::indexOf(const SurfaceVariant& variant) {
    if (!variant.blended) return 0;
    return 1 + static_cast<size_t>(variant.equation) * 2 + (variant.biased ? 1 : 0);
}

SurfaceVariant SurfaceShaders::variantOf(size_t index) {
    if (index == 0) return {};
    return {true, static_cast<BlendEquation>((index - 1) / 2), ((index - 1) % 2) == 1};
}

void SurfaceShaders::report(Shader& shader, const std::string& why) const {
    if (shader.reported) return;
    shader.reported = true;
    SUPERSONIC_LOG_ERROR("SurfaceShaders") << shader.path << ": " << why << ". Its materials draw with the stock shader."
                                           << std::endl;
}

void SurfaceShaders::build(Shader& shader, size_t index) {
    const std::unique_ptr<std::istream> file = AssetIO::Open(shader.path, std::ios::binary);
    if (!file) {
        shader.failed[index] = true;
        report(shader, "cannot be read");
        return;
    }
    const std::vector<char> code((std::istreambuf_iterator<char>(*file)), std::istreambuf_iterator<char>());
    if (const std::string refusal = SurfaceShaderRefusal(code); !refusal.empty()) {
        shader.failed[index] = true;
        report(shader, refusal);
        return;
    }
    try {
        shader.built[index] = m_make(shader.path, variantOf(index));
        if (!shader.built[index]) {
            shader.failed[index] = true;
            report(shader, "no pipeline was built");
        }
    } catch (const std::exception& error) {
        shader.failed[index] = true;
        report(shader, error.what());
    }
}

uint32_t SurfaceShaders::Resolve(const std::string& path, const SurfaceVariant& variant) {
    if (path.empty()) return 0;
    size_t at = 0;
    while (at < m_shaders.size() && m_shaders[at].path != path) ++at;
    if (at == m_shaders.size()) {
        m_shaders.emplace_back();
        m_shaders.back().path = path;
    }
    Shader& shader = m_shaders[at];
    const size_t index = indexOf(variant);
    if (!m_offered) {
        report(shader, "surface shaders are not offered with the compact scene set of this GPU");
        return 0;
    }
    if (!shader.built[index] && !shader.failed[index]) build(shader, index);
    return shader.built[index] ? static_cast<uint32_t>(at + 1) : 0;
}

VulkanPipeline* SurfaceShaders::Find(uint32_t id, const SurfaceVariant& variant) const {
    if (id == 0 || id > m_shaders.size()) return nullptr;
    return m_shaders[id - 1].built[indexOf(variant)].get();
}

void SurfaceShaders::Rebuild(Make make) {
    m_make = std::move(make);
    for (Shader& shader : m_shaders) {
        for (size_t index = 0; index < kVariants; ++index) {
            if (!shader.built[index]) continue;
            shader.built[index].reset();
            build(shader, index);
        }
    }
}

uint32_t SurfaceShaders::Built() const {
    uint32_t count = 0;
    for (const Shader& shader : m_shaders) {
        for (const std::unique_ptr<VulkanPipeline>& pipeline : shader.built) count += pipeline ? 1u : 0u;
    }
    return count;
}

} // namespace Supersonic
