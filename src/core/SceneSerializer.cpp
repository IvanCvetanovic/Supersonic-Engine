#include "core/SceneSerializer.hpp"
#include "core/AssetIO.hpp"
#include "core/AnimationEvents.hpp"
#include "core/AssetVersion.hpp"
#include "core/AudioLedger.hpp"
#include "core/AtomicFile.hpp"
#include "core/FiniteNumbers.hpp"
#include "core/JsonInts.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityListCodec.hpp"
#include "core/EventQueue.hpp"
#include "core/Json.hpp"
#include "core/Log.hpp"
#include "core/AssetDatabase.hpp"
#include "core/ComponentCodec.hpp"
#include "core/AssetDatabase.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/GlobalState.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/RagdollSystem.hpp"
#include "core/SolverSettingsFields.hpp"
#include "core/RandomService.hpp"
#include "core/SimulationClock.hpp"
#include "core/Decals.hpp"
#include "core/TimeControl.hpp"
#include "core/RenderSettings.hpp"
#include "core/RuntimeState.hpp"
#include "core/SceneMembership.hpp"
#include "core/VisionSystem.hpp"
#include "core/SceneSwitch.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Supersonic {

namespace {

// The numbers of the Rendering block that the log has said were written as their defaults, in the registry's context: the editor writes an undo snapshot every
// eighth idle frame, and a line for every write is noise. A field written finite again is forgotten, so the next bad one is said. Not state (it is a log's
// memory): nothing hashes it, nothing saves it, and a Stop does not put it back.
struct SaidReplaced {
    std::unordered_set<std::string> fields;
};

// Writes `none` in place of `value` when `replace` says so: said in the log once for the field, and reported to a watcher on every write like any value
// written as another one, so a checkpoint is still refused over it.
float replacedNumber(entt::registry& registry, float value, float none, bool replace, const char* field) {
    SaidReplaced* said = registry.ctx().find<SaidReplaced>();
    if (!replace) {
        if (said != nullptr && std::isfinite(value)) said->fields.erase(field);
        return value;
    }
    if (said == nullptr) said = &registry.ctx().emplace<SaidReplaced>();
    if (said->fields.insert(field).second) {
        SUPERSONIC_LOG_WARN("SceneSerializer") << field << " was " << (std::isnan(value) ? "nan" : "infinite") << "; saved as its default, " << none
                                               << ", which is what it draws";
    }
    NoteSubstitution(field);
    return none;
}

// A finishing or grade number that is not finite asks for nothing (renderer/BloomPass), and is written as what it asks for. FiniteNumbers would write it as the
// largest float, which is finite: read back, it would draw at full strength.
float finishingNumber(entt::registry& registry, float value, float none, const char* field) {
    return replacedNumber(registry, value, none, !std::isfinite(value), field);
}

// The exposure or a bloom number that is a NaN draws the default (renderer/BloomPass), and is written as it: FiniteNumbers would write 0, and an exposure
// of 0 is black. An infinity is left to FiniteNumbers, whose largest float draws the same bound.
float postNumber(entt::registry& registry, float value, float none, const char* field) {
    return replacedNumber(registry, value, none, std::isnan(value), field);
}

// The solver's tuning numbers (PhysicsSettings::solver) as keys of the scene's Physics object, written ONLY for a value of the sanitised block that is
// not its default (so for a block that is all defaults, nothing is written): a scene that never touched them is written byte for byte as
// it always was, and one that set one carries that one. At max_digits10, for these keys alone: the stream's precision is raised on entry and put back on the way
// out, EVEN when nothing is written (it is touched and restored, so what the stream writes after this function is what it wrote before, which is what keeps
// every scene's text, the Gravity keys' six digits included, as it was). A saved file has to reproduce the simulation its author tuned, and a
// value like 0.0123456789 does not survive the six digits the stream writes by default (the Gravity keys keep their six: changing them would change
// the text of every scene). The values are the SANITISED ones, which is what the solver used and what the state hash folds.
void writeSolverSettings(std::ostream& file, const SolverSettings& solver) {
    const SolverSettings used = solver.Sanitised();
    const SolverSettings defaults;
    const std::streamsize precision = file.precision(std::numeric_limits<float>::max_digits10);
    for (const SolverField& field : kSolverFields) {
        if (SolverFieldValue(field, used) == SolverFieldValue(field, defaults)) continue;
        file << ", \"" << field.key << "\": ";
        if (field.integer != nullptr) {
            file << used.*field.integer;
        } else {
            file << used.*field.real;
        }
    }
    file.precision(precision);
}

// The collision layers' names (PhysicsSettings::layerNames) as `"LayerNames": [...]` in the scene's Physics object, written ONLY when any name is not empty, so a scene
// that names nothing is written byte for byte as it always was. The array runs up to the last named layer and at most 32 (the layers there are), each name through
// Json::Escape: a name with a quote or a backslash in it survives a save. A name is a label (the solver and the state hash do not read it), so what is written is what
// is held, less the empty names after the last one.
void writeLayerNames(std::ostream& file, const std::vector<std::string>& names) {
    size_t used = std::min<size_t>(names.size(), 32);
    while (used > 0 && names[used - 1].empty()) --used;
    if (used == 0) return;
    file << ", \"LayerNames\": [";
    for (size_t bit = 0; bit < used; ++bit) {
        if (bit > 0) file << ", ";
        file << '"' << Json::Escape(names[bit]) << '"';
    }
    file << "]";
}

// The layer names of a Physics object. An absent key is no names, and so is a value that is not an array; an element that is not a string is a layer with no name; an array
// longer than 32 is read as its first 32 (there are no more layers); the empty names after the last named layer are dropped, as the writer drops them. A hand-edited file is
// a place to put anything.
std::vector<std::string> readLayerNames(const Json::Value& node) {
    std::vector<std::string> names;
    const Json::Value& value = node["LayerNames"];
    if (!value.IsArray()) return names;
    for (const auto& element : value.AsArray()) {
        if (names.size() >= 32) break;
        names.push_back(element.IsString() ? element.AsString("") : std::string());
    }
    while (!names.empty() && names.back().empty()) names.pop_back();
    return names;
}

// The solver keys of a Physics object, each read with its default as the fallback (an absent key, a key that is not a number) and then
// sanitised: counts held to 1..64, lengths and times to zero or more, a value that is not a finite number its default. A hand-edited file is a place
// people put 0 and 1e999. ONE warning per load when sanitising changed anything, naming the keys (Q4 of the card: a file's out-of-range value
// is said once; a value set from code is clamped without a word).
SolverSettings readSolverSettings(const Json::Value& node) {
    const SolverSettings defaults;
    SolverSettings raw;
    for (const SolverField& field : kSolverFields) {
        const Json::Value& value = node[field.key];
        if (field.integer != nullptr) {
            raw.*field.integer = asI32(value.AsNumber(static_cast<double>(defaults.*field.integer)));
        } else {
            raw.*field.real = value.AsFloat(defaults.*field.real);
        }
    }
    const SolverSettings safe = raw.Sanitised();
    std::string changed;
    size_t count = 0;
    for (const SolverField& field : kSolverFields) {
        // A float that is not equal to itself is NaN: not a number, and changed. (-0 equals +0 and reads as unchanged: it is the same setting.)
        const float was = SolverFieldValue(field, raw);
        if (was == SolverFieldValue(field, safe)) continue;
        if (!changed.empty()) changed += ", ";
        changed += field.key;
        ++count;
    }
    if (count > 0) {
        SUPERSONIC_LOG_WARN("SceneSerializer") << count << " solver setting(s) in the scene's Physics block were out of range and were clamped or "
                                                  "set to their defaults: " << changed << ".";
    }
    return safe;
}

// The per-entity component format lives in ComponentCodec, so scenes and
// prefabs cannot describe the same entity differently.
// One writer, used by both the on-disk save and the in-memory Play snapshot, so
// the two formats cannot drift apart.
size_t writeScene(entt::registry& registry, std::ostream& file, bool withGlobals = false) {
    // Nothing that reaches this stream can be a NaN or an infinity, which Json::Parse
    // refuses: one of either anywhere made the whole scene unreadable. See
    // FiniteNumbersOnly. Held for the whole write, so every entity's components go
    // through it and ComponentCodec::Write finds it already there.
    FiniteNumbersOnly finiteOnly(file);

    // Collect first: the entity count must match what is actually written.
    // storage<entt::entity>().size() includes released entities under EnTT's
    // swap_only policy, which produced a trailing comma and invalid JSON.
    std::vector<entt::entity> entities;
    for (auto entity : registry.view<entt::entity>()) {
        entities.push_back(entity);
    }
    // EnTT walks its packed array back to front, so the view yields entities in
    // reverse creation order. Reversing here makes the round trip stable: a
    // scene written, loaded and written again produces byte-identical text.
    //
    // Without this, applyScene's create-in-file-order rebuild flipped the order
    // every load, so the hierarchy panel reversed itself on every undo - and,
    // worse, EditHistory's "has the scene changed?" text comparison saw a
    // difference where there was none, which spuriously recorded a step after
    // every undo and left redo permanently dead.
    std::reverse(entities.begin(), entities.end());

    file << "{\n  \"Version\": " << AssetVersion::kScene
         << ",\n  \"Scene\": \"MainScene\",\n";

    // The next entity id to be handed out, so a load puts the counter back where it was and
    // the ids of a saved scene are not handed out again once it is loaded. Only when the
    // registry is in use and has handed one out: a registry that has none to account for
    // writes the bytes it always did (apart from the version number).
    //
    // An integer, never a float: the stream's precision is for floats, and the last value
    // this can hold - 2^53 - is exact only as an integer.
    if (EntityIds::InUse(registry) && EntityIds::NextToAllocate(registry) > 1) {
        file << "  \"NextEntityId\": " << EntityIds::NextToAllocate(registry) << ",\n";
    }

    // World-level physics, before the entities. It is scene state that no
    // entity owns, so it cannot go through ComponentCodec, and a scene that
    // did not write it reads back as the defaults.
    {
        static const PhysicsSettings kDefaults;
        const PhysicsSettings* stored = registry.ctx().find<PhysicsSettings>();
        const PhysicsSettings& physics = stored ? *stored : kDefaults;
        file << "  \"Physics\": { \"Gravity\": ["
             << physics.gravity.x << ", " << physics.gravity.y << ", "
             << physics.gravity.z << "], \"GroundPlane\": "
             << (physics.hasGroundPlane ? "true" : "false")
             << ", \"GroundPlaneY\": " << physics.groundPlaneY;
        // The opt-in switches, and only when ON. A scene that does not use them
        // is written byte for byte as it always was, so a game's baselines and a
        // committed scene file do not move; a reader treats an absent key as off.
        if (physics.stableContactOrder) file << ", \"StableContactOrder\": true";
        if (physics.sortedContactExits) file << ", \"SortedContactExits\": true";
        if (physics.canonicalOrder) file << ", \"CanonicalOrder\": true";
        if (physics.canonicalScriptOrder) file << ", \"CanonicalScriptOrder\": true";
        if (physics.groundPlaneUsesShapes) file << ", \"GroundPlaneUsesShapes\": true";
        if (physics.interpolateDynamicBodies) file << ", \"InterpolateDynamicBodies\": true";
        writeSolverSettings(file, physics.solver);
        writeLayerNames(file, physics.layerNames);
        file << " },\n";
    }

    // How often the world thinks, in hertz. One scene, one answer - so it is a
    // setting rather than a component, for the same reason gravity is.
    //
    // Written as a RATE and stored as a step, because a rate is the number a
    // person has an opinion about: HUSK simulates at 20, and nobody has ever
    // wanted to type 0.05.
    {
        const SimulationClock* clock = registry.ctx().find<SimulationClock>();
        const float step = (clock && clock->fixedDelta > 0.0f) ? clock->fixedDelta
                                                               : (1.0f / 60.0f);
        file << "  \"Simulation\": { \"TickRate\": " << (1.0f / step) << " },\n";
    }

    // The surroundings, for the same reason: there is one sky, so making it a
    // component would mean deciding what two of them meant.
    //
    // The HDRI is an asset reference like any other, so it carries its identity
    // beside its path - a renamed environment would otherwise fall silently
    // back to the analytic hemisphere, which looks like somebody turned the
    // lighting off.
    {
        static const EnvironmentSettings kEnvironmentDefaults;
        const EnvironmentSettings* storedEnvironment =
            registry.ctx().find<EnvironmentSettings>();
        const EnvironmentSettings& environment =
            storedEnvironment ? *storedEnvironment : kEnvironmentDefaults;

        file << "  \"Environment\": { \"Hdri\": \"" << Json::Escape(environment.hdriPath)
             << "\"";
        const std::string guid = AssetDatabase::Instance().GuidForPath(environment.hdriPath);
        if (!guid.empty()) file << ", \"HdriGuid\": \"" << guid << "\"";
        file << ", \"Intensity\": " << environment.intensity << " },\n";
    }

    // Scene-level rendering, for the same reason as the physics block: it
    // belongs to the scene and no entity owns it.
    {
        static const RenderSettings kRenderDefaults;
        const RenderSettings* storedRender = registry.ctx().find<RenderSettings>();
        const RenderSettings& rendering = storedRender ? *storedRender : kRenderDefaults;
        // One statement each, so that the warnings come in the order the file lists the fields (arguments of one << chain have no order).
        const float threshold = postNumber(registry, rendering.bloomThreshold, kRenderDefaults.bloomThreshold, "Rendering.BloomThreshold");
        const float knee = postNumber(registry, rendering.bloomSoftKnee, kRenderDefaults.bloomSoftKnee, "Rendering.BloomSoftKnee");
        const float intensity = postNumber(registry, rendering.bloomIntensity, kRenderDefaults.bloomIntensity, "Rendering.BloomIntensity");
        const float exposure = postNumber(registry, rendering.exposure, kRenderDefaults.exposure, "Rendering.Exposure");
        file << "  \"Rendering\": { \"BloomThreshold\": "
             << threshold
             << ", \"BloomSoftKnee\": " << knee
             << ", \"BloomIntensity\": " << intensity
             << ", \"Exposure\": " << exposure
             << ", \"FogDensity\": " << rendering.fogDensity
             << ", \"FogColor\": [" << rendering.fogColor[0] << ", "
             << rendering.fogColor[1] << ", " << rendering.fogColor[2]
             << "]"
             // As a WORD rather than a number. A scene file is meant to be
             // read and hand-edited, and "Background": 1 tells a reader
             // nothing about which one that is - and silently means something
             // else the day a third mode is added in the middle.
             << ", \"Background\": \""
             << (rendering.background == RenderSettings::Background::Color ? "Color" : "Sky")
             << "\", \"BackgroundColor\": [" << rendering.backgroundColor[0] << ", "
             << rendering.backgroundColor[1] << ", " << rendering.backgroundColor[2]
             << "]";

        // Words again, and written ONLY WHEN NOT THE DEFAULT, unlike every key
        // above. A scene that has never heard of these saves to the same bytes
        // it always did, so adding them rewrites no file that does not use
        // them - and a file that does is the one that says so.
        if (rendering.encoding == RenderSettings::SceneEncoding::LinearNoToneMap) {
            file << ", \"Encoding\": \"LinearNoToneMap\"";
        } else if (rendering.encoding == RenderSettings::SceneEncoding::DisplayEncoded) {
            file << ", \"Encoding\": \"DisplayEncoded\"";
        }
        if (rendering.quantize == RenderSettings::OutputQuantize::Rgb565) {
            file << ", \"Quantize\": \"Rgb565\"";
        }
        // The sun's shadow reach, for the same reason written only when a scene chose it.
        if (rendering.shadowDistance != kRenderDefaults.shadowDistance) {
            file << ", \"ShadowDistance\": " << rendering.shadowDistance;
        }
        if (rendering.shadowSplitLambda != kRenderDefaults.shadowSplitLambda) {
            file << ", \"ShadowSplitLambda\": " << rendering.shadowSplitLambda;
        }
        // The mist layer (HK7): both keys or neither, only with a falloff above zero, which is when a base means anything.
        if (rendering.fogHeightFalloff > 0.0f) {
            file << ", \"FogBaseHeight\": " << rendering.fogBaseHeight
                 << ", \"FogHeightFalloff\": " << rendering.fogHeightFalloff;
        }
        // The finishing (card S21 B1), each key only when a scene chose it, the two words as words.
        if (rendering.toneMap != kRenderDefaults.toneMap) {
            file << ", \"ToneMap\": \""
                 << (rendering.toneMap == RenderSettings::ToneMap::Aces              ? "Aces"
                     : rendering.toneMap == RenderSettings::ToneMap::KhronosNeutral ? "KhronosNeutral"
                                                                                    : "AgX")
                 << "\"";
        }
        if (rendering.transfer == RenderSettings::OutputTransfer::Srgb) {
            file << ", \"Transfer\": \"Srgb\"";
        }
        const float vignette = finishingNumber(registry, rendering.vignette, kRenderDefaults.vignette, "Rendering.Vignette");
        if (vignette != kRenderDefaults.vignette) {
            file << ", \"Vignette\": " << vignette;
        }
        const float softness = finishingNumber(registry, rendering.vignetteSoftness, kRenderDefaults.vignetteSoftness, "Rendering.VignetteSoftness");
        if (softness != kRenderDefaults.vignetteSoftness) {
            file << ", \"VignetteSoftness\": " << softness;
        }
        const float grain = finishingNumber(registry, rendering.grain, kRenderDefaults.grain, "Rendering.Grain");
        if (grain != kRenderDefaults.grain) {
            file << ", \"Grain\": " << grain;
        }
        const float aberration = finishingNumber(registry, rendering.chromaticAberration, kRenderDefaults.chromaticAberration, "Rendering.ChromaticAberration");
        if (aberration != kRenderDefaults.chromaticAberration) {
            file << ", \"ChromaticAberration\": " << aberration;
        }
        if (rendering.dither) {
            file << ", \"Dither\": true";
        }
        if (rendering.fxaa) {
            file << ", \"Fxaa\": true";
        }
        // The grade (HK6 stage A), all ten numbers or none: an identity grade is not written. A number that is not finite is the identity's, as it is
        // drawn (BloomPass::GradeValue).
        RenderSettings::Grade grade = rendering.grade;
        static constexpr const char* kLift[3]{"Rendering.Grade.Lift[0]", "Rendering.Grade.Lift[1]", "Rendering.Grade.Lift[2]"};
        static constexpr const char* kGamma[3]{"Rendering.Grade.Gamma[0]", "Rendering.Grade.Gamma[1]", "Rendering.Grade.Gamma[2]"};
        static constexpr const char* kGain[3]{"Rendering.Grade.Gain[0]", "Rendering.Grade.Gain[1]", "Rendering.Grade.Gain[2]"};
        for (std::size_t i = 0; i < 3; ++i) {
            grade.lift[i] = finishingNumber(registry, grade.lift[i], 0.0f, kLift[i]);
            grade.gamma[i] = finishingNumber(registry, grade.gamma[i], 1.0f, kGamma[i]);
            grade.gain[i] = finishingNumber(registry, grade.gain[i], 1.0f, kGain[i]);
        }
        grade.saturation = finishingNumber(registry, grade.saturation, 1.0f, "Rendering.Grade.Saturation");
        if (!(grade == kRenderDefaults.grade)) {
            const auto three = [&file](const char* key, const std::array<float, 3>& value) {
                file << "\"" << key << "\": [" << value[0] << ", " << value[1] << ", " << value[2] << "], ";
            };
            file << ", \"Grade\": { ";
            three("Lift", grade.lift);
            three("Gamma", grade.gamma);
            three("Gain", grade.gain);
            file << "\"Saturation\": " << grade.saturation << " }";
        }
        file << " },\n";
    }

    // The globals (core/GlobalState.hpp), in a SNAPSHOT only and only while there are any: a scene file is a level and the score is not part of one, and a registry
    // with none writes the bytes it always did. Sorted by name (the store is), so the same store is the same text and EditHistory's comparison of texts sees no change
    // where there is none. The stream's precision is the snapshot's (nine digits), so a number reads back as the same float.
    if (withGlobals) {
        if (const GlobalState* globals = GlobalState::Find(static_cast<const entt::registry&>(registry)); globals != nullptr && !globals->Empty()) {
            file << "  \"Globals\": {";
            bool firstKind = true;
            if (globals->FloatCount() > 0) {
                file << " \"Floats\": {";
                bool first = true;
                for (const auto& [name, value] : globals->Floats()) {
                    file << (first ? " " : ", ") << '"' << Json::Escape(name) << "\": " << value;
                    first = false;
                }
                file << " }";
                firstKind = false;
            }
            if (globals->StringCount() > 0) {
                file << (firstKind ? " " : ", ") << "\"Strings\": {";
                bool first = true;
                for (const auto& [name, value] : globals->Strings()) {
                    file << (first ? " " : ", ") << '"' << Json::Escape(name) << "\": \"" << Json::Escape(value) << '"';
                    first = false;
                }
                file << " }";
            }
            file << " },\n";
        }
    }

    file << "  \"Entities\": [\n";

    // The ids written so far: membership only, never walked, so its order cannot reach the file.
    std::unordered_set<uint64_t> writtenIds;
    size_t idsLeftOut = 0;

    // The links between entities - Parent and JointConnectedBody, written as indices into this array and for exactly
    // the reasons a handle must not be persisted - are EntityListCodec's, the one place a scene, a prefab tree and the
    // editor's duplicate map an entity to an index. What is the scene's own is the entity's stable id, which goes ahead
    // of them. Only for an entity that has one, so an entity the engine never numbered (any entity in a registry that
    // is not in use) is written as it always was.
    //
    // Only an id the loader will take. IdComponent is a public struct, so an entity can hold
    // a value that is past 2^53 - 1 or that another entity in this very file holds, and the
    // loader refuses a file with either, whole: one bad entity would make every snapshot of
    // the scene (an undo step, Stop) something nobody can load. Such an id is left out and
    // the entity is numbered afresh by the load, as an entity with no Id is. The first
    // holder, in the order written, keeps a repeated value, which is the order AssignAll
    // and Attach decide it in as well.
    EntityListCodec::WriteArray(registry, entities, file, "    ", nullptr,
                                [&](entt::entity entity, std::ostream& out, const std::string& members) {
        if (const auto* id = registry.try_get<IdComponent>(entity); id != nullptr && id->value != 0) {
            if (id->value <= EntityIds::kMax && writtenIds.insert(id->value).second) {
                out << members << "\"Id\": " << id->value << ",\n";
            } else {
                ++idsLeftOut;
            }
        }
    });

    file << "  ]\n}\n";

    // Said once per write, however many were left out, and after the text so that nothing
    // about the stream depends on it. EditHistory numbers every entity before it snapshots, so
    // the editor never reaches this: it is what a registry written outside it sees.
    if (idsLeftOut > 0) {
        SUPERSONIC_LOG_WARN("EntityIds")
            << idsLeftOut << (idsLeftOut == 1 ? " entity carries" : " entities carry")
            << " an IdComponent that is past the last id or that another entity in the scene already has; "
            << (idsLeftOut == 1 ? "it was" : "they were")
            << " written without an Id, and the load gives a fresh one (EntityIds::AssignAll does the same in the registry)."
            << std::endl;
    }
    return entities.size();
}

// Structural check run BEFORE the registry is touched.
//
// applyScene has to clear before it can populate, so anything that would make
// population fail must be caught while the live scene is still intact. This is
// the same principle that made Deserialize non-destructive on a parse failure,
// extended to a document that parses but is not a usable scene.
bool validateScene(const Json::Value& root, const Json::Array& entities, std::string& error) {
    // The counter first, because it is the header's and the cheapest to refuse. Absent is
    // fine - every scene written before ids existed - and anything else must be an integer
    // from 1 to 2^53 inclusive, which is what a file holding the last id writes.
    if (root.Has("NextEntityId")) {
        const Json::Value& next = root["NextEntityId"];
        if (!next.IsNumber() || asNextId(next.AsNumber(0.0)) == 0) {
            error = "NextEntityId is not an integer from 1 to 9007199254740992";
            return false;
        }
    }

    // Membership only: an id seen twice refuses the load, and the set is never walked.
    std::unordered_set<uint64_t> seenIds;

    // The links are EntityListCodec's to check (an index that names an element of the array); the scene's own
    // check, on each element before its links, is the stable id.
    return EntityListCodec::Validate(
        entities, error,
        [&seenIds](const Json::Value& node, size_t index, std::string& message) {
            if (!node.Has("Id")) return true;
            // A stable id is a whole number a JSON double holds exactly. Zero is "none",
            // a fraction or a negative is not an id, and 2^53 and beyond is where doubles
            // stop being able to tell neighbouring integers apart - which would let two
            // different ids read as one.
            const Json::Value& id = node["Id"];
            const uint64_t value = id.IsNumber() ? asId(id.AsNumber(0.0)) : 0;
            if (value == 0) {
                message = "entity " + std::to_string(index) +
                          " has an Id that is not an integer from 1 to 9007199254740991";
                return false;
            }
            if (!seenIds.insert(value).second) {
                message = "entity " + std::to_string(index) + " repeats the Id " +
                          std::to_string(value) + ", which another entity already has";
                return false;
            }
            return true;
        });
}

// The world-level half, applied AFTER applyScene, because applyScene clears the
// registry first.
//
// Always assigned, never merely read: registry.clear() leaves the context
// untouched, so a scene loaded over another one would otherwise silently inherit
// the previous scene's gravity and keep its ground plane.
void applyEnvironmentSettings(entt::registry& registry, const Json::Value& root) {
    EnvironmentSettings environment;
    if (root.Has("Environment")) {
        const auto& node = root["Environment"];
        const std::string path = node["Hdri"].AsString("");
        const std::string guid = node["HdriGuid"].AsString("");
        environment.hdriPath =
            (path.empty() && guid.empty()) ? path : AssetDatabase::Instance().Resolve(guid, path);
        environment.intensity = node["Intensity"].AsFloat(1.0f);
    }
    // Absent from every scene written before this existed, which reads as the
    // analytic hemisphere - exactly what those scenes had.
    registry.ctx().insert_or_assign<EnvironmentSettings>(std::move(environment));
}

void applyPhysicsSettings(entt::registry& registry, const Json::Value& root) {
    PhysicsSettings physics;

    // Absent from every scene written before the tick could be authored, and
    // the fallback is 60 - which is what those scenes ran at, because it was
    // the only rate there was.
    //
    // OUTSIDE the Has() check, which it used to be inside, against the rule
    // stated at the top of this file: a scene with no Simulation block silently
    // kept the previous scene's rate, so loading a 20 Hz level and then a 60 Hz
    // one that predates the block ran the second at 20.
    {
        const float rate = root.Has("Simulation")
                               ? root["Simulation"]["TickRate"].AsFloat(60.0f)
                               : 60.0f;
        // Clamped rather than trusted. A rate of zero would divide by zero on
        // the way to a step, and a hand-edited scene is a place people put
        // zero. The ceiling is high enough for anything real and low enough
        // that a typo cannot ask for a million ticks a frame.
        const float clamped = std::clamp(rate, 1.0f, 480.0f);

        // THE WHOLE CLOCK, not just the rate. A fresh SimulationClock is
        // assigned over whatever was there, so the tick counter, the dropped
        // time and the overstep fraction all start from zero.
        //
        // They did not. registry.clear() leaves the context alone and nothing
        // else ever wrote them, so the tick counter was a count of every step
        // the PROCESS had run - it carried across a scene load, across Stop and
        // Play, across loading a different level entirely.
        //
        // That is not merely untidy, and the reason is worth stating because
        // nothing about it is visible from the field: SecondsF() narrows
        // tick * fixedDelta to a float, and a script's elapsed time is derived
        // from it. The narrowing happens BEFORE the subtraction, so the value a
        // script integrates sits on a lattice whose spacing grows with the tick
        // count. The same logical tick of the same scene therefore produced a
        // different number depending on what the process had done beforehand -
        // and a script driving std::sin off it moved to a different place.
        SimulationClock clock;
        clock.fixedDelta = 1.0f / clamped;
        // ...EXCEPT the run's own tick (card S19). `tick` is the scene's and starts again, as above; `runTick` counts the ticks of the RUN, which a
        // recording is indexed by (the recorded tick, the checkpoint cadence, the end of a replay), and a load - of any kind: a file, a New scene, an
        // undo, a redo, Stop - does not start a run over. Carried from the clock this one replaces, 0 where there was none; in no hash and in no file.
        if (const SimulationClock* previous = registry.ctx().find<const SimulationClock>()) clock.runTick = previous->runTick;
        registry.ctx().insert_or_assign<SimulationClock>(std::move(clock));

        // THE GAME'S PACING DIAL goes back to real time with it (core/TimeControl.hpp): a scale of 0.1, a
        // pause, a hold or a hit-stop asked for in the scene that was left is not a request about the one that
        // is opening, and a level that began paused or in slow motion because the last one ended that way
        // would be a surprise nobody authored. A game whose "game speed" is a setting applies it again after a
        // load. Only a dial that exists is reset - a load does not make one - and its unscaledSeconds, the
        // process's, stay.
        if (auto* dial = registry.ctx().find<TimeControl>()) dial->ResetRequests();

        // THE RANDOM STREAMS start again, like the clock: every stream is dropped and is created afresh from
        // the root seed on its next draw, and the root seed and the claim stay (a level change is not a new
        // run). Play snapshots the scene text and Stop restores it through this same load, so Stop then Play
        // draws the numbers the first Play drew, and a replay's second launch starts as the first did. Only a
        // service that exists is reset: a load does not make one, and a registry that never drew has nothing
        // to forget (and so nothing in its hash, core/RandomService.hpp).
        if (auto* random = registry.ctx().find<RandomService>()) random->ResetStreams();

        // THE AUDIO LEDGER (S11, core/AudioLedger.hpp) starts again with the world: the handle counter is back at 1, its entries are
        // gone and the engine's voices they made are stopped by the next AudioSystem::Update, so a handle from the scene that was
        // left cannot name a sound of the one that is opening, and Stop, Play and a replay's second launch count from 1 as the first
        // did. Only a ledger that exists is reset: a load does not make one, and a game that never played through it has nothing to
        // forget (and nothing in its hash).
        AudioLedger::Reset(registry);

        // THE ANIMATION EVENT LISTS (S18, core/AnimationEvents.hpp) name entities of the world that was left, and a handle there can
        // be recycled here: both are emptied with the world, and the next tick's sprites step and the next frame's animation advance
        // fill them again. Only a context that exists is touched (a load makes none), and the cumulative `dropped` count stays.
        if (auto* animationEvents = registry.ctx().find<AnimationEvents>()) {
            animationEvents->sprite.clear();
            animationEvents->skeletal.clear();
        }
    }

    if (root.Has("Physics")) {
        const auto& node = root["Physics"];
        if (node["Gravity"].IsArray()) {
            const auto& g = node["Gravity"].AsArray();
            if (g.size() == 3) {
                physics.gravity = glm::vec3(static_cast<float>(g[0].AsNumber(0.0)),
                                            static_cast<float>(g[1].AsNumber(-9.81)),
                                            static_cast<float>(g[2].AsNumber(0.0)));
            }
        }
        // The defaults matter: a scene written before this existed has neither
        // key, and the plane it was authored against is now off. That is the
        // intended break - a scene that wants the plane has to say so.
        physics.hasGroundPlane = node["GroundPlane"].AsBool(false);
        physics.groundPlaneY = node["GroundPlaneY"].AsFloat(0.0f);
        physics.stableContactOrder = node["StableContactOrder"].AsBool(false);
        physics.sortedContactExits = node["SortedContactExits"].AsBool(false);
        physics.canonicalOrder = node["CanonicalOrder"].AsBool(false);
        physics.canonicalScriptOrder = node["CanonicalScriptOrder"].AsBool(false);
        physics.groundPlaneUsesShapes = node["GroundPlaneUsesShapes"].AsBool(false);
        physics.interpolateDynamicBodies = node["InterpolateDynamicBodies"].AsBool(false);
        physics.solver = readSolverSettings(node);
        physics.layerNames = readLayerNames(node);
    }

    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(physics));

    // THE PER-PAIR COLLISION EXCEPTIONS ARE NEVER INHERITED (PhysicsSystem::IgnoreCollision, core/PhysicsSettings.hpp). They live in the context, which registry.clear()
    // leaves alone, and every file load, snapshot restore (Play and Stop, undo and redo) and New Scene comes through here: the list is emptied whatever the scene says,
    // so a pair a game set in the scene that was left cannot reach the one that is opening, and a handle that was recycled cannot be the pair's other half.
    registry.ctx().insert_or_assign<CollisionExceptions>(CollisionExceptions{});

    // Same shape, same reasoning: always assigned so a scene loaded over
    // another cannot inherit its look, and absent keys read as the defaults so
    // every scene written before this block existed still loads.
    RenderSettings rendering;
    if (root.Has("Rendering")) {
        const auto& node = root["Rendering"];
        rendering.bloomThreshold = node["BloomThreshold"].AsFloat(rendering.bloomThreshold);
        rendering.bloomSoftKnee = node["BloomSoftKnee"].AsFloat(rendering.bloomSoftKnee);
        rendering.bloomIntensity = node["BloomIntensity"].AsFloat(rendering.bloomIntensity);
        rendering.exposure = node["Exposure"].AsFloat(rendering.exposure);
        rendering.shadowDistance = node["ShadowDistance"].AsFloat(rendering.shadowDistance);
        rendering.shadowSplitLambda = node["ShadowSplitLambda"].AsFloat(rendering.shadowSplitLambda);
        rendering.fogDensity = node["FogDensity"].AsFloat(rendering.fogDensity);
        rendering.fogBaseHeight = node["FogBaseHeight"].AsFloat(rendering.fogBaseHeight);
        rendering.fogHeightFalloff = node["FogHeightFalloff"].AsFloat(rendering.fogHeightFalloff);
        if (node["FogColor"].IsArray()) {
            const auto& c = node["FogColor"].AsArray();
            if (c.size() == 3) {
                for (int i = 0; i < 3; ++i) {
                    rendering.fogColor[i] = c[static_cast<size_t>(i)].AsFloat(rendering.fogColor[i]);
                }
            }
        }

        // ANYTHING THAT IS NOT "Color" IS THE SKY, including a missing key,
        // an empty string and a word nobody recognises. Every scene written
        // before this existed has no key here and must keep the background it
        // has always had, so the default has to be the one that changes
        // nothing - and a typo falling back to the visible default is easier
        // to spot than one falling back to a flat colour, which looks
        // deliberate.
        rendering.background = node["Background"].AsString("Sky") == "Color"
                                   ? RenderSettings::Background::Color
                                   : RenderSettings::Background::Sky;

        if (node["BackgroundColor"].IsArray()) {
            const auto& c = node["BackgroundColor"].AsArray();
            if (c.size() == 3) {
                for (int i = 0; i < 3; ++i) {
                    rendering.backgroundColor[i] =
                        c[static_cast<size_t>(i)].AsFloat(rendering.backgroundColor[i]);
                }
            }
        }

        // The same rule as the background, for the same reason: anything that
        // is not a word this build knows is the default, which is the chain
        // every scene written before these keys existed was drawn through.
        // "LinearHdr" and "None" read as themselves, though neither is written.
        const std::string encoding = node["Encoding"].AsString("LinearHdr");
        rendering.encoding = encoding == "DisplayEncoded"  ? RenderSettings::SceneEncoding::DisplayEncoded
                           : encoding == "LinearNoToneMap" ? RenderSettings::SceneEncoding::LinearNoToneMap
                                                           : RenderSettings::SceneEncoding::LinearHdr;
        rendering.quantize = node["Quantize"].AsString("None") == "Rgb565"
                                 ? RenderSettings::OutputQuantize::Rgb565
                                 : RenderSettings::OutputQuantize::None;

        const std::string toneMap = node["ToneMap"].AsString("Reinhard");
        rendering.toneMap = toneMap == "Aces"             ? RenderSettings::ToneMap::Aces
                            : toneMap == "KhronosNeutral" ? RenderSettings::ToneMap::KhronosNeutral
                            : toneMap == "AgX"            ? RenderSettings::ToneMap::AgX
                                                          : RenderSettings::ToneMap::Reinhard;
        rendering.transfer = node["Transfer"].AsString("Gamma22") == "Srgb" ? RenderSettings::OutputTransfer::Srgb
                                                                            : RenderSettings::OutputTransfer::Gamma22;
        rendering.vignette = node["Vignette"].AsFloat(rendering.vignette);
        rendering.vignetteSoftness = node["VignetteSoftness"].AsFloat(rendering.vignetteSoftness);
        rendering.grain = node["Grain"].AsFloat(rendering.grain);
        rendering.chromaticAberration = node["ChromaticAberration"].AsFloat(rendering.chromaticAberration);
        rendering.dither = node["Dither"].AsBool(rendering.dither);
        rendering.fxaa = node["Fxaa"].AsBool(rendering.fxaa);
        if (node["Grade"].IsObject()) {
            // Each key alone: an absent one, or a list that is not three numbers long, is the identity's.
            const auto& grade = node["Grade"];
            const auto three = [&grade](const char* key, std::array<float, 3>& value) {
                if (!grade[key].IsArray() || grade[key].AsArray().size() != 3) return;
                for (size_t i = 0; i < 3; ++i) value[i] = grade[key].AsArray()[i].AsFloat(value[i]);
            };
            three("Lift", rendering.grade.lift);
            three("Gamma", rendering.grade.gamma);
            three("Gain", rendering.grade.gain);
            rendering.grade.saturation = grade["Saturation"].AsFloat(rendering.grade.saturation);
        }
    }
    registry.ctx().insert_or_assign<RenderSettings>(std::move(rendering));
}

// One reader, shared by the on-disk load and the Play-mode restore.
//
// `mode` is LoadMode::Switch only for a load a scene manager was asked to make as one (card S19, core/SceneSwitch.hpp): the entities that carry
// PersistOnLoadComponent, and what hangs from them, stay, and the rest of the registry is destroyed one entity at a time instead of cleared. Every other caller
// - a snapshot restore (undo, redo, Play, Stop), a New scene, a plain load - is a Replace, which is the function as it was and ignores the tag. A Switch of a
// registry in which nothing carries the tag is a Replace too.
// A ragdoll's body read from a scene, with no checkpoint to say whose it was, goes at once and not at the first tick: one physics step among its character's colliders, with none of the
// collision exceptions, would throw the character off (HP8).
void dropOwnerlessBones(entt::registry& registry, const std::vector<entt::entity>& created) {
    std::vector<entt::entity> bones;
    for (const entt::entity entity : created) {
        if (registry.all_of<RagdollBoneComponent>(entity)) bones.push_back(entity);
    }
    if (!bones.empty()) TransformSystem::DestroySubtrees(registry, bones);
}

SerializationResult applyScene(entt::registry& registry, const Json::Value& root,
                               const std::string& source, LoadMode mode = LoadMode::Replace, const RuntimeState::Block* runtime = nullptr) {
    const Json::Array& entities = root["Entities"].AsArray();

    std::string error;
    if (!validateScene(root, entities, error)) {
        return { false, source + " is structurally invalid: " + error + " (scene left untouched)." };
    }

    // THE OPT-IN RULE. Ids are minted when the file carries any (an Id on an entity, or a
    // NextEntityId) or when the registry is already in use; otherwise this load touches no
    // id state at all, and a registry that was never in use loads, saves and hashes exactly as
    // it always did. Deciding it here, before the registry is touched, keeps a refused file
    // and an id-less one on the same side of that line.
    bool carriesIds = root.Has("NextEntityId");
    for (const auto& node : entities) {
        if (node.IsObject() && node.Has("Id")) carriesIds = true;
    }
    const bool mint = carriesIds || EntityIds::InUse(registry);
    const uint64_t declaredNext =
        root.Has("NextEntityId") ? asNextId(root["NextEntityId"].AsNumber(0.0)) : 0;

    // Per LOAD, so the count below belongs to this scene and not to whatever
    // was read before it.
    AssetDatabase::Instance().ResetStats();

    if (mint) EntityIds::Attach(registry);

    // WHO STAYS (a Switch only), decided before anything is changed and after the ids are attached (the plan reads them). An empty plan, no entity carrying the
    // tag, is a Replace: everything below then runs as it always did, the id counter going back to the file's included.
    SceneSwitch::Plan plan;
    if (mode == LoadMode::Switch) plan = SceneSwitch::MakePlan(registry);
    const bool switching = !plan.kept.empty();
    if (switching) {
        // What stays counts against the registry's entity number as well as what the file adds (validateScene bounded the file alone).
        std::size_t incoming = 0;
        for (const auto& node : entities) {
            if (node.IsObject()) ++incoming;
        }
        if (plan.kept.size() + incoming > EntityListCodec::kMaxSceneEntities) {
            return { false, source + " is structurally invalid: it holds " + std::to_string(incoming) + " entities and the Switch keeps " + std::to_string(plan.kept.size()) +
                                ", more than the " + std::to_string(EntityListCodec::kMaxSceneEntities) + " a scene may hold (scene left untouched)." };
        }
    }

    if (mint && !switching) {
        // BEFORE the clear, as well as relying on the eraser that fires for every entity the
        // clear destroys: the counter has to be the file's and not the previous scene's, and
        // that does not depend on a hook. (A Switch leaves the counter where it is: it only goes up, so an entity the file does not number is minted past every id
        // handed out so far. That does not reserve the id of an entity the Switch destroys: a file that carries it gives it to one of its own entities, and only an id
        // a survivor holds or still names is withheld, below.)
        EntityIds::ResetForLoad(registry);
    }

    if (switching) {
        SceneSwitch::MakeRoom(registry, plan);
        // The clock is about to start again (applyPhysicsSettings): a kept decal carries what it has lived over it (core/Decals.hpp). Here and not in MakeRoom, which an unload of an
        // additive scene uses too, and there the clock runs on.
        for (const entt::entity entity : registry.view<DecalComponent>()) Decals::CarryAge(registry, entity);
        // What stays is the new world's: it is no member of any additive scene any more, and none is loaded (card X4).
        SceneMembership::Flatten(registry);
    } else {
        registry.clear();
        // Every additive scene went with the registry (card X4): the markers are gone, and the list that named them goes too.
        SceneMembership::ForgetAll(registry);
    }

    // What was emitted about the world that has just gone is not delivered into the one that replaces
    // it: an undo, a Stop and a load all come through here, and an event naming an entity of the old
    // scene would otherwise reach a script that has never heard of it. The first tick after this is
    // told once, by a SCENE_LOADED derived from the scene generation bumped below (EventQueue.hpp).
    EventQueue::Clear(registry);
    // Who sees what was about that world (HS12): the new level configures its own, and a checkpoint puts its own back.
    VisionSystem::Remove(registry);

    // A checkpoint's entities come back under the handles they had (core/RuntimeState.hpp), so the entity storage is made the saved one first.
    if (runtime != nullptr) RuntimeState::ResetEntities(registry, *runtime);

    // Created up front, so a Parent reference resolves even when the parent appears later in the array, and linked
    // by EntityListCodec (the one reader of Parent and JointConnectedBody). What the scene adds is the id: every id
    // the file carries is placed before any is minted, so an entity without one can never take an id that a later
    // entity in the file asks for. Validated already: in range and unique, and the lookup was emptied above (a
    // Switch's survivors still hold theirs, which is what the reservation below is for), so this cannot be refused.
    //
    // A SWITCH: a file id that a survivor holds (or still names) is not placed. The entity waits, with no id, for the pass below that gives the ones that came
    // without, which is a fresh one from the counter, and the file's id is remembered so that the references to it can follow.
    std::vector<std::pair<entt::entity, EntityIds::Id>> renumbering;   // in file order
    const std::vector<entt::entity> created = EntityListCodec::ReadArray(
        registry, entities, [&](entt::entity entity, const Json::Value& node) {
            if (mint && node.Has("Id")) {
                const EntityIds::Id fileId = asId(node["Id"].AsNumber(0.0));
                if (switching && plan.reserved.count(fileId) != 0) {
                    renumbering.emplace_back(entity, fileId);
                } else {
                    EntityIds::AssignExact(registry, entity, fileId);
                }
            }
        },
        runtime != nullptr ? std::function<entt::entity(std::size_t)>([runtime](std::size_t i) { return RuntimeState::EntityFor(*runtime, i); })
                           : std::function<entt::entity(std::size_t)>{});

    if (mint) {
        // The counter is what the file says it was, or one past its highest id if the file
        // is behind itself (AssignExact has already moved it past each id it placed). Then
        // the entities that came without an id get theirs, in file order, so one file always
        // gives one set of ids whatever the registry did before it. (A Switch's counter is
        // the larger of the file's and the one it already had: RaiseNext never lowers it.)
        EntityIds::RaiseNext(registry, declaredNext);
        // A checkpoint puts back the world it was taken from, in which an entity with no id had none: giving it one would change the hash.
        for (const entt::entity entity : runtime != nullptr ? std::vector<entt::entity>{} : created) {
            if (EntityIds::Of(registry, entity) == EntityIds::kNone) EntityIds::Assign(registry, entity);
        }
    }

    if (switching) {
        // The references of the file's entities that named a number a survivor holds meant the file's own entity of that number, which has another now.
        std::unordered_map<EntityIds::Id, EntityIds::Id> renumbered;
        for (const auto& [entity, fileId] : renumbering) renumbered.emplace(fileId, EntityIds::Of(registry, entity));
        SceneSwitch::RewriteReferences(registry, created, renumbered);
        if (!renumbered.empty()) {
            SUPERSONIC_LOG_INFO("SceneSwitch") << renumbered.size() << (renumbered.size() == 1 ? " entity of the scene was" : " entities of the scene were")
                                               << " renumbered, because an id they ask for is held (or still named) by an entity that is kept; the references to "
                                               << (renumbered.size() == 1 ? "it follow" : "them follow") << "." << std::endl;
        }
        SceneSwitch::WarnAboutCopies(registry, plan, created);
        SceneSwitch::CutKept(registry, plan);
    }
    if (runtime == nullptr) dropOwnerlessBones(registry, created);

    // Everything the scene asked for that no asset answers to, in one line
    // rather than one per reference.
    AssetDatabase::Instance().ReportUnresolved();

    // One more scene than there was. Not a hash input and not in a file: it says "the
    // entities you hold were made for an earlier scene" to anything that kept a reference.
    if (auto* generation = registry.ctx().find<SceneGeneration>()) {
        ++generation->value;
    } else {
        registry.ctx().emplace<SceneGeneration>(SceneGeneration{1});
    }

    return { true, "Loaded " + std::to_string(created.size()) + " entities from " + source + "." };
}

// HP4: a decal born on a tick the loaded world's clock has not reached (a scene written mid-level and read back) is born now (core/Decals.hpp). Call once the clock is in place.
void clampDecals(entt::registry& registry) {
    for (const entt::entity entity : registry.view<DecalComponent>()) Decals::ClampBorn(registry, entity);
}

// The snapshot's "Globals" block (core/GlobalState.hpp). A snapshot is the truth about the store: the entries it holds are put back and nothing else stays, and a snapshot
// that has none empties a store that exists (it never makes one). A hand-edited block loads what it can: an entry whose name the store refuses, whose value is not a number
// (or not a string), or that does not fit is skipped, and ONE warning says how many, never one for each.
void applyGlobals(entt::registry& registry, const Json::Value& root) {
    const bool present = root.Has("Globals");
    GlobalState* store = GlobalState::Find(registry);
    if (!present) {
        if (store != nullptr) store->Clear();
        return;
    }
    if (store == nullptr) {
        // Nothing to put back and no store to empty: do not make one for a block with nothing in it.
        const Json::Value& block = root["Globals"];
        if (!block.IsObject() || (block["Floats"].AsObject().empty() && block["Strings"].AsObject().empty())) return;
        store = &GlobalState::Of(registry);
    }
    store->Clear();
    const Json::Value& block = root["Globals"];
    size_t skipped = 0;
    if (block.IsObject()) {
        for (const auto& [name, value] : block["Floats"].AsObject()) {
            if (!value.IsNumber() || store->SetFloat(name, value.AsFloat()) != GlobalState::SetResult::Ok) ++skipped;
        }
        for (const auto& [name, value] : block["Strings"].AsObject()) {
            if (!value.IsString() || store->SetString(name, value.AsString()) != GlobalState::SetResult::Ok) ++skipped;
        }
    }
    if (skipped > 0) {
        SUPERSONIC_LOG_WARN("GlobalState") << skipped << (skipped == 1 ? " entry" : " entries") << " of the snapshot's Globals block could not be loaded and "
                                           << (skipped == 1 ? "was" : "were") << " skipped (a name of 1 to " << GlobalState::kMaxNameBytes << " bytes with no control character, a finite number or a string of at most "
                                           << GlobalState::kMaxStringBytes << " bytes, and at most " << GlobalState::kMaxEntries << " of each kind).";
    }
}

} // namespace

std::string SceneSerializer::SerializeToString(entt::registry& registry) {
    std::ostringstream out;
    writeScene(registry, out);
    return out.str();
}

std::string SceneSerializer::SerializeSnapshot(entt::registry& registry) {
    std::ostringstream out;
    // max_digits10 for float: the fewest digits that name every float uniquely, so
    // text written here reads back as the float that was written. The facet
    // FiniteNumbersOnly installs formats a finite value with the stream's own
    // precision, so this is the whole change.
    out.precision(std::numeric_limits<float>::max_digits10);
    writeScene(registry, out, true);
    return out.str();
}

SerializationResult SceneSerializer::DeserializeFromString(entt::registry& registry, const std::string& text, bool restoreGlobals) {
    Json::Value root;
    std::string error;
    if (!Json::Parse(text, root, error)) {
        return { false, "snapshot could not be parsed: " + error };
    }
    return DeserializeSnapshot(registry, root, restoreGlobals, "snapshot");
}

SerializationResult SceneSerializer::DeserializeSnapshot(entt::registry& registry, const Json::Value& root, bool restoreGlobals, const std::string& source,
                                                         const RuntimeState::Block* runtime) {
    if (!root.IsObject() || !root["Entities"].IsArray()) {
        return { false, source + " has no Entities array" };
    }
    const SerializationResult result = applyScene(registry, root, source, LoadMode::Replace, runtime);
    if (result.ok) applyPhysicsSettings(registry, root);
    if (result.ok && runtime == nullptr) clampDecals(registry);   // a checkpoint puts the clock back, so its birth ticks stand
    if (result.ok) applyEnvironmentSettings(registry, root);
    if (result.ok && restoreGlobals) applyGlobals(registry, root);
    return result;
}

SerializationResult SceneSerializer::Serialize(entt::registry& registry, const std::string& filepath) {
    // ofstream will not create missing parent directories, and assets/scenes is
    // not in the repository, so saving used to fail silently on a fresh clone.
    const std::filesystem::path path(filepath);
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            return { false, "Could not create " + path.parent_path().string() + ": " + ec.message() };
        }
    }

    // Through a temporary, so a save that dies part-way leaves the previous scene
    // rather than the front of the new one: opening the file directly truncated
    // it before the first entity was written.
    AtomicFile file(filepath);
    if (!file.IsOpen()) {
        return { false, "Failed to open " + filepath + " for writing." };
    }

    const size_t count = writeScene(registry, file.Stream());

    if (!file.Commit()) {
        return { false, "Write error while saving " + filepath + "." };
    }
    return { true, "Saved " + std::to_string(count) + " entities to " + filepath + "." };
}

SerializationResult SceneSerializer::Deserialize(entt::registry& registry, const std::string& filepath, LoadMode mode) {
    const std::unique_ptr<std::istream> file = AssetIO::Open(filepath);
    if (!file) {
        return { false, "No scene file at " + filepath + "." };
    }

    std::stringstream ss;
    ss << file->rdbuf();

    Json::Value root;
    std::string error;
    if (!Json::Parse(ss.str(), root, error)) {
        // Parse BEFORE touching the registry. The original implementation
        // cleared the scene first and then never read the file at all, so a
        // load destroyed the user's work whatever the file contained.
        return { false, "Could not parse " + filepath + ": " + error + " (scene left untouched)." };
    }

    if (!root.IsObject() || !root["Entities"].IsArray()) {
        return { false, filepath + " is not a scene file (no Entities array); scene left untouched." };
    }

    // Checked before the registry is touched, alongside the parse, and for the
    // same reason: refusing has to leave the open scene exactly as it was.
    const int version = AssetVersion::Read(root);
    if (!AssetVersion::IsReadable(version, AssetVersion::kScene)) {
        return { false, AssetVersion::TooNewMessage(filepath, version, AssetVersion::kScene) +
                            " (scene left untouched)" };
    }
    AssetVersion::Migrate(root, version);

    // HP8: what a kept ragdoll holds about itself, read before the load empties the list (SceneSwitch.hpp).
    std::vector<std::pair<entt::entity, entt::entity>> ragdollPairs;
    if (mode == LoadMode::Switch) ragdollPairs = SceneSwitch::RagdollExclusions(registry);

    const SerializationResult result = applyScene(registry, root, filepath, mode);
    if (result.ok) applyPhysicsSettings(registry, root);
    if (result.ok) clampDecals(registry);
    if (result.ok) SceneSwitch::RestoreExclusions(registry, ragdollPairs);
    if (result.ok) applyEnvironmentSettings(registry, root);
    return result;
}

namespace {

// The entities of a registry that an additive file's ids may not take: the ids the live entities hold, and the ones they still name (an EntityRef whose target is gone names an id, and a
// file that placed it on one of its own entities would be found by the stale reference). The Switch's rule, with every live entity kept. An id that a destroyed entity held and nothing
// names is NOT withheld: the file's own number is placed, as a Switch places it (UPGRADING.md, S19's review pass, and X4's step 1).
std::unordered_set<EntityIds::Id> idsAnAdditiveFileMustNotTake(entt::registry& registry) {
    std::unordered_set<EntityIds::Id> reserved;
    for (const entt::entity entity : registry.view<entt::entity>()) {
        if (const EntityIds::Id id = EntityIds::Of(registry, entity); id != EntityIds::kNone) reserved.insert(id);
        SceneSwitch::ForEachReference(registry, entity, [&reserved](EntityRef& reference) {
            if (reference.id != EntityIds::kNone) reserved.insert(reference.id);
        });
    }
    return reserved;
}

// Parses and checks `text` as Deserialize does a file, with the words it uses for a refusal, so that one failure reads the same whichever door it came in by.
bool readSceneText(const std::string& text, const std::string& source, Json::Value& root, std::string& refusal) {
    std::string error;
    if (!Json::Parse(text, root, error)) {
        refusal = "Could not parse " + source + ": " + error + " (scene left untouched).";
        return false;
    }
    if (!root.IsObject() || !root["Entities"].IsArray()) {
        refusal = source + " is not a scene file (no Entities array); scene left untouched.";
        return false;
    }
    const int version = AssetVersion::Read(root);
    if (!AssetVersion::IsReadable(version, AssetVersion::kScene)) {
        refusal = AssetVersion::TooNewMessage(source, version, AssetVersion::kScene) + " (scene left untouched)";
        return false;
    }
    AssetVersion::Migrate(root, version);
    return true;
}

} // namespace

SerializationResult SceneSerializer::DeserializeAdditiveFromString(entt::registry& registry, const std::string& text, SceneId sceneId, const std::string& source) {
    // EVERYTHING that can refuse is decided before the registry is touched, in this order: the scene id, then the text. A refusal changes nothing, not the context either.
    if (sceneId == kPrimaryScene) {
        return { false, "Scene id 0 is the primary scene's: an additive load needs an id of 1 or more (" + source + " not loaded; scene untouched)." };
    }
    if (const LoadedScenes* loaded = SceneMembership::Find(registry)) {
        for (const AdditiveScene& scene : loaded->scenes) {
            if (scene.id == sceneId) {
                return { false, "Scene " + std::to_string(sceneId) + " is already loaded (from " + scene.path + "): unload it first, or load " + source +
                                    " under another id (scene untouched)." };
            }
        }
    }
    Json::Value root;
    std::string refusal;
    if (!readSceneText(text, source, root, refusal)) return { false, refusal };

    const Json::Array& entities = root["Entities"].AsArray();
    std::string error;
    if (!validateScene(root, entities, error)) {
        return { false, source + " is structurally invalid: " + error + " (scene left untouched)." };
    }
    {
        // What is alive counts against the registry's entity number as well as what the file adds, as a Switch counts what it keeps (applyScene): validateScene bounded the file alone, and
        // several files that each pass it could otherwise fill a world past the twenty bits of the number, which corrupts the heap in a Release build (found by the integration review).
        std::size_t incoming = 0;
        for (const auto& node : entities) {
            if (node.IsObject()) ++incoming;
        }
        const std::size_t alive = static_cast<std::size_t>(registry.storage<entt::entity>().free_list());
        if (alive + incoming > EntityListCodec::kMaxSceneEntities) {
            return { false, source + " is structurally invalid: it holds " + std::to_string(incoming) + " entities and the world already holds " + std::to_string(alive) +
                                ", more than the " + std::to_string(EntityListCodec::kMaxSceneEntities) + " a scene may hold (scene left untouched)." };
        }
    }

    // THE OPT-IN RULE, as applyScene states it: ids are minted when the file carries any or the registry is already in use, so a world that never used them stays as it is.
    bool carriesIds = root.Has("NextEntityId");
    for (const auto& node : entities) {
        if (node.IsObject() && node.Has("Id")) carriesIds = true;
    }
    const bool mint = carriesIds || EntityIds::InUse(registry);
    const uint64_t declaredNext = root.Has("NextEntityId") ? asNextId(root["NextEntityId"].AsNumber(0.0)) : 0;

    AssetDatabase::Instance().ResetStats();
    if (mint) EntityIds::Attach(registry);

    // The ids the file may not have (computed after the attach, which indexes what the entities already hold).
    std::unordered_set<EntityIds::Id> reserved;
    if (mint) reserved = idsAnAdditiveFileMustNotTake(registry);

    std::vector<std::pair<entt::entity, EntityIds::Id>> renumbering;   // in file order
    const std::vector<entt::entity> created = EntityListCodec::ReadArray(
        registry, entities, [&](entt::entity entity, const Json::Value& node) {
            registry.emplace_or_replace<SceneMember>(entity, SceneMember{sceneId});
            if (mint && node.Has("Id")) {
                const EntityIds::Id fileId = asId(node["Id"].AsNumber(0.0));
                if (reserved.count(fileId) != 0) {
                    renumbering.emplace_back(entity, fileId);
                } else {
                    EntityIds::AssignExact(registry, entity, fileId);
                }
            }
        });

    if (mint) {
        // The counter never goes down: what the load has to number itself (an entity the file does not number, one it renumbered) is numbered past every number the counter has handed out, and the file's own NextEntityId only ever raises it.
        EntityIds::RaiseNext(registry, declaredNext);
        for (const entt::entity entity : created) {
            if (EntityIds::Of(registry, entity) == EntityIds::kNone) EntityIds::Assign(registry, entity);
        }
    }

    // The file's references to a number a live entity holds meant the file's own entity of that number, which has another now.
    std::unordered_map<EntityIds::Id, EntityIds::Id> renumbered;
    for (const auto& [entity, fileId] : renumbering) renumbered.emplace(fileId, EntityIds::Of(registry, entity));
    SceneSwitch::RewriteReferences(registry, created, renumbered);
    if (!renumbered.empty()) {
        SUPERSONIC_LOG_INFO("SceneMembership") << renumbered.size() << (renumbered.size() == 1 ? " entity of " : " entities of ") << source
                                               << " were renumbered, because an id they ask for is held (or still named) by an entity that was already there; the references follow." << std::endl;
    }
    dropOwnerlessBones(registry, created);
    // The clock is not restarted by an additive load: a birth tick ahead of it is this tick.
    for (const entt::entity entity : created) Decals::ClampBorn(registry, entity);

    AssetDatabase::Instance().ReportUnresolved();

    LoadedScenes* loaded = SceneMembership::Find(registry);
    if (loaded == nullptr) loaded = &registry.ctx().emplace<LoadedScenes>();
    loaded->scenes.push_back(AdditiveScene{sceneId, source, static_cast<uint32_t>(created.size())});
    loaded->last = SceneOperation{SceneOperation::Kind::Additive, sceneId, source, static_cast<uint32_t>(created.size())};
    ++loaded->operations;

    return { true, "Loaded " + std::to_string(created.size()) + " entities from " + source + " as scene " + std::to_string(sceneId) + "." };
}

SerializationResult SceneSerializer::DeserializeAdditive(entt::registry& registry, const std::string& filepath, SceneId sceneId) {
    // The id is checked before the file is read: a refusal that needs no file should not depend on one.
    if (sceneId == kPrimaryScene || SceneMembership::IsLoaded(registry, sceneId)) {
        return DeserializeAdditiveFromString(registry, std::string{}, sceneId, filepath);
    }
    const std::unique_ptr<std::istream> file = AssetIO::Open(filepath);
    if (!file) {
        return { false, "No scene file at " + filepath + "." };
    }
    std::stringstream ss;
    ss << file->rdbuf();
    return DeserializeAdditiveFromString(registry, ss.str(), sceneId, filepath);
}

} // namespace Supersonic
