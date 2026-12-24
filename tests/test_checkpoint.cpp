// THE CHECKPOINT MODE OF A SAVE SLOT (S20R, core/RuntimeState.hpp). `SnapshotMode::Runtime` adds a block to a slot that brings back what the scene codec does not: entity handles and
// pool order, the state a component holds between ticks, the clock, the random streams, the audio ledger, the contact memory and a game's own contributors. A restore then continues
// bit for bit (same build, tick step and inputs). The default, `Gameplay`, is what a slot was before the mode existed, and the first case here pins it: the text below was taken
// from the code as it stood before S20R was written and must not change with it.
//
// What runs a restored world against the original is the hash of every tick (the extended coverage too) and, at the end, the snapshot's text and the block the run would write.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/RandomService.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"

#include <cstdio>
#include <string>

using namespace Supersonic;

namespace {

// A small fixed world: a floor, a crate that is asleep, a script with a counter, a random stream that has been drawn from. Everything here has a fixed id and no asset.
void buildPinnedWorld(entt::registry& registry) {
    EntityIds::Attach(registry);
    const entt::entity floor = registry.create();
    registry.emplace<TagComponent>(floor, TagComponent{"Floor"});
    registry.emplace<TransformComponent>(floor).position = glm::vec3(0.0f, -0.5f, 0.0f);
    registry.emplace<BoxColliderComponent>(floor).size = glm::vec3(20.0f, 1.0f, 20.0f);
    EntityIds::Assign(registry, floor);

    const entt::entity crate = registry.create();
    registry.emplace<TagComponent>(crate, TagComponent{"Crate"});
    registry.emplace<TransformComponent>(crate).position = glm::vec3(1.0f, 0.5f, -0.25f);
    registry.emplace<BoxColliderComponent>(crate);
    RigidBodyComponent body;
    body.isSleeping = true;
    body.sleepTimer = 0.75f;
    body.sleepPosition = glm::vec3(1.0f, 0.5f, -0.25f);
    registry.emplace<RigidBodyComponent>(crate, body);
    ScriptComponent script;
    script.scriptName = "Counter";
    script.elapsed = 2.5f;
    script.state = {{"counter", 7.0f}};
    registry.emplace<ScriptComponent>(crate, script);
    EntityIds::Assign(registry, crate);

    registry.ctx().insert_or_assign(PhysicsSettings{});
    registry.ctx().insert_or_assign(EnvironmentSettings{});
    registry.ctx().insert_or_assign(SimulationClock{});
    (void)RandomService::Get(registry).Stream("pin").Unit();
}

SaveGame::SlotInfo pinnedSlot() {
    SaveGame::SlotInfo slot;
    slot.name = "pin";
    slot.playTime = 1.5;
    slot.scene = "assets/scenes/Pin.scene";
    slot.engineVersion = "pin-engine";
    slot.savedAt = 1798000000.0;
    return slot;
}

} // namespace

static void testTheGameplayEnvelopeIsWhatItWasBeforeTheModeExisted() {
    entt::registry registry;
    buildPinnedWorld(registry);
    const SaveGame::Composed composed = SaveGame::Compose(SceneSerializer::SerializeSnapshot(registry), pinnedSlot(), "pin");
    CHECK_MSG(composed.ok && composed.warning.empty(), composed.error + composed.warning);
    const std::string expected = R"slot({
  "Version": 1,
  "Slot": {
    "Name": "pin",
    "PlayTime": 1.5,
    "Scene": "assets/scenes/Pin.scene",
    "EngineVersion": "pin-engine",
    "SavedAt": 1798000000
  },
  "Snapshot": {
    "Version": 3,
    "Scene": "MainScene",
    "NextEntityId": 3,
    "Physics": {
      "Gravity": [0, -9.81000042, 0],
      "GroundPlane": false,
      "GroundPlaneY": 0
    },
    "Simulation": {
      "TickRate": 59.9999962
    },
    "Environment": {
      "Hdri": "",
      "Intensity": 1
    },
    "Rendering": {
      "BloomThreshold": 1,
      "BloomSoftKnee": 0.5,
      "BloomIntensity": 0.550000012,
      "Exposure": 1,
      "FogDensity": 0,
      "FogColor": [0.550000012, 0.600000024, 0.680000007],
      "Background": "Sky",
      "BackgroundColor": [0.0860000029, 0.101999998, 0.133000001]
    },
    "Entities": [
      {
        "Id": 1,
        "Tag": "Floor",
        "Transform": {
          "Position": [0, -0.5, 0],
          "Rotation": [0, 0, 0],
          "Scale": [1, 1, 1]
        },
        "BoxCollider": {
          "Size": [20, 1, 20],
          "Center": [0, 0, 0],
          "IsTrigger": false,
          "Layer": 1,
          "CollidesWith": 4294967295
        },
        "HasRenderable": false
      },
      {
        "Id": 2,
        "Tag": "Crate",
        "Transform": {
          "Position": [1, 0.5, -0.25],
          "Rotation": [0, 0, 0],
          "Scale": [1, 1, 1]
        },
        "RigidBody": {
          "Velocity": [0, 0, 0],
          "Mass": 1,
          "UseGravity": true,
          "Restitution": 0.300000012,
          "Friction": 0.400000006,
          "LinearDamping": 0,
          "AngularVelocity": [0, 0, 0],
          "AngularDamping": 0.0500000007,
          "FreezeRotation": false,
          "LockPosition": [false, false, false],
          "LockRotation": [false, false, false],
          "AllowSleep": true,
          "IsKinematic": false
        },
        "BoxCollider": {
          "Size": [1, 1, 1],
          "Center": [0, 0, 0],
          "IsTrigger": false,
          "Layer": 1,
          "CollidesWith": 4294967295
        },
        "Script": {
          "Name": "Counter",
          "Enabled": true,
          "Parameters": {}
        },
        "HasRenderable": false
      }
    ]
  }
}

)slot";   // the writer's newline and Compose's own: both are part of the pinned bytes

    CHECK_MSG(composed.text == expected, "the Gameplay envelope of the pinned world moved:\n" + composed.text);
}

static void runTests() {
    testTheGameplayEnvelopeIsWhatItWasBeforeTheModeExisted();
}

constexpr int kMinChecks = 2;
TEST_MAIN("test_checkpoint", kMinChecks)
