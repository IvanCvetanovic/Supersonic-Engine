#pragma once

#include "core/PhysicsSettings.hpp"

#include <array>
#include <cstddef>
#include <string>

namespace Supersonic {

// One row per field of SolverSettings, in declaration order: the key the scene file writes it under, what the Inspector calls it, the unit, a
// sentence for its tooltip and the range the Inspector's drag holds it to. ONE table, so that the scene's writer and reader, the Inspector and the
// tests cannot disagree about which fields there are or what they are called (the hash, which must not depend on a table, folds the fields by name
// in StateHash.cpp, and test_determinism holds that each of the thirteen is in it).
//
// The table is data and a few pure functions over it, and has no window in it, so the Inspector's data path (which row is changed, what a reset
// does, what rate the tick and the step make between them) is held by suites that run without one.
struct SolverField {
    const char* key;      // in the scene's Physics object
    const char* label;    // the Inspector's row
    const char* unit;     // "metres", "seconds", ...: what the tooltip says the number is measured in
    const char* tip;      // a sentence, after the unit
    int SolverSettings::* integer;   // exactly one of these two is set
    float SolverSettings::* real;
    float dragSpeed;      // the Inspector's drag step per pixel
    float minValue;       // the Inspector's range; the solver's own is Sanitised()
    float maxValue;
    const char* format;   // printf format of a float row ("%.4f"); unused for a count
    bool advanced;        // behind the Advanced fold
};

inline constexpr std::array<SolverField, 13> kSolverFields = {{
    {"VelocityIterations", "Velocity Iterations", "passes", "How many times the velocity solve revisits every contact. More settles a stack further and costs that many passes.",
     &SolverSettings::velocityIterations, nullptr, 0.1f, 1.0f, 64.0f, "%d", false},
    {"JointIterations", "Joint Iterations", "passes", "How many times the joint position pass sweeps every joint. A chain needs more than a single hinge.",
     &SolverSettings::jointIterations, nullptr, 0.1f, 1.0f, 64.0f, "%d", false},
    {"Slop", "Slop", "metres", "How far two bodies may overlap before anything is pushed apart. A resting body sits about this deep.",
     nullptr, &SolverSettings::slop, 0.0005f, 0.0f, 10.0f, "%.4f", false},
    {"Correction", "Correction", "fraction", "The share of the overlap beyond the slop that one step removes.",
     nullptr, &SolverSettings::correction, 0.005f, 0.0f, 1.0f, "%.3f", false},
    {"RestVelocity", "Rest Velocity", "metres per second", "Slower than this (or than twice what gravity adds in a step) a bounce is killed.",
     nullptr, &SolverSettings::restVelocity, 0.005f, 0.0f, 100.0f, "%.3f", false},
    {"BounceBurial", "Bounce Burial", "metres", "How far a bouncing body may go into what it meets in the step that carries it there; a bounce is at the touch, not before.",
     nullptr, &SolverSettings::bounceBurial, 0.005f, 0.0f, 100.0f, "%.3f", true},
    {"SleepLinearVelocity", "Sleep Speed", "metres per second", "A body moving slower than this and turning slower than the angular threshold is still.",
     nullptr, &SolverSettings::sleepLinearVelocity, 0.001f, 0.0f, 10.0f, "%.3f", false},
    {"SleepAngularVelocity", "Sleep Spin", "radians per second", "A body turning slower than this and moving slower than the linear threshold is still.",
     nullptr, &SolverSettings::sleepAngularVelocity, 0.001f, 0.0f, 10.0f, "%.3f", false},
    {"SleepTime", "Sleep Time", "seconds", "How long a body must be still before it stops being simulated.",
     nullptr, &SolverSettings::sleepTime, 0.01f, 0.0f, 60.0f, "%.2f", false},
    {"SleepWakeDistance", "Wake Distance", "metres", "How far a sleeping body may be moved by something else before it wakes.",
     nullptr, &SolverSettings::sleepWakeDistance, 0.00001f, 0.0f, 1.0f, "%.5f", true},
    {"DefaultFriction", "Default Friction", "unitless", "The grip of a collider with no rigid body and no material. The pair's grip is the geometric mean of the two sides.",
     nullptr, &SolverSettings::defaultFriction, 0.01f, 0.0f, 4.0f, "%.2f", false},
    {"DefaultRestitution", "Default Restitution", "unitless", "The bounce of a collider with no rigid body and no material. The pair's bounce is the larger of the two sides.",
     nullptr, &SolverSettings::defaultRestitution, 0.01f, 0.0f, 1.0f, "%.2f", false},
    {"StepHz", "Step Rate", "hertz", "The rate of the solver inside a game tick. The tick is shared out in whole steps, so a rate that does not divide it is rounded.",
     nullptr, &SolverSettings::stepHz, 1.0f, 15.0f, 480.0f, "%.1f", true},
}};

// One row per field and no more: every field of SolverSettings is a four-byte count or float with no padding (PhysicsSettings.hpp holds that), so the table covers the block
// exactly when its rows are as many as the block has four-byte fields. A field added to SolverSettings without a row fails the build here, and a row without a field cannot
// be written (a member pointer names one).
static_assert(kSolverFields.size() * sizeof(float) == sizeof(SolverSettings), "kSolverFields has one row per field of SolverSettings: a field was added or removed without its row");

// The value of a row as a float, whichever kind it is (a count is exact in a float up to 2^24).
float SolverFieldValue(const SolverField& field, const SolverSettings& settings);

// Whether one row of `settings` is what the row's default is, AS STORED: the Inspector marks the rows that are not. Stored, and not as the solver uses it (Sanitised()): the
// Inspector edits the stored block in place, so a NaN that game code assigned shows as a changed row with a lit Reset, and the Reset puts the default there; marking from the
// sanitised copy would show a clean group over a block that still holds a NaN. (What is saved and hashed is the sanitised block, which is the default's for such a value.)
bool SolverFieldIsDefault(const SolverField& field, const SolverSettings& settings);

// Puts one row back to its default and touches nothing else.
void ResetSolverField(const SolverField& field, SolverSettings& settings);

// How many rows differ from the defaults, and how many of the Advanced ones do (the fold says so when it is shut).
size_t SolverFieldsChanged(const SolverSettings& settings, bool advancedOnly = false);

// The two rates the Inspector shows side by side, read-only: the game's own (the scene's Simulation.TickRate, which is not edited here) and the
// solver's that results, which is not the requested one when it does not divide the tick.
struct SolverRate {
    float tickHz;      // the game tick's rate
    int steps;         // solver steps in one tick
    float stepHz;      // the rate those make: 1 / (tick / steps)
};

SolverRate EffectiveSolverRate(const SolverSettings& settings, float gameTick);

// The Inspector's read-only line under the solver group, as text so that it can be held without a window: the game's tick, the solver's steps in it
// and the rate they make, and what was asked for when the asking is not what runs (the count is rounded: 90 Hz under a 60 Hz tick is two steps of
// 120 Hz, and 30 Hz under it is the tick's one).
std::string FormatSolverRate(const SolverSettings& settings, float gameTick);

// The group's title: how many rows are not their defaults, so a closed group still says that something in it was changed.
std::string SolverGroupTitle(const SolverSettings& settings);

} // namespace Supersonic
