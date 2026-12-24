#pragma once

#include "renderer/VulkanPipeline.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Supersonic {

// Which of the scene passes' pipeline states a surface shader is built for (HK9). An opaque draw reads neither
// `equation` nor `biased`.
struct SurfaceVariant {
    bool blended{false};
    BlendEquation equation{BlendEquation::Mix};
    // A material's groundBias (HK10): the blended variant with a depth bias toward the camera.
    bool biased{false};
};

// Why a surface shader's bytes are not handed to the driver, or "" when they are. It checks what one walk of the module can:
// the SPIR-V header (a size a multiple of four, the magic number, in this machine's byte order), that no instruction runs
// past the end, that every function is closed and every function called is there, and that the module has the fragment
// "main" the pipeline asks for. It is NOT a validator: a complete module with a broken instruction is the driver's to
// refuse, and a driver need not (lavapipe dies on some).
std::string SurfaceShaderRefusal(const std::vector<char>& code);

// The pipelines of a game's own surface shaders (MaterialComponent::surfaceShaderPath), each built the first time a draw
// asks for it and kept. A shader that cannot be built is logged once per path and its draws are made with the stock
// shader; it is not tried again for that state until Rebuild.
class SurfaceShaders {
public:
    // Builds the pipeline of the shader at `path` for `variant`; throws, or returns null, when it cannot.
    using Make = std::function<std::unique_ptr<VulkanPipeline>(const std::string& path, const SurfaceVariant& variant)>;

    // `offered` is false under the compact scene set, whose layout a surface shader is not written for.
    SurfaceShaders(Make make, bool offered) : m_make(std::move(make)), m_offered(offered) {}

    // The id a draw carries for the shader at `path` drawn as `variant`, building it if it has not been: 0 when it cannot
    // be. One id per path, whatever the variant.
    uint32_t Resolve(const std::string& path, const SurfaceVariant& variant);

    // The pipeline of a variant Resolve has built, or null.
    VulkanPipeline* Find(uint32_t id, const SurfaceVariant& variant) const;

    // Builds again, with `make`, every variant that was built, for a render pass that was replaced (an MSAA change).
    // Ids are kept, so a draw that carries one still means the same shader. The caller has waited for the device.
    void Rebuild(Make make);

    // How many pipelines are built.
    uint32_t Built() const;

private:
    // Opaque, then each blend equation unbiased and biased.
    static constexpr size_t kVariants = 7;
    static size_t indexOf(const SurfaceVariant& variant);
    static SurfaceVariant variantOf(size_t index);

    struct Shader {
        std::string path;
        std::array<std::unique_ptr<VulkanPipeline>, kVariants> built;
        std::array<bool, kVariants> failed{};
        bool reported{false};
    };

    void build(Shader& shader, size_t index);
    void report(Shader& shader, const std::string& why) const;

    Make m_make;
    bool m_offered{true};
    std::vector<Shader> m_shaders;  // id - 1
};

} // namespace Supersonic
