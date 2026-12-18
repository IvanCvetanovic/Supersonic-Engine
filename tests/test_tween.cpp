// Tween and easing (S18).
//
// A tween runs on the tick and is in the state hash while it exists, so what it computes is part of what a replay
// reproduces. Two claims are held here that a picture would never show: the curves are the same BITS on every
// platform (a table made by a transcription in another language, tools/easing_ref.py, not recorded from this
// build), and the tween's own arithmetic lands on its target to the bit, loops and ping-pongs where it says, and
// folds into the hash exactly while it exists and not one byte before.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/Easing.hpp"
#include "core/StateHash.hpp"
#include "core/TweenSystem.hpp"

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>

using namespace Supersonic;

namespace {

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

std::string readFile(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

std::string hex(uint32_t bits) {
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08X", bits);
    return text;
}

float floatOf(uint32_t bits) {
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

// Written by tools/easing_ref.py: `python3 tools/easing_ref.py --write tests/test_tween.cpp`. Do not edit by hand.
// BEGIN GOLDEN easing
constexpr size_t kEaseSamples = 22;
constexpr uint32_t kEaseInputBits[kEaseSamples] = {0x00000000u, 0x3D800000u, 0x3E000000u, 0x3E400000u, 0x3E800000u, 0x3EA00000u, 0x3EC00000u, 0x3EE00000u, 0x3F000000u, 0x3F100000u, 0x3F200000u, 0x3F300000u, 0x3F400000u, 0x3F500000u, 0x3F600000u, 0x3F700000u, 0x3F800000u, 0x3A83126Fu, 0x3DCCCCCDu, 0x3EAAAAABu, 0x3F333333u, 0x3F7FBE77u};
constexpr uint32_t kEaseGolden[31][kEaseSamples] = {
    {0x00000000u, 0x3D800000u, 0x3E000000u, 0x3E400000u, 0x3E800000u, 0x3EA00000u, 0x3EC00000u, 0x3EE00000u, 0x3F000000u, 0x3F100000u, 0x3F200000u, 0x3F300000u, 0x3F400000u, 0x3F500000u, 0x3F600000u, 0x3F700000u, 0x3F800000u, 0x3A83126Fu, 0x3DCCCCCDu, 0x3EAAAAABu, 0x3F333333u, 0x3F7FBE77u}, // 0 Linear
    {0x00000000u, 0x3B800000u, 0x3C800000u, 0x3D100000u, 0x3D800000u, 0x3DC80000u, 0x3E100000u, 0x3E440000u, 0x3E800000u, 0x3EA20000u, 0x3EC80000u, 0x3EF20000u, 0x3F100000u, 0x3F290000u, 0x3F440000u, 0x3F610000u, 0x3F800000u, 0x358637BEu, 0x3C23D70Bu, 0x3DE38E3Au, 0x3EFAE147u, 0x3F7F7CFFu}, // 1 InQuad
    {0x00000000u, 0x3DF80000u, 0x3E700000u, 0x3EAE0000u, 0x3EE00000u, 0x3F070000u, 0x3F1C0000u, 0x3F2F0000u, 0x3F400000u, 0x3F4F0000u, 0x3F5C0000u, 0x3F670000u, 0x3F700000u, 0x3F770000u, 0x3F7C0000u, 0x3F7F0000u, 0x3F800000u, 0x3B0301A8u, 0x3E428F5Cu, 0x3F0E38E4u, 0x3F68F5C2u, 0x3F7FFFEFu}, // 2 OutQuad
    {0x00000000u, 0x3C000000u, 0x3D000000u, 0x3D900000u, 0x3E000000u, 0x3E480000u, 0x3E900000u, 0x3EC40000u, 0x3F000000u, 0x3F1E0000u, 0x3F380000u, 0x3F4E0000u, 0x3F600000u, 0x3F6E0000u, 0x3F780000u, 0x3F7E0000u, 0x3F800000u, 0x360637BEu, 0x3CA3D70Bu, 0x3E638E3Au, 0x3F51EB85u, 0x3F7FFFDEu}, // 3 InOutQuad
    {0x00000000u, 0x39800000u, 0x3B000000u, 0x3BD80000u, 0x3C800000u, 0x3CFA0000u, 0x3D580000u, 0x3DAB8000u, 0x3E000000u, 0x3E364000u, 0x3E7A0000u, 0x3EA66000u, 0x3ED80000u, 0x3F095000u, 0x3F2B8000u, 0x3F52F000u, 0x3F800000u, 0x30897061u, 0x3A83126Fu, 0x3D17B427u, 0x3EAF9DB2u, 0x3F7F3B97u}, // 4 InCubic
    {0x00000000u, 0x3E344000u, 0x3EA90000u, 0x3EED6000u, 0x3F140000u, 0x3F2CD000u, 0x3F418000u, 0x3F527000u, 0x3F600000u, 0x3F6A9000u, 0x3F728000u, 0x3F783000u, 0x3F7C0000u, 0x3F7E5000u, 0x3F7F8000u, 0x3F7FF000u, 0x3F800000u, 0x3B446956u, 0x3E8AC083u, 0x3F3425EDu, 0x3F791687u, 0x3F800000u}, // 5 OutCubic
    {0x00000000u, 0x3A800000u, 0x3C000000u, 0x3CD80000u, 0x3D800000u, 0x3DFA0000u, 0x3E580000u, 0x3EAB8000u, 0x3F000000u, 0x3F2A4000u, 0x3F4A0000u, 0x3F60C000u, 0x3F700000u, 0x3F794000u, 0x3F7E0000u, 0x3F7FC000u, 0x3F800000u, 0x31897061u, 0x3B83126Fu, 0x3E17B427u, 0x3F645A1Cu, 0x3F800000u}, // 6 InOutCubic
    {0x00000000u, 0x37800000u, 0x39800000u, 0x3AA20000u, 0x3B800000u, 0x3C1C4000u, 0x3CA20000u, 0x3D161000u, 0x3D800000u, 0x3DCD0800u, 0x3E1C4000u, 0x3E64C400u, 0x3EA20000u, 0x3EDF2200u, 0x3F161000u, 0x3F45C100u, 0x3F800000u, 0x2B8CBCCEu, 0x38D1B718u, 0x3C4A4589u, 0x3E75DCC5u, 0x3F7EFA41u}, // 7 InQuart
    {0x00000000u, 0x3E68FC00u, 0x3ED3E000u, 0x3F106F00u, 0x3F2F0000u, 0x3F46CF00u, 0x3F58F000u, 0x3F665F00u, 0x3F700000u, 0x3F769F00u, 0x3F7AF000u, 0x3F7D8F00u, 0x3F7F0000u, 0x3F7FAF00u, 0x3F7FF000u, 0x3F7FFF00u, 0x3F800000u, 0x3B82E023u, 0x3EB013A9u, 0x3F4D6E9Eu, 0x3F7DED29u, 0x3F800000u}, // 8 OutQuart
    {0x00000000u, 0x39000000u, 0x3B000000u, 0x3C220000u, 0x3D000000u, 0x3D9C4000u, 0x3E220000u, 0x3E961000u, 0x3F000000u, 0x3F34F800u, 0x3F578000u, 0x3F6C7800u, 0x3F780000u, 0x3F7D7800u, 0x3F7F8000u, 0x3F7FF800u, 0x3F800000u, 0x2D0CBCCEu, 0x3A51B718u, 0x3DCA4589u, 0x3F6F6944u, 0x3F800000u}, // 9 InOutQuart
    {0x00000000u, 0x35800000u, 0x38000000u, 0x39730000u, 0x3A800000u, 0x3B435000u, 0x3BF30000u, 0x3C834E00u, 0x3D000000u, 0x3D66A900u, 0x3DC35000u, 0x3E1D46C0u, 0x3E730000u, 0x3EB54BA0u, 0x3F034E00u, 0x3F3964F0u, 0x3F800000u, 0x26901D7Fu, 0x3727C5ADu, 0x3B86D907u, 0x3E2C1A8Au, 0x3F7EB8FBu}, // 10 InQuint
    {0x00000000u, 0x3E8D3620u, 0x3EF96400u, 0x3F255A30u, 0x3F434000u, 0x3F58AE50u, 0x3F679600u, 0x3F719570u, 0x3F780000u, 0x3F7BE590u, 0x3F7E1A00u, 0x3F7F3CB0u, 0x3F7FC000u, 0x3F7FF0D0u, 0x3F7FFE00u, 0x3F7FFFF0u, 0x3F800000u, 0x3BA3833Du, 0x3ED1AB4Cu, 0x3F5E49BFu, 0x3F7F60BFu, 0x3F800000u}, // 11 OutQuint
    {0x00000000u, 0x37800000u, 0x3A000000u, 0x3B730000u, 0x3C800000u, 0x3D435000u, 0x3DF30000u, 0x3E834E00u, 0x3F000000u, 0x3F3E5900u, 0x3F61A000u, 0x3F73CB00u, 0x3F7C0000u, 0x3F7F0D00u, 0x3F7FE000u, 0x3F7FFF00u, 0x3F800000u, 0x28901D7Fu, 0x3927C5ADu, 0x3D86D907u, 0x3F760BF6u, 0x3F800000u}, // 12 InOutQuint
    {0x00000000u, 0x3B9DC980u, 0x3C9D6840u, 0x3D305F50u, 0x3D9BE510u, 0x3DF1D340u, 0x3E2C933Cu, 0x3E686FF0u, 0x3E95F61Au, 0x3EBB30CEu, 0x3EE38C4Cu, 0x3F07528Au, 0x3F1E0876u, 0x3F35AFE8u, 0x3F4E0E8Fu, 0x3F66E859u, 0x3F800000u, 0x35A80000u, 0x3C49B6C0u, 0x3E0930A4u, 0x3F0BC747u, 0x3F7F990Fu}, // 13 InSine
    {0x00000000u, 0x3DC8BD36u, 0x3E47C5C2u, 0x3E94A031u, 0x3EC3EF16u, 0x3EF15AE9u, 0x3F0E39DAu, 0x3F226799u, 0x3F3504F3u, 0x3F45E403u, 0x3F54DB31u, 0x3F61C597u, 0x3F6C835Eu, 0x3F74FA0Bu, 0x3F7B14BEu, 0x3F7EC46Du, 0x3F800000u, 0x3ACDE328u, 0x3E20305Cu, 0x3F000000u, 0x3F641901u, 0x3F7FFFEBu}, // 14 OutSine
    {0x00000000u, 0x3C1D6840u, 0x3D1BE510u, 0x3DAC933Cu, 0x3E15F61Au, 0x3E638C4Cu, 0x3E9E0876u, 0x3ECE0E8Fu, 0x3F000000u, 0x3F18F8B8u, 0x3F30FBC5u, 0x3F471CECu, 0x3F5A827Au, 0x3F6A6D99u, 0x3F7641AFu, 0x3F7D8A60u, 0x3F800000u, 0x36260000u, 0x3CC878F0u, 0x3E800000u, 0x3F4B3C8Cu, 0x3F7FFFD6u}, // 15 InOutSine
    {0x00000000u, 0x3AC5672Au, 0x3B1837F0u, 0x3B6AC0C7u, 0x3BB504F3u, 0x3C0B95C2u, 0x3C5744FDu, 0x3CA5FED7u, 0x3D000000u, 0x3D45672Au, 0x3D9837F0u, 0x3DEAC0C7u, 0x3E3504F3u, 0x3E8B95C2u, 0x3ED744FDu, 0x3F25FED7u, 0x3F800000u, 0x3A80E3EDu, 0x3B000000u, 0x3C214519u, 0x3E000000u, 0x3F7E3B51u}, // 16 InExpo
    {0x00000000u, 0x3EB40252u, 0x3F145D82u, 0x3F3A351Fu, 0x3F52BEC3u, 0x3F62A7E7u, 0x3F6CF902u, 0x3F73A98Du, 0x3F780000u, 0x3F7AD009u, 0x3F7CA2ECu, 0x3F7DD1A9u, 0x3F7E95F6u, 0x3F7F153Fu, 0x3F7F67C8u, 0x3F7F9D4Cu, 0x3F800000u, 0x3BE25880u, 0x3F000000u, 0x3F669A02u, 0x3F7E0000u, 0x3F7FBF8Eu}, // 17 OutExpo
    {0x00000000u, 0x3A9837F0u, 0x3B3504F3u, 0x3BD744FDu, 0x3C800000u, 0x3D1837F0u, 0x3DB504F3u, 0x3E5744FDu, 0x3F000000u, 0x3F4A2EC1u, 0x3F695F62u, 0x3F767C81u, 0x3F7C0000u, 0x3F7E5176u, 0x3F7F4AFBu, 0x3F7FB3E4u, 0x3F800000u, 0x3A01C96Fu, 0x3B000000u, 0x3D4B2FF8u, 0x3F780000u, 0x3F7FDF8Eu}, // 18 InOutExpo
    {0x00000000u, 0x3B002010u, 0x3C008103u, 0x3C9149D3u, 0x3D0210A7u, 0x3D4D2309u, 0x3D957404u, 0x3DCE6694u, 0x3E0930A3u, 0x3E315C0Du, 0x3E60A3E8u, 0x3E8C3190u, 0x3EAD5805u, 0x3ED5861Cu, 0x3F041085u, 0x3F26EA70u, 0x3F800000u, 0x350637C0u, 0x3BA4406Du, 0x3D6A4112u, 0x3E925BDEu, 0x3F748DE5u}, // 19 InCirc
    {0x00000000u, 0x3EB22B20u, 0x3EF7DEF6u, 0x3F153CF2u, 0x3F2953FDu, 0x3F39E738u, 0x3F47D706u, 0x3F53A8FDu, 0x3F5DB3D7u, 0x3F66332Eu, 0x3F6D517Fu, 0x3F732DCFu, 0x3F77DEF6u, 0x3F7B75B1u, 0x3F7DFDFCu, 0x3F7F7FE0u, 0x3F800000u, 0x3D372205u, 0x3EDF2CF6u, 0x3F3ECFA7u, 0x3F74355Cu, 0x3F7FFFF8u}, // 20 OutCirc
    {0x00000000u, 0x3B808103u, 0x3C8210A7u, 0x3D157404u, 0x3D8930A3u, 0x3DE0A3E8u, 0x3E2D5805u, 0x3E841085u, 0x3F000000u, 0x3F3DF7BDu, 0x3F54A9FFu, 0x3F63EB83u, 0x3F6ED9ECu, 0x3F76A8C0u, 0x3F7BEF7Bu, 0x3F7EFEFEu, 0x3F800000u, 0x358637C7u, 0x3C258313u, 0x3E0260B4u, 0x3F666666u, 0x3F7FFFEFu}, // 21 InOutCirc
    {0x00000000u, 0xBBC4308Au, 0xBCAE93B4u, 0xBD2C15B9u, 0xBD835A08u, 0xBDAB779Eu, 0xBDC648CEu, 0xBDCBB2CAu, 0xBDB39ABFu, 0xBD6BCBBDu, 0xBBA79581u, 0x3D96C5A5u, 0x3E3AF8F4u, 0x3EA6C991u, 0x3F01CFB1u, 0x3F3B0250u, 0x3F800000u, 0xB5E40506u, 0xBC6A8631u, 0xBDB648BDu, 0x3DBE316Fu, 0x3F7ECC4Du}, // 22 InBack
    {0x00000000u, 0x3E89FB60u, 0x3EFC609Fu, 0x3F2C9B38u, 0x3F5141C3u, 0x3F6D274Bu, 0x3F80A796u, 0x3F875E5Eu, 0x3F8B39ACu, 0x3F8CBB2Du, 0x3F8C648Du, 0x3F8AB77Au, 0x3F8835A0u, 0x3F8560AEu, 0x3F82BA4Fu, 0x3F80C431u, 0x3F800000u, 0x3B99DA06u, 0x3ED151E7u, 0x3F74AEA1u, 0x3F8A43FBu, 0x3F80000Eu}, // 23 OutBack
    {0x00000000u, 0xBC89509Fu, 0xBD591C7Fu, 0xBDB38AB7u, 0xBDCC25FFu, 0xBD8B3C86u, 0x3CE95506u, 0x3E57D975u, 0x3F000000u, 0x3F4A09A3u, 0x3F78B558u, 0x3F88B3C8u, 0x3F8CC260u, 0x3F8B38ABu, 0x3F86C8E4u, 0x3F822542u, 0x3F800000u, 0xB6ADA8B1u, 0xBD19AD0Eu, 0xBD347FF9u, 0x3F8A1737u, 0x3F80002Bu}, // 24 InOutBack
    {0x00000000u, 0x3A8B95CAu, 0x3B03D339u, 0xBA7308A0u, 0xBBB504F3u, 0xBB108254u, 0x3C3A6DC9u, 0x3C6AC0C3u, 0xBC7FFFF3u, 0xBD3EAD39u, 0xB0F3A15Eu, 0x3DE2C108u, 0x3DB504F4u, 0xBE45672Cu, 0xBEBA6DC9u, 0x3E2BD9E9u, 0x3F800000u, 0xB9F85F97u, 0x3B000000u, 0x3AE008BCu, 0x3E000000u, 0x3F7E2D0Bu}, // 25 InElastic
    {0x00000000u, 0x3F550987u, 0x3FAE9B72u, 0x3F98ACE5u, 0x3F695F62u, 0x3F63A7DFu, 0x3F800000u, 0x3F85F56Au, 0x3F820000u, 0x3F7C54FDu, 0x3F7D1649u, 0x3F804841u, 0x3F80B505u, 0x3F801E61u, 0x3F7F7C2Du, 0x3F7FBA35u, 0x3F800000u, 0x3BE97BCAu, 0x3FA00000u, 0x3F6C8B2Fu, 0x3F808000u, 0x3F800F86u}, // 26 OutElastic
    {0x00000000u, 0x3A8F09E3u, 0xBAB504EAu, 0xBBA4E7EDu, 0x3C441B7Bu, 0x3C9837F1u, 0xBDAA1A3Fu, 0xBD158650u, 0x3F000000u, 0x3F84AC32u, 0x3F8AA1A4u, 0x3F7B3E41u, 0x3F7CEF92u, 0x3F80A4E8u, 0x3F802D41u, 0x3F7FB87Bu, 0x3F800000u, 0x38D0C755u, 0x39B1D0E9u, 0xBB3D0777u, 0x3F79DF24u, 0x3F7FF97Au}, // 27 InOutElastic
    {0x00000000u, 0x3C5C0000u, 0x3D1C0000u, 0x3D7F0000u, 0x3CE00000u, 0x3DC78000u, 0x3E4F0000u, 0x3E7DC000u, 0x3E700000u, 0x3E25C000u, 0x3CF80000u, 0x3E85E000u, 0x3F070000u, 0x3F3BF000u, 0x3F61C000u, 0x3F787000u, 0x3F800000u, 0x3A323DD6u, 0x3C428F5Eu, 0x3E0E38E5u, 0x3EA3851Du, 0x3F7FFF81u}, // 28 InBounce
    {0x00000000u, 0x3CF20000u, 0x3DF20000u, 0x3E882000u, 0x3EF20000u, 0x3F3D1000u, 0x3F784000u, 0x3F569000u, 0x3F440000u, 0x3F409000u, 0x3F4C4000u, 0x3F671000u, 0x3F790000u, 0x3F701000u, 0x3F764000u, 0x3F7C9000u, 0x3F800000u, 0x36FDC163u, 0x3D9AE148u, 0x3F571C73u, 0x3F6E3D70u, 0x3F7FD371u}, // 29 OutBounce
    {0x00000000u, 0x3C9C0000u, 0x3C600000u, 0x3DCF0000u, 0x3DF00000u, 0x3C780000u, 0x3E870000u, 0x3EE1C000u, 0x3F000000u, 0x3F0F2000u, 0x3F3C8000u, 0x3F7C2000u, 0x3F620000u, 0x3F662000u, 0x3F7C8000u, 0x3F7B2000u, 0x3F800000u, 0x3A304253u, 0x3CF5C28Fu, 0x3DA38E40u, 0x3F747AE2u, 0x3F7FD3F0u}, // 30 InOutBounce
};
// END GOLDEN easing

constexpr float kStep = 1.0f / 64.0f; // exact in a float, so a run of ticks adds without a rounding to argue about

const float kZero4[4] = {0.0f, 0.0f, 0.0f, 0.0f};

struct World {
    entt::registry registry;
    entt::entity entity{entt::null};
    World() {
        entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<MaterialComponent>(entity);
        registry.emplace<ScriptComponent>(entity);
        registry.emplace<CameraComponent>(entity);
    }
    TransformComponent& transform() { return registry.get<TransformComponent>(entity); }
};

uint32_t startPosition(World& w, float x, uint32_t easing = Easing::kLinear, float duration = 1.0f,
                       TweenLoop loop = TweenLoop::Once) {
    const float from[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float to[4] = {x, 0.0f, 0.0f, 0.0f};
    return TweenSystem::Start(w.registry, w.entity, TweenTarget::Position, easing, from, to, duration, loop);
}

} // namespace

// --- the curves ---------------------------------------------------------------------------------------------------

static void testEveryCurveIsTheTranscriptionBitForBit() {
    CHECK_EQ(static_cast<uint32_t>(sizeof(kEaseGolden) / sizeof(kEaseGolden[0])), Easing::kCount);
    for (uint32_t kind = 0; kind < Easing::kCount; ++kind) {
        uint32_t wrong = 0;
        std::string first;
        for (size_t i = 0; i < kEaseSamples; ++i) {
            const float t = floatOf(kEaseInputBits[i]);
            const uint32_t got = bitsOf(Easing::Evaluate(kind, t));
            if (got != kEaseGolden[kind][i]) {
                if (wrong == 0) {
                    first = "t=" + std::to_string(t) + " got " + hex(got) + " want " + hex(kEaseGolden[kind][i]);
                }
                ++wrong;
            }
        }
        CHECK_MSG(wrong == 0, std::string(Easing::Name(kind)) + ": " + std::to_string(wrong) + " of " + std::to_string(kEaseSamples) +
                                  " samples differ from tools/easing_ref.py; the first " + first);
    }
}

static void testTheEndsAreExactForEveryKindAndOutOfRangeInputsClamp() {
    for (uint32_t kind = 0; kind < Easing::kCount; ++kind) {
        const std::string name = Easing::Name(kind);
        CHECK_MSG(Easing::Evaluate(kind, 0.0f) == 0.0f, name + " at 0 is exactly 0");
        CHECK_MSG(Easing::Evaluate(kind, 1.0f) == 1.0f, name + " at 1 is exactly 1");
        CHECK_MSG(Easing::Evaluate(kind, -3.0f) == 0.0f, name + " below 0 clamps to 0");
        CHECK_MSG(Easing::Evaluate(kind, 7.0f) == 1.0f, name + " above 1 clamps to 1");
        CHECK_MSG(Easing::Evaluate(kind, std::numeric_limits<float>::quiet_NaN()) == 0.0f, name + " reads a NaN as 0");
        CHECK_MSG(Easing::Evaluate(kind, std::numeric_limits<float>::infinity()) == 1.0f, name + " reads +infinity as 1");
    }
}

static void testLinearIsTheIdentityAndAKindPastTheTableReadsAsLinear() {
    for (size_t i = 0; i < kEaseSamples; ++i) {
        const float t = floatOf(kEaseInputBits[i]);
        CHECK_MSG(Easing::Evaluate(Easing::kLinear, t) == t, "linear returns its input unchanged at " + std::to_string(t));
        CHECK_MSG(Easing::Evaluate(Easing::kCount, t) == t && Easing::Evaluate(9999u, t) == t, "a kind this engine does not know is a straight line");
    }
}

static void testClosedFormMidpointsAndTheKindNumbering() {
    using F = Easing::Family;
    using M = Easing::Mode;
    CHECK_EQ(Easing::Kind(F::Quad, M::In), 1u);
    CHECK_EQ(Easing::Kind(F::Bounce, M::InOut), 30u);
    CHECK_EQ(Easing::Kind(F::Sine, M::Out), 14u);
    CHECK(std::string(Easing::Name(Easing::Kind(F::Elastic, M::Out))) == "OutElastic");
    CHECK(std::string(Easing::Name(Easing::kCount)) == "Unknown");
    CHECK_EQ(Easing::Evaluate(Easing::Kind(F::Quad, M::In), 0.5f), 0.25f);
    CHECK_EQ(Easing::Evaluate(Easing::Kind(F::Quad, M::Out), 0.5f), 0.75f);
    CHECK_EQ(Easing::Evaluate(Easing::Kind(F::Cubic, M::In), 0.5f), 0.125f);
    CHECK_EQ(Easing::Evaluate(Easing::Kind(F::Quart, M::In), 0.5f), 0.0625f);
    CHECK_EQ(Easing::Evaluate(Easing::Kind(F::Quint, M::In), 0.5f), 0.03125f);
    CHECK_NEAR(Easing::Evaluate(Easing::Kind(F::Sine, M::Out), 0.5f), 0.70710678f);
    // Every in-out curve passes through the middle of the box at t = 0.5.
    for (uint32_t family = 0; family < Easing::kFamilyCount; ++family) {
        if (family == F::Back || family == F::Elastic || family == F::Bounce) continue;
        const uint32_t kind = Easing::Kind(static_cast<F>(family), M::InOut);
        CHECK_MSG(std::fabs(Easing::Evaluate(kind, 0.5f) - 0.5f) < 1.0e-6f, std::string(Easing::Name(kind)) + " crosses (0.5, 0.5)");
    }
    // The curves that overshoot do, and the others stay in the box and rise.
    float lowest = 0.0f;
    float highest = 1.0f;
    for (int i = 1; i < 1000; ++i) {
        const float t = static_cast<float>(i) / 1000.0f;
        lowest = std::fmin(lowest, Easing::Evaluate(Easing::Kind(F::Back, M::In), t));
        highest = std::fmax(highest, Easing::Evaluate(Easing::Kind(F::Back, M::Out), t));
    }
    CHECK_MSG(lowest < -0.05f, "InBack dips below 0 before it rises: " + std::to_string(lowest));
    CHECK_MSG(highest > 1.05f, "OutBack goes past 1 before it settles: " + std::to_string(highest));
    for (uint32_t kind = 0; kind <= Easing::Kind(F::Circ, M::InOut); ++kind) {
        float previous = 0.0f;
        bool rises = true;
        for (int i = 1; i <= 512; ++i) {
            const float value = Easing::Evaluate(kind, static_cast<float>(i) / 512.0f);
            rises = rises && value >= previous - 1.0e-7f && value >= 0.0f && value <= 1.0f;
            previous = value;
        }
        CHECK_MSG(rises, std::string(Easing::Name(kind)) + " stays in [0, 1] and never falls");
    }
}

static void testTheCurvesCallNothingFromTheCRuntimeButSqrtAndFmod() {
    // The claim is a property of the source text: a libm sin, cos, pow or exp would give the platform's own last bit and
    // part a replay. DetMath is the only transcendental allowed (and std::sqrt, which IEEE rounds exactly).
    const std::string source = readFile("src/core/Easing.cpp");
    CHECK_MSG(!source.empty(), "tests run from the repository root and read src/core/Easing.cpp");
    for (const char* banned : {"std::sin", "std::cos", "std::pow", "std::exp", "std::log", "std::tan", "std::asin", "std::acos",
                               "std::atan", "std::hypot", "std::cbrt", "std::exp2", "std::sinh", "std::cosh", "std::tanh"}) {
        CHECK_MSG(source.find(banned) == std::string::npos, std::string("Easing.cpp does not call ") + banned);
    }
    // And no unqualified C call: a name followed by a bracket that is not part of a longer name or a qualified one
    // (`dsin(` is this file's helper and `DetMath::sin(` is the engine's).
    for (const char* name : {"sin", "cos", "pow", "exp", "log", "tan", "sinf", "cosf", "powf", "expf", "logf", "atan2", "exp2", "fabs"}) {
        const std::string call = std::string(name) + "(";
        for (size_t at = source.find(call); at != std::string::npos; at = source.find(call, at + 1)) {
            const char before = at == 0 ? ' ' : source[at - 1];
            const bool part = std::isalnum(static_cast<unsigned char>(before)) != 0 || before == '_' || before == ':';
            CHECK_MSG(part, std::string("Easing.cpp calls ") + name + " unqualified");
        }
    }
    CHECK_MSG(source.find("DetMath::sin") != std::string::npos && source.find("DetMath::pow") != std::string::npos,
              "it reaches the transcendentals through DetMath");
}

static void testAOnceTweenLandsOnItsTargetToTheBitAndFinishesOnTheTickItArrives() {
    Tween tween;
    tween.duration = 0.5f; // 32 ticks of 1/64
    tween.from[0] = 0.1f;
    tween.to[0] = 0.7f;
    float value[4];
    int finishedAt = 0;
    float lastBefore = -1.0f;
    for (int tick = 1; tick <= 40; ++tick) {
        if (tween.finished) break;
        const float e = TweenSystem::Advance(tween, kStep);
        TweenSystem::Sample(tween, e, value);
        if (tween.finished && finishedAt == 0) finishedAt = tick;
        if (!tween.finished) lastBefore = value[0];
    }
    CHECK_EQ(finishedAt, 32);
    TweenSystem::Sample(tween, 1.0f, value);
    CHECK_MSG(bitsOf(value[0]) == bitsOf(0.7f), "the last value IS `to`, bit for bit, not to within a rounding");
    CHECK_MSG(lastBefore > 0.1f && lastBefore < 0.7f, "and the tick before was still on the way");
    CHECK_MSG(TweenSystem::Advance(tween, kStep) == 1.0f && tween.elapsed == tween.duration, "a finished tween does not move again");
    float zero[4];
    Tween start;
    start.from[0] = 0.1f;
    start.to[0] = 0.7f;
    TweenSystem::Sample(start, 0.0f, zero);
    CHECK_MSG(bitsOf(zero[0]) == bitsOf(0.1f), "and at 0 it is exactly `from`");
}

static void testALoopWrapsAndNeverFinishesAndAPingPongTurnsBack() {
    Tween loop;
    loop.loop = TweenLoop::Loop;
    loop.duration = 1.0f;
    loop.to[0] = 4.0f;
    float value[4];
    const float expectLoop[8] = {1.0f, 2.0f, 3.0f, 0.0f, 1.0f, 2.0f, 3.0f, 0.0f};
    for (int i = 0; i < 8; ++i) {
        TweenSystem::Sample(loop, TweenSystem::Advance(loop, 0.25f), value);
        CHECK_MSG(value[0] == expectLoop[i] && !loop.finished, "loop tick " + std::to_string(i) + " is " + std::to_string(value[0]));
    }

    Tween pong;
    pong.loop = TweenLoop::PingPong;
    pong.duration = 1.0f;
    pong.to[0] = 4.0f;
    const float expectPong[10] = {1.0f, 2.0f, 3.0f, 4.0f, 3.0f, 2.0f, 1.0f, 0.0f, 1.0f, 2.0f};
    for (int i = 0; i < 10; ++i) {
        TweenSystem::Sample(pong, TweenSystem::Advance(pong, 0.25f), value);
        CHECK_MSG(value[0] == expectPong[i] && !pong.finished, "ping-pong tick " + std::to_string(i) + " is " + std::to_string(value[0]));
        CHECK_MSG(pong.elapsed >= 0.0f && pong.elapsed < 2.0f, "the position in the cycle stays inside one cycle");
    }
}

static void testALongStepClampsOrWrapsAndANonPositiveStepDoesNothing() {
    Tween once;
    once.duration = 1.0f;
    once.to[0] = 9.0f;
    float value[4];
    TweenSystem::Sample(once, TweenSystem::Advance(once, 100.0f), value);
    CHECK_MSG(value[0] == 9.0f && once.finished && once.elapsed == 1.0f, "a step far past the end lands on `to`, once");

    Tween loop;
    loop.loop = TweenLoop::Loop;
    loop.duration = 1.0f;
    loop.to[0] = 8.0f;
    TweenSystem::Sample(loop, TweenSystem::Advance(loop, 3.25f), value);
    CHECK_MSG(value[0] == 2.0f, "a step of three and a quarter cycles is a quarter of the way round: " + std::to_string(value[0]));

    Tween still;
    still.duration = 1.0f;
    TweenSystem::Advance(still, 0.0f);
    TweenSystem::Advance(still, -1.0f);
    TweenSystem::Advance(still, std::numeric_limits<float>::quiet_NaN());
    CHECK_MSG(still.elapsed == 0.0f && !still.finished, "a zero, negative or NaN step moves nothing");

    Tween instant;
    instant.duration = 0.0f;
    instant.to[0] = 5.0f;
    TweenSystem::Sample(instant, TweenSystem::Advance(instant, kStep), value);
    CHECK_MSG(instant.finished && value[0] == 5.0f, "a tween of no length is at its end at once");
}

static void testAnEasedTweenFollowsItsCurve() {
    Tween tween;
    tween.easing = Easing::Kind(Easing::Quad, Easing::In);
    tween.duration = 1.0f;
    tween.to[0] = 100.0f;
    float value[4];
    TweenSystem::Sample(tween, TweenSystem::Advance(tween, 0.5f), value);
    CHECK_MSG(value[0] == 25.0f, "InQuad halfway through is a quarter of the way: " + std::to_string(value[0]));
    float now[4];
    TweenSystem::Current(tween, now);
    CHECK_MSG(now[0] == 25.0f, "Current reads the same without moving it");
}

// --- a tween on an entity -------------------------------------------------------------------------------------------

static void testStartWritesTheFirstValueAtOnceAndEveryTargetWritesItsComponent() {
    World w;
    w.transform().position = glm::vec3(5.0f);
    const float from[4] = {1.0f, 2.0f, 3.0f, 4.0f};
    const float to[4] = {10.0f, 20.0f, 30.0f, 40.0f};
    const uint32_t id = TweenSystem::Start(w.registry, w.entity, TweenTarget::Position, Easing::kLinear, from, to, 1.0f, TweenLoop::Once);
    CHECK_EQ(id, 1u);
    CHECK_MSG(w.transform().position == glm::vec3(1.0f, 2.0f, 3.0f), "the entity is at `from` as soon as Start returns, not a tick later");
    TweenSystem::Update(w.registry, 0.5f);
    CHECK_MSG(w.transform().position == glm::vec3(5.5f, 11.0f, 16.5f), "and halfway after half the time");

    TweenSystem::Start(w.registry, w.entity, TweenTarget::Rotation, Easing::kLinear, from, to, 1.0f, TweenLoop::Once);
    TweenSystem::Start(w.registry, w.entity, TweenTarget::Scale, Easing::kLinear, from, to, 1.0f, TweenLoop::Once);
    TweenSystem::Start(w.registry, w.entity, TweenTarget::MaterialTint, Easing::kLinear, from, to, 1.0f, TweenLoop::Once);
    TweenSystem::Start(w.registry, w.entity, TweenTarget::OrthoHeight, Easing::kLinear, from, to, 1.0f, TweenLoop::Once);
    CHECK_MSG(w.transform().rotation == glm::vec3(1.0f, 2.0f, 3.0f) && w.transform().scale == glm::vec3(1.0f, 2.0f, 3.0f), "rotation and scale are the transform's");
    CHECK_MSG(w.registry.get<MaterialComponent>(w.entity).albedoColor == glm::vec4(1.0f, 2.0f, 3.0f, 4.0f), "the tint has four channels");
    CHECK_MSG(w.registry.get<CameraComponent>(w.entity).orthoHeight == 1.0f, "the camera's ortho height has one");
    TweenSystem::Update(w.registry, 1.0f);
    CHECK_MSG(w.transform().rotation == glm::vec3(10.0f, 20.0f, 30.0f) && w.transform().scale == glm::vec3(10.0f, 20.0f, 30.0f), "all land on `to`");
    CHECK_MSG(w.registry.get<MaterialComponent>(w.entity).albedoColor == glm::vec4(10.0f, 20.0f, 30.0f, 40.0f), "the tint lands on every channel");
    CHECK_MSG(w.registry.get<CameraComponent>(w.entity).orthoHeight == 10.0f, "and so does the camera");

    TweenSystem::Start(w.registry, w.entity, TweenTarget::StateValue, Easing::kLinear, from, to, 1.0f, TweenLoop::Once, "glow");
    const auto& state = w.registry.get<ScriptComponent>(w.entity).state;
    CHECK_MSG(state.size() == 1 && state[0].first == "glow" && state[0].second == 1.0f, "a state value is created under its name at `from`");
    TweenSystem::Update(w.registry, 0.25f);
    const auto& after = w.registry.get<ScriptComponent>(w.entity).state;
    CHECK_MSG(after.size() == 1 && after[0].second == 3.25f, "and updated in place, not appended again");
}

static void testStartRefusesWhatItCannotRun() {
    World w;
    const float good[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float bad[4] = {0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f};
    const float inf[4] = {std::numeric_limits<float>::infinity(), 0.0f, 0.0f, 0.0f};
    auto start = [&](TweenTarget target, const float* from, const float* to, float duration, TweenLoop loop, const char* name = nullptr) {
        return TweenSystem::Start(w.registry, w.entity, target, 0, from, to, duration, loop, name);
    };
    CHECK_MSG(start(TweenTarget::Position, bad, good, 1.0f, TweenLoop::Once) == 0, "a NaN `from` is refused");
    CHECK_MSG(start(TweenTarget::Position, good, inf, 1.0f, TweenLoop::Once) == 0, "an infinite `to` is refused");
    CHECK_MSG(start(TweenTarget::Position, good, good, -1.0f, TweenLoop::Once) == 0, "a negative duration is refused");
    CHECK_MSG(start(TweenTarget::Position, good, good, std::numeric_limits<float>::quiet_NaN(), TweenLoop::Once) == 0, "and a NaN one");
    CHECK_MSG(start(TweenTarget::Position, good, good, 0.0f, TweenLoop::Loop) == 0, "a loop with no length has no value to hold");
    CHECK_MSG(start(TweenTarget::Position, good, good, 0.0f, TweenLoop::PingPong) == 0, "nor has a ping-pong");
    CHECK_MSG(start(static_cast<TweenTarget>(99), good, good, 1.0f, TweenLoop::Once) == 0, "an unknown target is refused");
    CHECK_MSG(start(TweenTarget::Position, good, good, 1.0f, static_cast<TweenLoop>(99)) == 0, "an unknown loop mode is refused");
    CHECK_MSG(start(TweenTarget::StateValue, good, good, 1.0f, TweenLoop::Once, nullptr) == 0, "a state value with no name is refused");
    CHECK_MSG(start(TweenTarget::StateValue, good, good, 1.0f, TweenLoop::Once, "") == 0, "and with an empty one");
    CHECK_MSG(!w.registry.all_of<TweenComponent>(w.entity), "a refused start leaves nothing behind");
    CHECK_MSG(start(TweenTarget::OrthoHeight, bad, good, 1.0f, TweenLoop::Once) != 0, "a channel the target does not use is not read");
    TweenSystem::Stop(w.registry, w.entity, 0u);

    entt::registry bare;
    const entt::entity empty = bare.create();
    CHECK_MSG(TweenSystem::Start(bare, empty, TweenTarget::Position, 0, good, good, 1.0f, TweenLoop::Once) == 0, "an entity with no transform cannot be moved");
    CHECK_MSG(TweenSystem::Start(bare, empty, TweenTarget::MaterialTint, 0, good, good, 1.0f, TweenLoop::Once) == 0, "or tinted");
    CHECK_MSG(TweenSystem::Start(bare, empty, TweenTarget::OrthoHeight, 0, good, good, 1.0f, TweenLoop::Once) == 0, "or zoomed");
    CHECK_MSG(TweenSystem::Start(bare, empty, TweenTarget::StateValue, 0, good, good, 1.0f, TweenLoop::Once, "x") == 0, "or given a state value");
    CHECK_MSG(TweenSystem::Start(bare, entt::null, TweenTarget::Position, 0, good, good, 1.0f, TweenLoop::Once) == 0, "and a null entity is refused");

    for (size_t i = 0; i < kMaxTweensPerEntity; ++i) CHECK_MSG(start(TweenTarget::Position, good, good, 1.0f, TweenLoop::Loop) != 0, "the first sixteen are accepted");
    CHECK_MSG(start(TweenTarget::Position, good, good, 1.0f, TweenLoop::Loop) == 0, "the seventeenth is refused");
}

static void testAFinishedTweenIsSeenForOneTickAndThenGoesAndTakesItsComponentWithIt() {
    World w;
    const uint32_t id = startPosition(w, 8.0f, Easing::kLinear, 0.5f);
    CHECK(TweenSystem::IsActive(w.registry, w.entity, id) && !TweenSystem::IsFinished(w.registry, w.entity, id));
    for (int tick = 1; tick <= 31; ++tick) TweenSystem::Update(w.registry, kStep);
    CHECK_MSG(TweenSystem::IsActive(w.registry, w.entity, id), "running at tick 31 of 32");
    TweenSystem::Update(w.registry, kStep);
    CHECK_MSG(w.transform().position.x == 8.0f, "tick 32 lands on the target exactly");
    CHECK_MSG(TweenSystem::IsFinished(w.registry, w.entity, id) && !TweenSystem::IsActive(w.registry, w.entity, id), "and says so, for a layer or script later in that tick");
    CHECK_MSG(w.registry.all_of<TweenComponent>(w.entity), "the tween is still there for them to ask");
    TweenSystem::Update(w.registry, kStep);
    CHECK_MSG(!TweenSystem::IsFinished(w.registry, w.entity, id) && !TweenSystem::IsActive(w.registry, w.entity, id), "the next tick's step has taken it away");
    CHECK_MSG(!w.registry.all_of<TweenComponent>(w.entity), "and the component with it, so the entity hashes as it did before");
    CHECK_MSG(w.transform().position.x == 8.0f, "the value stays where the tween left it");
}

static void testStopLeavesTheValueAndAnIdIsOnlyThatTween() {
    World w;
    const uint32_t a = startPosition(w, 10.0f);
    const uint32_t b = startPosition(w, 20.0f);
    CHECK_MSG(a == 1u && b == 2u, "ids count up from 1 on an entity");
    TweenSystem::Update(w.registry, 0.5f);
    CHECK_MSG(TweenSystem::Stop(w.registry, w.entity, a) == 1u, "one stopped");
    CHECK_MSG(!TweenSystem::IsActive(w.registry, w.entity, a) && TweenSystem::IsActive(w.registry, w.entity, b), "the other runs on");
    CHECK_MSG(TweenSystem::Stop(w.registry, w.entity, 77u) == 0u, "an id nobody has stops nothing");
    const float where = w.transform().position.x;
    CHECK_MSG(TweenSystem::Stop(w.registry, w.entity, 0u) == 1u && !w.registry.all_of<TweenComponent>(w.entity), "id 0 stops all, and the last one takes the component");
    TweenSystem::Update(w.registry, 0.5f);
    CHECK_MSG(w.transform().position.x == where, "a stopped tween leaves the value where it was");
    CHECK_MSG(TweenSystem::Stop(w.registry, entt::null, 0u) == 0u && !TweenSystem::IsActive(w.registry, entt::null, 1u), "a null entity is not a crash");
}

static void testAnEntityThatLostItsTargetEndsItsTweenAndASwitchedOffOneDoesNotAdvance() {
    World w;
    const uint32_t id = startPosition(w, 10.0f);
    w.registry.remove<TransformComponent>(w.entity);
    TweenSystem::Update(w.registry, 0.25f);
    CHECK_MSG(TweenSystem::IsFinished(w.registry, w.entity, id), "no transform to write: the tween finishes where it is, it does not crash");
    TweenSystem::Update(w.registry, 0.25f);
    CHECK_MSG(!w.registry.all_of<TweenComponent>(w.entity), "and goes the tick after");

    World off;
    const uint32_t other = startPosition(off, 10.0f);
    Activation::SetActive(off.registry, off.entity, false);
    TweenSystem::Update(off.registry, 0.5f);
    CHECK_MSG(off.transform().position.x == 0.0f && TweenSystem::IsActive(off.registry, off.entity, other), "a switched-off entity does not advance its tweens");
    Activation::SetActive(off.registry, off.entity, true);
    TweenSystem::Update(off.registry, 0.5f);
    CHECK_MSG(off.transform().position.x == 5.0f, "and resumes where it was: " + std::to_string(off.transform().position.x));
}

static void testAnIdRestartsFromOneOnceTheEntityHasNoTweenAndAFinishedTweenWaitsForASwitchedOffEntity() {
    // The header said an id was "unique on the entity" and a finish was visible "no later" than the next tick. Neither is
    // the whole truth: the count of ids lives on the component, which goes with the last tween, and the step does not
    // look at a switched-off entity, finished tweens included. The ABI says what is true; this pins it.
    {
        World w;
        const uint32_t first = startPosition(w, 10.0f);
        const uint32_t second = startPosition(w, 20.0f);
        CHECK_MSG(first == 1u && second == 2u, "ids count up from 1");
        CHECK_MSG(TweenSystem::Stop(w.registry, w.entity, 0u) == 2u && !w.registry.all_of<TweenComponent>(w.entity), "stopping the last takes the component");
        const uint32_t again = startPosition(w, 5.0f);
        CHECK_MSG(again == 1u, "so the next tween is #1 again: an id is unique among the tweens held now, not for the entity's life");
        CHECK_MSG(!TweenSystem::IsActive(w.registry, w.entity, 2u), "(and an id that is not held is not running)");
        // A tween that is left running keeps the count going, which is the case the ABI text names.
        const uint32_t next = startPosition(w, 5.0f);
        CHECK_MSG(next == 2u, "while a tween is held the count goes on");
    }
    {
        World w;
        const uint32_t id = startPosition(w, 8.0f, Easing::kLinear, 0.5f);
        for (int tick = 1; tick <= 32; ++tick) TweenSystem::Update(w.registry, kStep);
        CHECK_MSG(TweenSystem::IsFinished(w.registry, w.entity, id), "finished on tick 32");
        Activation::SetActive(w.registry, w.entity, false);
        for (int tick = 0; tick < 5; ++tick) TweenSystem::Update(w.registry, kStep);
        CHECK_MSG(TweenSystem::IsFinished(w.registry, w.entity, id) && w.registry.all_of<TweenComponent>(w.entity), "switched off, the step skips the entity: it is still finished five ticks later");
        Activation::SetActive(w.registry, w.entity, true);
        CHECK_MSG(TweenSystem::IsFinished(w.registry, w.entity, id), "switching it on does not by itself take the tween away");
        TweenSystem::Update(w.registry, kStep);
        CHECK_MSG(!TweenSystem::IsFinished(w.registry, w.entity, id) && !w.registry.all_of<TweenComponent>(w.entity), "the first tick after it is on removes it, and the component");
    }
}

// --- in the hash ---------------------------------------------------------------------------------------------------

static void testATweenIsInTheHashExactlyWhileItExists() {
    World w;
    const uint64_t bare = StateHash::Compute(w.registry);
    startPosition(w, 10.0f);
    const uint64_t started = StateHash::Compute(w.registry);
    CHECK_MSG(started != bare, "a running tween is state: the hash sees it (the entity has not even moved yet)");
    TweenSystem::Update(w.registry, kStep);
    const uint64_t moved = StateHash::Compute(w.registry);
    CHECK_MSG(moved != started, "and its elapsed time");

    World again;
    startPosition(again, 10.0f);
    TweenSystem::Update(again.registry, kStep);
    CHECK_MSG(StateHash::Compute(again.registry) == moved, "two identical runs hash the same");

    World slower;
    startPosition(slower, 10.0f);
    TweenSystem::Update(slower.registry, kStep * 2.0f);
    CHECK_MSG(StateHash::Compute(slower.registry) != moved, "a tween one step further on is a different state");

    World curve;
    startPosition(curve, 10.0f, Easing::Kind(Easing::Cubic, Easing::Out));
    CHECK_MSG(StateHash::Compute(curve.registry) != started, "the curve is state too");

    TweenSystem::Stop(w.registry, w.entity, 0u);
    World reference;
    reference.transform().position = w.transform().position;
    CHECK_MSG(StateHash::Compute(w.registry) != 0u, "(a hash exists)");
    // The world the tween left, with the tween gone, hashes as a world that never had one: not one byte remains.
    World plain;
    plain.transform().position = w.transform().position;
    CHECK_MSG(StateHash::Compute(w.registry) == StateHash::Compute(plain.registry), "with the tween stopped the hash is a world's that never had one");
}

static void testTheNameOfAStateValueAndAFinishedFlagAreStateToo() {
    World a;
    World b;
    const float one[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    TweenSystem::Start(a.registry, a.entity, TweenTarget::StateValue, 0, kZero4, one, 1.0f, TweenLoop::Once, "glow");
    TweenSystem::Start(b.registry, b.entity, TweenTarget::StateValue, 0, kZero4, one, 1.0f, TweenLoop::Once, "glare");
    a.registry.get<ScriptComponent>(a.entity).state.clear();
    b.registry.get<ScriptComponent>(b.entity).state.clear();
    CHECK_MSG(StateHash::Compute(a.registry) != StateHash::Compute(b.registry), "two runs that tween different entries have not agreed");

    World c;
    World d;
    startPosition(c, 4.0f, 0, 0.0f);
    startPosition(d, 4.0f, 0, 0.0f);
    if (auto* tweens = d.registry.try_get<TweenComponent>(d.entity)) tweens->tweens[0].finished = false;
    CHECK_MSG(StateHash::Compute(c.registry) != StateHash::Compute(d.registry), "a finished flag is part of the state");
}

// --- what the mutation pass found alive (S18 closing) -------------------------------------------------------------------
//
// Each of these is a defect that every other case here let through, found by planting it (docs/planning/2026-12-18-s18-mutants/): a curve's NAME that a log line and the Inspector
// show, the lerp that has to land on `to` to the bit, the channels a target does not use, and every field of a tween the hash folds, each alone.

static void testEveryKindHasItsOwnNameAndNoTwoShareOne() {
    static const char* const expected[Easing::kCount] = {
        "Linear",
        "InQuad",    "OutQuad",    "InOutQuad",    "InCubic",   "OutCubic",   "InOutCubic",
        "InQuart",   "OutQuart",   "InOutQuart",   "InQuint",   "OutQuint",   "InOutQuint",
        "InSine",    "OutSine",    "InOutSine",    "InExpo",    "OutExpo",    "InOutExpo",
        "InCirc",    "OutCirc",    "InOutCirc",    "InBack",    "OutBack",    "InOutBack",
        "InElastic", "OutElastic", "InOutElastic", "InBounce",  "OutBounce",  "InOutBounce",
    };
    for (uint32_t kind = 0; kind < Easing::kCount; ++kind) {
        CHECK_MSG(std::string(Easing::Name(kind)) == expected[kind], "kind " + std::to_string(kind) + " is called " + expected[kind] + ", not " + Easing::Name(kind));
    }
}

static void testSampleLandsOnBothEndsToTheBitAndLeavesTheUnusedChannelsAtZero() {
    // `from + (to - from) * e` is not `to` at e = 1 when the two are far apart: 1e8 + (0.5 - 1e8) is 0 in a float, where from * (1 - e) + to * e is 0.5.
    Tween far;
    far.target = TweenTarget::OrthoHeight;
    far.from[0] = 1.0e8f;
    far.to[0] = 0.5f;
    float out[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
    TweenSystem::Sample(far, 1.0f, out);
    CHECK_MSG(out[0] == 0.5f, "e = 1 is exactly `to`: " + std::to_string(out[0]));
    TweenSystem::Sample(far, 0.0f, out);
    CHECK_MSG(out[0] == 1.0e8f, "e = 0 is exactly `from`");

    // The channels a target does not have are zero in a sample, whatever the tween's arrays hold there.
    Tween one;
    one.target = TweenTarget::OrthoHeight;
    for (int i = 1; i < 4; ++i) {
        one.from[i] = 7.0f;
        one.to[i] = 9.0f;
    }
    float junk[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
    TweenSystem::Sample(one, 0.5f, junk);
    CHECK_MSG(junk[1] == 0.0f && junk[2] == 0.0f && junk[3] == 0.0f, "a one-channel target leaves channels 1 to 3 at zero");
    Tween three;
    three.target = TweenTarget::Position;
    three.from[3] = 7.0f;
    three.to[3] = 9.0f;
    float more[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
    TweenSystem::Sample(three, 0.5f, more);
    CHECK_MSG(more[3] == 0.0f, "and a three-channel one leaves the fourth");
    Tween four;
    four.target = TweenTarget::MaterialTint;
    four.from[3] = 1.0f;
    four.to[3] = 3.0f;
    float all[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
    TweenSystem::Sample(four, 0.5f, all);
    CHECK_MSG(all[3] == 2.0f, "and a four-channel one uses all four");
}

// A Position tween that never moves the entity: from and to are both zero, so the transform is the same bits whatever the tween's clock says.
static uint32_t startStill(World& w, float duration, uint32_t easing = Easing::kLinear, TweenLoop loop = TweenLoop::Once, float toX = 0.0f) {
    const float from[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float to[4] = {toX, 0.0f, 0.0f, 0.0f};
    return TweenSystem::Start(w.registry, w.entity, TweenTarget::Position, easing, from, to, duration, loop);
}

static void testEveryTargetRunsToItsEndAStepAtATimeAndFinishesOnlyThere() {
    // The write of a target says whether it found what it writes to, and a tween whose target is "lost" ends. A single step that lands on `to` cannot tell a tween that was ended
    // by a write that wrongly said no from one that ran to its end: so each target is stepped a quarter at a time, and must still be running (and moving) until the last.
    struct Case { TweenTarget target; const char* name; };
    const Case cases[] = {{TweenTarget::Position, "position"}, {TweenTarget::Rotation, "rotation"}, {TweenTarget::Scale, "scale"},
                          {TweenTarget::MaterialTint, "tint"}, {TweenTarget::OrthoHeight, "ortho height"}, {TweenTarget::StateValue, "state value"}};
    for (const Case& c : cases) {
        World w;
        const float from[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        const float to[4] = {8.0f, 8.0f, 8.0f, 8.0f};
        const uint32_t id = TweenSystem::Start(w.registry, w.entity, c.target, Easing::kLinear, from, to, 1.0f, TweenLoop::Once, "v");
        const std::string name = c.name;
        CHECK_MSG(id == 1u, name + " starts");
        const auto read = [&]() -> float {
            switch (c.target) {
            case TweenTarget::Position: return w.transform().position.x;
            case TweenTarget::Rotation: return w.transform().rotation.x;
            case TweenTarget::Scale: return w.transform().scale.x;
            case TweenTarget::MaterialTint: return w.registry.get<MaterialComponent>(w.entity).albedoColor.x;
            case TweenTarget::OrthoHeight: return w.registry.get<CameraComponent>(w.entity).orthoHeight;
            case TweenTarget::StateValue:
                for (const auto& entry : w.registry.get<ScriptComponent>(w.entity).state) if (entry.first == "v") return entry.second;
                return -1.0f;
            }
            return -1.0f;
        };
        for (int quarter = 1; quarter <= 3; ++quarter) {
            TweenSystem::Update(w.registry, 0.25f);
            CHECK_MSG(read() == 2.0f * static_cast<float>(quarter), name + " is at " + std::to_string(2 * quarter) + " after " + std::to_string(quarter) + " quarters: " + std::to_string(read()));
            CHECK_MSG(TweenSystem::IsActive(w.registry, w.entity, id) && !TweenSystem::IsFinished(w.registry, w.entity, id), name + " is still running and not finished");
        }
        TweenSystem::Update(w.registry, 0.25f);
        CHECK_MSG(read() == 8.0f && TweenSystem::IsFinished(w.registry, w.entity, id) && !TweenSystem::IsActive(w.registry, w.entity, id), name + " lands on `to` and is finished at the last quarter");
        if (c.target == TweenTarget::StateValue) {
            size_t entries = 0;
            for (const auto& entry : w.registry.get<ScriptComponent>(w.entity).state) if (entry.first == "v") ++entries;
            CHECK_MSG(entries == 1u, "a tween writes ONE entry of the script's state, however often it steps: " + std::to_string(entries));
        }
    }
}

static void testAStateEntryTheScriptRemovedIsMadeAgainAndTheTweenGoesOn() {
    // The entry a tween writes belongs to the script's state, which the script may clear (a restart of its own). The tween makes it again and is not "lost": it was not
    // the tween that failed to find somewhere to write.
    World w;
    const float from[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float to[4] = {4.0f, 0.0f, 0.0f, 0.0f};
    const uint32_t id = TweenSystem::Start(w.registry, w.entity, TweenTarget::StateValue, Easing::kLinear, from, to, 1.0f, TweenLoop::Once, "v");
    CHECK_EQ(id, 1u);
    w.registry.get<ScriptComponent>(w.entity).state.clear();
    TweenSystem::Update(w.registry, 0.25f);
    const auto& state = w.registry.get<ScriptComponent>(w.entity).state;
    CHECK_MSG(state.size() == 1u && state[0].first == "v" && state[0].second == 1.0f, "the entry is back, at a quarter of the way");
    CHECK_MSG(TweenSystem::IsActive(w.registry, w.entity, id) && !TweenSystem::IsFinished(w.registry, w.entity, id), "and the tween that remade it is still running");
}

static void testTheEdgesOfTheStepAreWhatTheHeaderSays() {
    // A finished tween does nothing, whatever its loop mode: a looping one that was ended by a lost target and is asked to advance stays where it is.
    Tween ended;
    ended.loop = TweenLoop::Loop;
    ended.duration = 1.0f;
    ended.elapsed = 0.25f;
    ended.finished = true;
    CHECK_MSG(TweenSystem::Advance(ended, 0.5f) == 1.0f && ended.elapsed == 0.25f, "a finished tween returns 1 and does not move, looping or not");
    float held[4];
    ended.to[0] = 5.0f;
    TweenSystem::Current(ended, held);
    CHECK_MSG(held[0] == 5.0f, "and what it holds is its end, wherever its clock was");

    // A cycle with no length is finished at once and its clock is left alone (a fmod by zero would make it a NaN).
    Tween zero;
    zero.loop = TweenLoop::Loop;
    zero.duration = 0.0f;
    zero.to[0] = 7.0f;
    CHECK_MSG(TweenSystem::Advance(zero, 0.5f) == 1.0f && zero.finished && zero.elapsed == 0.0f, "a loop with no length finishes at once and its clock stays at zero");
    Tween idle;
    idle.duration = 0.0f;
    idle.to[0] = 7.0f;
    float now[4];
    TweenSystem::Current(idle, now);
    CHECK_MSG(now[0] == 7.0f, "a tween with no length is at its end before anything has stepped it");

    // An entity that never had a tween has nothing to stop; one made instant lands on `to` as Start returns.
    World w;
    CHECK_EQ(TweenSystem::Stop(w.registry, w.entity, 0u), 0u);
    CHECK_EQ(TweenSystem::Stop(w.registry, w.entity, 3u), 0u);
    const float from[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    const float to[4] = {9.0f, 0.0f, 0.0f, 0.0f};
    const uint32_t id = TweenSystem::Start(w.registry, w.entity, TweenTarget::Position, Easing::kLinear, from, to, 0.0f, TweenLoop::Once);
    CHECK_MSG(id == 1u && w.transform().position.x == 9.0f, "an instant tween puts the entity at `to` as Start returns, not at `from`");
    CHECK_MSG(TweenSystem::IsFinished(w.registry, w.entity, id), "and is finished until the next tick");
}

static void testEachFieldOfATweenIsInTheHashOnItsOwn() {
    // Two worlds that differ in ONE field of ONE tween and are the same everywhere else the hash looks: the entity is at the same place in both (a
    // tween that goes nowhere, or that has not run), so only the field itself can tell them apart. A fold that dropped it would hash them equal.
    {   // elapsed
        World a, b;
        startStill(a, 10.0f);
        startStill(b, 10.0f);
        for (int i = 0; i < 3; ++i) TweenSystem::Update(a.registry, kStep);
        for (int i = 0; i < 5; ++i) TweenSystem::Update(b.registry, kStep);
        CHECK_MSG(a.transform().position == b.transform().position, "(the two entities are at the same place)");
        CHECK_MSG(StateHash::Compute(a.registry) != StateHash::Compute(b.registry), "how far a tween has run is state, with nothing else different");
    }
    {   // to
        World a, b;
        startStill(a, 10.0f, Easing::kLinear, TweenLoop::Once, 1.0f);
        startStill(b, 10.0f, Easing::kLinear, TweenLoop::Once, 2.0f);
        CHECK_MSG(a.transform().position == b.transform().position, "(neither has moved)");
        CHECK_MSG(StateHash::Compute(a.registry) != StateHash::Compute(b.registry), "where a tween is going is state");
    }
    {   // duration
        World a, b;
        startStill(a, 10.0f);
        startStill(b, 20.0f);
        CHECK_MSG(StateHash::Compute(a.registry) != StateHash::Compute(b.registry), "how long a tween takes is state");
    }
    {   // the loop mode
        World a, b;
        startStill(a, 10.0f, Easing::kLinear, TweenLoop::Loop);
        startStill(b, 10.0f, Easing::kLinear, TweenLoop::PingPong);
        CHECK_MSG(StateHash::Compute(a.registry) != StateHash::Compute(b.registry), "and whether it loops or turns back");
    }
    {   // the name of a state entry, at the same length (the length is folded too, so two lengths would not show it)
        World a, b;
        const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        TweenSystem::Start(a.registry, a.entity, TweenTarget::StateValue, 0, zero, zero, 1.0f, TweenLoop::Once, "glow");
        TweenSystem::Start(b.registry, b.entity, TweenTarget::StateValue, 0, zero, zero, 1.0f, TweenLoop::Once, "glim");
        a.registry.get<ScriptComponent>(a.entity).state.clear();
        b.registry.get<ScriptComponent>(b.entity).state.clear();
        CHECK_MSG(StateHash::Compute(a.registry) != StateHash::Compute(b.registry), "which entry a tween drives is state, at the same length of name");
    }
    {   // the id a tween answers to, and where it started from: set directly, since no call makes two worlds differ in only these (the tween is still and nobody steps it)
        World a, b, c;
        startStill(a, 10.0f);
        startStill(b, 10.0f);
        startStill(c, 10.0f);
        b.registry.get<TweenComponent>(b.entity).tweens[0].id = 9u;
        c.registry.get<TweenComponent>(c.entity).tweens[0].from[2] = 0.5f;
        CHECK_MSG(StateHash::Compute(a.registry) != StateHash::Compute(b.registry), "the id a script answers to is state");
        CHECK_MSG(StateHash::Compute(a.registry) != StateHash::Compute(c.registry), "where a tween started from is state, a channel the transform is not read from included");
    }
    {   // the id the NEXT tween will get: a tween that was started and stopped leaves the count where it was
        World a, b;
        // a: ids 1 and 2 started, 1 stopped: the one left is #2 and the next is #3.
        const uint32_t a1 = startStill(a, 10.0f);
        startStill(a, 10.0f);
        TweenSystem::Stop(a.registry, a.entity, a1);
        // b: ids 1, 2 and 3 started, 3 and then 1 stopped: the one left is #2 and the next is #4.
        const uint32_t b1 = startStill(b, 10.0f);
        startStill(b, 10.0f);
        const uint32_t b3 = startStill(b, 10.0f);
        TweenSystem::Stop(b.registry, b.entity, b3);
        TweenSystem::Stop(b.registry, b.entity, b1);
        const auto* ta = a.registry.try_get<TweenComponent>(a.entity);
        const auto* tb = b.registry.try_get<TweenComponent>(b.entity);
        CHECK_MSG(ta && tb && ta->tweens.size() == 1u && tb->tweens.size() == 1u && ta->tweens[0].id == 2u && tb->tweens[0].id == 2u, "(both worlds are left with the same single tween, #2)");
        CHECK_MSG(ta && tb && ta->nextId != tb->nextId, "(and a different count of the ids given out)");
        CHECK_MSG(StateHash::Compute(a.registry) != StateHash::Compute(b.registry), "the id a script will be handed next is state: the two runs have not agreed");
    }
}

void runTests() {
    testEveryCurveIsTheTranscriptionBitForBit();
    testTheEndsAreExactForEveryKindAndOutOfRangeInputsClamp();
    testLinearIsTheIdentityAndAKindPastTheTableReadsAsLinear();
    testClosedFormMidpointsAndTheKindNumbering();
    testTheCurvesCallNothingFromTheCRuntimeButSqrtAndFmod();
    testAOnceTweenLandsOnItsTargetToTheBitAndFinishesOnTheTickItArrives();
    testALoopWrapsAndNeverFinishesAndAPingPongTurnsBack();
    testALongStepClampsOrWrapsAndANonPositiveStepDoesNothing();
    testAnEasedTweenFollowsItsCurve();
    testStartWritesTheFirstValueAtOnceAndEveryTargetWritesItsComponent();
    testStartRefusesWhatItCannotRun();
    testAFinishedTweenIsSeenForOneTickAndThenGoesAndTakesItsComponentWithIt();
    testStopLeavesTheValueAndAnIdIsOnlyThatTween();
    testAnEntityThatLostItsTargetEndsItsTweenAndASwitchedOffOneDoesNotAdvance();
    testAnIdRestartsFromOneOnceTheEntityHasNoTweenAndAFinishedTweenWaitsForASwitchedOffEntity();
    testATweenIsInTheHashExactlyWhileItExists();
    testTheNameOfAStateValueAndAFinishedFlagAreStateToo();
    testEveryKindHasItsOwnNameAndNoTwoShareOne();
    testSampleLandsOnBothEndsToTheBitAndLeavesTheUnusedChannelsAtZero();
    testEachFieldOfATweenIsInTheHashOnItsOwn();
    testEveryTargetRunsToItsEndAStepAtATimeAndFinishesOnlyThere();
    testAStateEntryTheScriptRemovedIsMadeAgainAndTheTweenGoesOn();
    testTheEdgesOfTheStepAreWhatTheHeaderSays();
}

TEST_MAIN("test_tween", 562)
