#pragma once

// Hand-assembled SPIR-V for the surface shader tests (HK9): no compiler is on every machine that runs them, and a game's
// shader is only ever handed to the engine as a .spv.

#include <cstdint>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <string>
#include <vector>

namespace SpirvFixtures {

struct Module {
    // Magic, version 1.0, generator, bound, schema. The bound is above every id used here.
    std::vector<uint32_t> words{0x07230203u, 0x00010000u, 0u, 64u, 0u};

    void op(uint32_t opcode, std::initializer_list<uint32_t> operands) {
        words.push_back((static_cast<uint32_t>(operands.size() + 1) << 16) | opcode);
        words.insert(words.end(), operands.begin(), operands.end());
    }

    std::vector<char> bytes() const {
        std::vector<char> out(words.size() * 4);
        std::memcpy(out.data(), words.data(), out.size());
        return out;
    }
};

constexpr uint32_t kMain = 0x6E69616Du;  // "main"

inline void write(const std::string& path, const std::vector<char>& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// A fragment shader that writes (record.albedoColor.r, surfaceClock.x, surfaceClock.y, 1) for the draw's own record:
//   layout(location = 6) flat in int fragInstance;
//   layout(location = 0) out vec4 outColor;
//   the scene block's clock at `clockOffset`, and InstanceData at set 0 binding 11.
inline Module fragment(uint32_t clockOffset) {
    Module m;
    // ids: 1 main, 2 fragInstance, 3 outColor, 4 void, 5 fn type, 6 float, 7 vec4, 8 mat4, 9 int, 10 record, 11 runtime array,
    // 12 instance buffer struct, 13 its pointer, 14 the buffer, 15 int input pointer, 16 vec4 output pointer, 17 vec4 buffer
    // pointer, 18 int 0, 19 int 1, 20 scene struct, 21 its pointer, 22 the scene block, 23 vec4 uniform pointer, 24 float 1.
    m.op(17, {1});                             // OpCapability Shader
    m.op(14, {0, 1});                          // OpMemoryModel Logical GLSL450
    m.op(15, {4, 1, kMain, 0, 2, 3});          // OpEntryPoint Fragment %1 "main" %2 %3
    m.op(16, {1, 7});                          // OpExecutionMode %1 OriginUpperLeft
    m.op(71, {2, 30, 6});                      // fragInstance: Location 6
    m.op(71, {2, 14});                         //               Flat
    m.op(71, {3, 30, 0});                      // outColor: Location 0
    m.op(71, {11, 6, 128});                    // runtime array: ArrayStride 128
    m.op(72, {10, 0, 5});                      // record 0: ColMajor
    m.op(72, {10, 0, 7, 16});                  //           MatrixStride 16
    const uint32_t offsets[8] = {0, 64, 80, 96, 112, 116, 120, 124};
    for (uint32_t i = 0; i < 8; ++i) m.op(72, {10, i, 35, offsets[i]});
    m.op(71, {12, 3});                         // BufferBlock
    m.op(72, {12, 0, 35, 0});
    m.op(72, {12, 0, 24});                     // NonWritable
    m.op(71, {14, 34, 0});                     // set 0
    m.op(71, {14, 33, 11});                    // binding 11
    m.op(71, {20, 2});                         // scene struct: Block
    m.op(72, {20, 0, 35, clockOffset});
    m.op(71, {22, 34, 0});
    m.op(71, {22, 33, 0});                     // binding 0
    m.op(19, {4});                             // void
    m.op(33, {5, 4});                          // void()
    m.op(22, {6, 32});                         // float
    m.op(23, {7, 6, 4});                       // vec4
    m.op(24, {8, 7, 4});                       // mat4
    m.op(21, {9, 32, 1});                      // int
    m.op(30, {10, 8, 7, 7, 7, 9, 9, 9, 9});    // InstanceData
    m.op(29, {11, 10});                        // InstanceData[]
    m.op(30, {12, 11});                        // InstanceBuffer
    m.op(32, {13, 2, 12});                     // Uniform pointer
    m.op(59, {13, 14, 2});                     // the buffer
    m.op(32, {15, 1, 9});                      // Input int*
    m.op(59, {15, 2, 1});                      // fragInstance
    m.op(32, {16, 3, 7});                      // Output vec4*
    m.op(59, {16, 3, 3});                      // outColor
    m.op(32, {17, 2, 7});                      // Uniform vec4*
    m.op(43, {9, 18, 0});
    m.op(43, {9, 19, 1});
    m.op(30, {20, 7});                         // scene struct
    m.op(32, {21, 2, 20});
    m.op(59, {21, 22, 2});                     // the scene block
    m.op(43, {6, 24, 0x3F800000u});            // 1.0f
    m.op(54, {4, 1, 0, 5});                    // OpFunction
    m.op(248, {30});                           // label
    m.op(61, {9, 31, 2});                      // i = load fragInstance
    m.op(65, {17, 32, 14, 18, 31, 19});        // &instances[i].albedoColor
    m.op(61, {7, 33, 32});                     // albedo
    m.op(65, {17, 34, 22, 18});                // &ubo.clock
    m.op(61, {7, 35, 34});                     // clock
    m.op(81, {6, 36, 33, 0});                  // albedo.r
    m.op(81, {6, 37, 35, 0});                  // clock.x
    m.op(81, {6, 38, 35, 1});                  // clock.y
    m.op(80, {7, 39, 36, 37, 38, 24});         // vec4
    m.op(62, {3, 39});                         // store
    m.op(253, {});
    m.op(56, {});
    return m;
}

} // namespace SpirvFixtures
