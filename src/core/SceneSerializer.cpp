#include "core/SceneSerializer.hpp"
#include "core/AssetVersion.hpp"
#include "core/AtomicFile.hpp"
#include "core/FiniteNumbers.hpp"
#include "core/JsonInts.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/Json.hpp"
#include "core/Log.hpp"
#include "core/AssetDatabase.hpp"
#include "core/ComponentCodec.hpp"
#include "core/AssetDatabase.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/SolverSettingsFields.hpp"
#include "core/RandomService.hpp"
#include "core/SimulationClock.hpp"
#include "core/TimeControl.hpp"
#include "core/RenderSettings.hpp"

#include <algorithm>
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
size_t writeScene(entt::registry& registry, std::ostream& file) {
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

    // Parent links are written as an index into this array, not as a raw
    // entt::entity: handles are recycled and carry a version, so persisting
    // them would reattach to whatever occupied that slot on load.
    std::unordered_map<entt::entity, size_t> indexOf;
    indexOf.reserve(entities.size());
    for (size_t i = 0; i < entities.size(); ++i) {
        indexOf.emplace(entities[i], i);
    }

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
        // The two opt-in switches, and only when ON. A scene that does not use them
        // is written byte for byte as it always was, so a game's baselines and a
        // committed scene file do not move; a reader treats an absent key as off.
        if (physics.stableContactOrder) file << ", \"StableContactOrder\": true";
        if (physics.sortedContactExits) file << ", \"SortedContactExits\": true";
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
        file << "  \"Rendering\": { \"BloomThreshold\": "
             << rendering.bloomThreshold
             << ", \"BloomSoftKnee\": " << rendering.bloomSoftKnee
             << ", \"BloomIntensity\": " << rendering.bloomIntensity
             << ", \"Exposure\": " << rendering.exposure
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
        file << " },\n";
    }

    file << "  \"Entities\": [\n";

    // The ids written so far: membership only, never walked, so its order cannot reach the file.
    std::unordered_set<uint64_t> writtenIds;
    size_t idsLeftOut = 0;

    for (size_t i = 0; i < entities.size(); ++i) {
        const entt::entity entity = entities[i];
        file << "    {\n";

        // The entity's stable id, ahead of the links to other entities. Only for an entity
        // that has one, so an entity the engine never numbered (any entity in a registry that
        // is not in use) is written as it always was.
        //
        // Only an id the loader will take. IdComponent is a public struct, so an entity can hold
        // a value that is past 2^53 - 1 or that another entity in this very file holds, and the
        // loader refuses a file with either, whole: one bad entity would make every snapshot of
        // the scene (an undo step, Stop) something nobody can load. Such an id is left out and
        // the entity is numbered afresh by the load, as an entity with no Id is. The first
        // holder, in the order written, keeps a repeated value, which is the order AssignAll
        // and Attach decide it in as well.
        if (const auto* id = registry.try_get<IdComponent>(entity); id != nullptr && id->value != 0) {
            if (id->value <= EntityIds::kMax && writtenIds.insert(id->value).second) {
                file << "      \"Id\": " << id->value << ",\n";
            } else {
                ++idsLeftOut;
            }
        }

        if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity)) {
            if (hierarchy->parent != entt::null) {
                if (const auto it = indexOf.find(hierarchy->parent); it != indexOf.end()) {
                    file << "      \"Parent\": " << it->second << ",\n";
                }
            }
        }

        // The other end of a joint, as an index for exactly the reason a parent
        // link is one: a handle carries a version and is recycled, so writing
        // it down reattaches the joint to whatever occupies that slot next time
        // the scene is loaded - which would be a rope tied to a lamp.
        //
        // A joint with no connected body is anchored to a point in the WORLD
        // and needs nothing written; that is what the absence of this key means
        // on the way back in.
        if (const auto* joint = registry.try_get<JointComponent>(entity)) {
            if (joint->connectedBody != entt::null) {
                if (const auto it = indexOf.find(joint->connectedBody); it != indexOf.end()) {
                    file << "      \"JointConnectedBody\": " << it->second << ",\n";
                }
            }
        }

        ComponentCodec::Write(registry, entity, file, "      ");

        file << "    }" << (i + 1 < entities.size() ? "," : "") << "\n";
    }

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
    size_t objectCount = 0;
    for (const auto& node : entities) {
        if (!node.IsObject()) continue;
        ++objectCount;
    }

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

    size_t index = 0;
    for (const auto& node : entities) {
        if (!node.IsObject()) continue;
        if (node.Has("Id")) {
            // A stable id is a whole number a JSON double holds exactly. Zero is "none",
            // a fraction or a negative is not an id, and 2^53 and beyond is where doubles
            // stop being able to tell neighbouring integers apart - which would let two
            // different ids read as one.
            const Json::Value& id = node["Id"];
            const uint64_t value = id.IsNumber() ? asId(id.AsNumber(0.0)) : 0;
            if (value == 0) {
                error = "entity " + std::to_string(index) +
                        " has an Id that is not an integer from 1 to 9007199254740991";
                return false;
            }
            if (!seenIds.insert(value).second) {
                error = "entity " + std::to_string(index) + " repeats the Id " +
                        std::to_string(value) + ", which another entity already has";
                return false;
            }
        }
        if (node.Has("Parent")) {
            const double raw = node["Parent"].AsNumber(-1.0);
            // asIndex, and `!(raw >= 0)` so NaN fails it too. The cast this replaced was
            // undefined for anything past 64 bits and gave 0 for 1e20 on x86 GCC - which
            // is "in range", so a Parent of 1e20 was accepted as entity 0.
            if (!(raw >= 0.0) || asIndex(raw) >= objectCount) {
                error = "entity " + std::to_string(index) +
                        " has an out-of-range Parent index (" + std::to_string(raw) + ")";
                return false;
            }
        }
        if (node.Has("JointConnectedBody")) {
            const double raw = node["JointConnectedBody"].AsNumber(-1.0);
            if (!(raw >= 0.0) || asIndex(raw) >= objectCount) {
                error = "entity " + std::to_string(index) +
                        " has an out-of-range JointConnectedBody index (" +
                        std::to_string(raw) + ")";
                return false;
            }
        }
        ++index;
    }
    return true;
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
        rendering.fogDensity = node["FogDensity"].AsFloat(rendering.fogDensity);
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
    }
    registry.ctx().insert_or_assign<RenderSettings>(std::move(rendering));
}

// One reader, shared by the on-disk load and the Play-mode restore.
SerializationResult applyScene(entt::registry& registry, const Json::Value& root,
                               const std::string& source) {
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

    if (mint) {
        EntityIds::Attach(registry);
        // BEFORE the clear, as well as relying on the eraser that fires for every entity the
        // clear destroys: the counter has to be the file's and not the previous scene's, and
        // that does not depend on a hook.
        EntityIds::ResetForLoad(registry);
    }

    registry.clear();

    // What was emitted about the world that has just gone is not delivered into the one that replaces
    // it: an undo, a Stop and a load all come through here, and an event naming an entity of the old
    // scene would otherwise reach a script that has never heard of it. The first tick after this is
    // told once, by a SCENE_LOADED derived from the scene generation bumped below (EventQueue.hpp).
    EventQueue::Clear(registry);

    // Created up front so a Parent reference resolves even when the parent
    // appears later in the array.
    std::vector<entt::entity> created;
    created.reserve(entities.size());
    for (const auto& node : entities) {
        if (!node.IsObject()) continue;
        created.push_back(registry.create());
    }

    size_t cursor = 0;
    for (const auto& node : entities) {
        if (!node.IsObject()) continue;
        const entt::entity entity = created[cursor++];

        // Every id the file carries is placed before any is minted, so an entity without one
        // can never take an id that a later entity in the file asks for. Validated already:
        // in range and unique, and the lookup was emptied above, so this cannot be refused.
        if (mint && node.Has("Id")) {
            EntityIds::AssignExact(registry, entity, asId(node["Id"].AsNumber(0.0)));
        }

        if (node.Has("Parent")) {
            // asIndex: -1, NaN and anything past the array are all "no parent", which is
            // what the cast to size_t used to give by being undefined behaviour.
            const auto parentIndex = asIndex(node["Parent"].AsNumber(-1.0));
            if (parentIndex < created.size() && created[parentIndex] != entity) {
                registry.emplace<HierarchyComponent>(entity, created[parentIndex]);
            }
        }

        // Tag included: the codec owns every component, so there is exactly
        // one place that knows how an entity is written and read.
        ComponentCodec::Read(registry, entity, node);

        // After the read, because the component has to exist before its other
        // end can be filled in. `created` is populated up front, so a joint may
        // point forwards in the array as well as backwards.
        if (node.Has("JointConnectedBody")) {
            if (auto* joint = registry.try_get<JointComponent>(entity)) {
                const auto index = static_cast<size_t>(
                    node["JointConnectedBody"].AsNumber(-1.0));
                if (index < created.size() && created[index] != entity) {
                    joint->connectedBody = created[index];
                }
            }
        }
    }

    if (mint) {
        // The counter is what the file says it was, or one past its highest id if the file
        // is behind itself (AssignExact has already moved it past each id it placed). Then
        // the entities that came without an id get theirs, in file order, so one file always
        // gives one set of ids whatever the registry did before it.
        EntityIds::RaiseNext(registry, declaredNext);
        for (const entt::entity entity : created) {
            if (EntityIds::Of(registry, entity) == EntityIds::kNone) EntityIds::Assign(registry, entity);
        }
    }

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

    return { true, "Loaded " + std::to_string(cursor) + " entities from " + source + "." };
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
    writeScene(registry, out);
    return out.str();
}

SerializationResult SceneSerializer::DeserializeFromString(entt::registry& registry, const std::string& text) {
    Json::Value root;
    std::string error;
    if (!Json::Parse(text, root, error)) {
        return { false, "snapshot could not be parsed: " + error };
    }
    if (!root.IsObject() || !root["Entities"].IsArray()) {
        return { false, "snapshot has no Entities array" };
    }
    const SerializationResult result = applyScene(registry, root, "snapshot");
    if (result.ok) applyPhysicsSettings(registry, root);
    if (result.ok) applyEnvironmentSettings(registry, root);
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

SerializationResult SceneSerializer::Deserialize(entt::registry& registry, const std::string& filepath) {
    std::ifstream file(filepath);
    if (!file.is_open()) {
        return { false, "No scene file at " + filepath + "." };
    }

    std::stringstream ss;
    ss << file.rdbuf();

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

    const SerializationResult result = applyScene(registry, root, filepath);
    if (result.ok) applyPhysicsSettings(registry, root);
    if (result.ok) applyEnvironmentSettings(registry, root);
    return result;
}

} // namespace Supersonic
