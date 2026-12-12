#pragma once

#include <cstdint>

namespace Supersonic {

// The names of the audio engine's volume groups (S10).
//
// A group is a slot in a table of sixteen linear gains kept by the mixer, and a voice belongs to exactly one.
// What a voice is heard at is its own volume times its group's gain times Master's: one control over all the
// music, one over every interface click, one over everything. The first six slots are named here; DefineGroup
// takes the other ten by name. Every gain starts at 1.0, so a game that never touches one hears exactly what it
// heard before groups existed.
namespace AudioGroups {
constexpr uint8_t Master  = 0;   // scales every voice, whatever its own group
constexpr uint8_t Music   = 1;
constexpr uint8_t Sfx     = 2;   // the default of a voice that names no group
constexpr uint8_t Ui      = 3;
constexpr uint8_t Voice   = 4;
constexpr uint8_t Ambient = 5;

constexpr uint8_t kSlots = 16;
constexpr uint8_t Invalid = 0xFF;   // what GroupByName and DefineGroup answer when there is no such slot
} // namespace AudioGroups

// What a voice is started with. The legacy Play(path, loop, volume, pitch) is this with the other fields at
// their defaults.
struct AudioPlayParams {
    bool loop{false};
    float volume{1.0f};   // [0, 1]; a NaN is silence
    float pitch{1.0f};    // a frequency ratio in [0.5, 2]; a NaN is the authored rate
    float pan{0.0f};      // [-1, 1], constant-power; a NaN is the centre
    uint8_t group{AudioGroups::Sfx};
};

} // namespace Supersonic
