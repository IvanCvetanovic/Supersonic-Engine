#pragma once

// The presentation random stream (S27): which of three footstep clips sounds, and how far its pitch is nudged.
//
// It is a STATELESS function of four numbers the caller owns - a cue's id, a counter (the tick or the frame the sound
// was asked for), the caller's own key (RandomService::EntitySalt of the entity that made it) and an ordinal (the caller's
// n-th sound in that tick) - plus the index of the draw. Nothing is stored: a replay that asks for the same sound in the
// same tick gets the same variant with no state to restore, a frame that asks twice gets two (the ordinal), and a stream
// of the SIMULATION (core/RandomService.hpp, whose streams are in the state hash) is never read or advanced, so adding a
// varied footstep to a game cannot move one number a tick computes.
//
// WHAT A VARIANT IS STABLE ACROSS is what the caller's counter is. The sprite-event route (AnimationFeedback::DispatchSprite) passes the TICK
// and counts its ordinal per (cue, key, tick) in a drain, so its variants are the same whatever number of ticks a frame batched. A skeletal
// event and an AudioSource's `Cue` pass the audio system's FRAME count, so their variants are the frame's (the frames of a machine are not
// another machine's) and are in no recording; the cue's own memory (Shuffle's position, NoRepeat's last clip, Cooldown's last time) is
// presentation and arrives in the order the frames drain it, on every route. None of it is read by a tick.
//
// Built on S8's mixing (RandomService::Mix64 and Hash) and nothing else: integer arithmetic for every pick (a weighted
// choice is a multiply-shift, never a float comparison), the 24-bit exact UnitFloat for a range, and never
// std::uniform_real_distribution, whose bits differ between the standard libraries. tools/cue_ref.py transcribes all of
// it into Python and writes the tables tests/test_feedback.cpp holds it to.

#include <cstdint>

namespace Supersonic::PresentationRandom {

// Which draw of a sound: each is independent of the others, so adding a range to a cue never moves the clip it picks.
inline constexpr uint32_t kDrawClip = 0;
inline constexpr uint32_t kDrawVolume = 1;
inline constexpr uint32_t kDrawPitch = 2;

// The key of one sound: Hash(Hash(Hash(cueId, counter), callerKey), ordinal). A chain, so that a change of any one of the four
// changes every draw, and a caller key of 0 is still distinct from a missing one.
uint64_t Key(uint64_t cueId, uint64_t counter, uint64_t callerKey, uint64_t ordinal);

// The drawIndex-th 64 random bits of a key.
uint64_t Draw(uint64_t key, uint32_t drawIndex);

// A value in [0, total) from the HIGH 32 bits of a draw: (high32 * total) >> 32. Integer, so identical everywhere; the bias is
// below 2^-32 * total, which for any weight table a person can write is under one part in 2^4. `total` of 0 reads as 0.
uint32_t Below(uint64_t bits, uint32_t total);

// lo + (hi - lo) * unit, evaluated in double and rounded to float once (the way DetMath does), where `unit` is
// RandomService::UnitFloat of the draw. lo when hi <= lo, so a degenerate range draws nothing but still has its draw index.
float Lerp(float lo, float hi, uint64_t bits);

} // namespace Supersonic::PresentationRandom
