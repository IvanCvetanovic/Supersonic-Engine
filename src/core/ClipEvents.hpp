#pragma once

// Authored events of a skeletal clip, and the arithmetic of crossing them (S18, step 3).
//
// A glTF clip carries no events, and its extras are not read by every exporter, so a clip's events come from a SIDECAR beside the
// model: the file's own path with `.events.json` appended (`hero.glb` -> `hero.glb.events.json`; not `hero.events.json`, so two
// models that differ only in their extension cannot share a file by accident). It is read where the rig is, by
// AnimationLibrary::Acquire and Reload, and its keys end in AnimationClip::events:
//
//     { "events": [ { "clip": "Walk", "time": 0.35, "name": "footstep" },
//                   { "clip": "Walk", "time": 0.85, "name": "footstep" } ] }
//
// An entry that names a clip the model does not have, a time that is not a finite number in [0, duration], or no name is DROPPED
// with a warning, and so is anything past kMaxEventsPerClip in one clip; the rest of the file is used. A sidecar that is not
// JSON, or has no "events" list, attaches nothing (and says so). The keys are sorted by time, equal times in file order.
//
// WHAT THE RUNTIME DOES WITH THEM. AnimationSystem::Advance moves a clip's clock by `deltaTime * speed` once a frame, on the
// FRAME clock, and `Crossed` below says which keys that move went across. Skeletal animation is presentation: it is not in the
// state hash, a replay does not record it and the headless host does not run it, so these events are for a footstep sound or a
// dust puff and never for a hit (docs: ARCHITECTURE.md, "Animation events").

#include <cstdint>
#include <string>
#include <vector>

#include "core/Skeleton.hpp"

namespace Supersonic {
namespace ClipEvents {

// The most keys one clip keeps.
constexpr size_t kMaxEventsPerClip = 256;

// The most laps of a LOOPING clip one advance reports. A frame that hitched by seconds on a clip a tenth of a second long went
// round dozens of times; the keys of the last kMaxLapsPerAdvance laps are fired and `truncated` says the rest were not.
constexpr int kMaxLapsPerAdvance = 4;

// `<modelPath>.events.json`.
std::string SidecarPath(const std::string& modelPath);

struct ApplyResult {
    bool parsed{false};                  // the text was JSON with an "events" list
    size_t attached{0};                  // keys now on a clip
    size_t dropped{0};                   // entries refused, for any reason
    std::vector<std::string> warnings;   // one sentence each, in file order
};

// Replaces every clip's `events` with the keys the text holds for it (a clip the text does not mention is emptied, so a reload
// that lost its sidecar loses its events). Pure: no file, no log.
ApplyResult Apply(const std::string& text, std::vector<AnimationClip>& clips);

// Reads SidecarPath(modelPath) when it exists and applies it, logging each warning and a one-line summary. A model with no
// sidecar has its clips emptied of events and logs nothing.
void Load(const std::string& modelPath, std::vector<AnimationClip>& clips);

struct CrossResult {
    bool reachedEnd{false};  // a NON-looping clip's clock moved onto the end it plays toward in this advance
    bool truncated{false};   // a looping advance went round more than kMaxLapsPerAdvance laps; the earlier laps' keys were not listed
};

// The keys the clock of a clip of `duration` crosses when it is moved by `delta` from `from`, the way AnimationSystem::Advance
// moves it (the sum `from + delta` in float, then wrapped for a loop or clamped to [0, duration] for a clip that plays once).
// `events` must be sorted by time. Indices into `events` are appended to `keys` in the order the clock passes them.
//
//   forward   a key at time t is crossed once for every p = lap * duration + t in (from, from + delta]   (the start excluded: it
//             was the end of the advance before; the end included)
//   backward  every p in [from + delta, from)                                                          (the mirror image)
//
// so however a stretch of time is cut into frames, a key is reported exactly once per pass over it, and a key at time 0 is
// reported when a loop WRAPS (never when a clip merely starts there). For a clip that plays once `from` is clamped into
// [0, duration] first, so a clock set past the end reports nothing. A non-finite `from`, `delta` or `duration`, a duration of
// zero or less, or a delta of zero reports nothing.
CrossResult Crossed(const std::vector<AnimationEventKey>& events, float duration, bool loop, float from, float delta,
                    std::vector<uint32_t>& keys);

// The same over an UNWRAPPED clock given by its two ends, in double (HP5): the keys crossed going from `from` to `to`, forwards when
// `to` is later and backwards when it is earlier, with the same intervals as above, a looping clip's laps counted from the clock's
// zero and a once-only clip's ends clamped to [0, duration]. Consecutive calls whose ends meet tile the clock exactly, so a key is
// reported once however the run is cut. Crossed is this with from and from + delta (in float).
CrossResult CrossedBetween(const std::vector<AnimationEventKey>& events, float duration, bool loop, double from, double to,
                           std::vector<uint32_t>& keys);

} // namespace ClipEvents
} // namespace Supersonic
