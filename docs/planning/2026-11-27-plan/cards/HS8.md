# HS8: Unit AI runtime

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md).
The row is `#### HS8:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 4-7.5 person-weeks (guess, the row's) | depends on: S8, X2, HS1, S4 (the first three used; S4 is not needed, the leaves are C++) | UPGRADING entry: additive

## Built today (checked against the code at `3446079`)

- **No AI code.** No behaviour tree, blackboard, utility or GOAP code in `src/`, `plugins/` or `tests/`. The "state machines" there are UI navigation
  (`core/UIInput.cpp`), widgets and the animation graph (`core/AnimationGraphSystem.hpp`), none of them for agents.
- **Stable ids** (`core/EntityIds.hpp`): 1 to 2^53 - 1, `Assign` puts the registry in use, a scene load puts the counter back.
- **Per-entity random streams (S8)**: `RandomService::Get(registry).Stream(name, RandomService::EntitySalt(registry, e))`, created on first draw,
  hashed and in runtime checkpoints by the engine. A destroyed entity's stream stays until the next scene load.
- **The spatial index (HS1)**: `core/SpatialIndex.hpp`, rebuilt by the game; `Grid()` answers with stable ids.
- **Commands and orders (HS10)**: `core/Commands.hpp` (`Command`, `Quantise`, `SortAndDeduplicate`), `core/OrderSystem.hpp`
  (`OwnerComponent`, `OrderSystem::Update(registry, commands, world)`, game types from 64 through `OrderHandlers`).
- **State outside components.** `StateHash::RegisterContributor` with a `RuntimeState::RegisterContributor` of the same name, or a Runtime save
  refuses. `FormationStore` (HS7) is the pattern: `Publish`, `RegisterContributor`, `Encode`/`Decode`.
- **JSON with line numbers**: `Json::Parser` (`ErrorOffset`, `Value::Offset`, `Json::LineOfOffset`), `ParseStrict` refuses a repeated key.
- **Tick.** A system a game calls from `OnFixedUpdate` runs in the `layers` step; no tick step is added.

## Design

1. **Two files.** `core/AiBrain.hpp` is the data: the leaf registry, the blackboard types, the compiled brain and its parser. `core/AiWorld.hpp` is
   the running half: `AiContext` (what a leaf is handed) and `AiWorld` (the agents, their blackboards and runtime state, the think schedule). No
   component: the world is a value the game owns, like `FormationStore`, and a game adds agents with `Add(registry, entity, brain)`.
2. **Leaves** are plain function pointers in an `AiLeafRegistry`: actions `AiStatus (*)(AiContext&)` and conditions `bool (*)(AiContext&)`, each
   name registered once per kind. The registry has a version counter; `AiWorld::Update` re-resolves every brain when it moved, which is what a plugin
   reload would do. A brain with a leaf that is gone is not run (its agents keep their state) until the leaf is back.
3. **The blackboard** is typed: a brain declares its keys (`Int`, `Float`, `Id`, `Vec3`, with a default). Key names are interned to 16-bit
   `AiKey`s across the world. Values are stored 12 bytes each in one arena per brain (a slot per agent, reused), not on the heap per agent. A wrong
   key or type reads the fallback and refuses the write; a float that is not finite is refused.
4. **A brain** is a JSON asset (`.aibrain`, `"Version": 1`), either a behaviour tree (`"Tree"`) or a state machine (`"States"`), with a `Period` in
   ticks (1) and a `Blackboard`. Unknown properties, unknown leaves and undeclared key arguments are errors, each with its line:
   `name:line: message`. A load that fails changes nothing. Loading a name again replaces the brain and starts its agents over, keeping the
   blackboard values whose key name and type are unchanged.
5. **Behaviour tree** nodes: `Sequence`, `Selector` (both resume at the running child, or with `"Reactive": true` start again from the first child
   every think, resetting the child that had been running when another takes over), `Parallel` (succeeds at `"Need"` children, all by default, fails
   when that can no longer happen; finished children are not run again until it ends), `Inverter`, `Repeater` (`"Times"`, 0 for ever; one child
   success a think; a child failure fails it), `Cooldown` (`"Ticks"` after its child finishes, during which it fails without running it; a reset does
   not clear it), `Wait` (`"Ticks"`, counted in ticks), `Condition` and `Action` (`"Leaf"`, `"Args"` numbers, `"Keys"` blackboard names, at most 8
   each). At most 256 nodes, 16 levels and 64 children a node. The runtime is a status byte and a 64-bit memo per node. The row's "running-node
   stack" is not stored apart: it is the path through each composite's remembered child, so there is no second copy to disagree with it (and
   `Parallel` has more than one such path).
6. **State machine**: up to 64 states with `Enter`, `Update` and `Exit` action leaves and up to 32 transitions, each `To` a state, when all of
   `When` (conditions, each may be `"Not"`) hold and at least `AfterTicks` ticks have passed in the state. A think enters the initial state the first
   time (no transitions then); after that it takes at most one transition (the first that holds: `Exit`, `Enter`), then runs the state's `Update`.
7. **The think schedule.** An agent is due when `tick % period == id % period` (the tick is the world's own count of `Update` calls, from 0). A due
   agent thinks that tick unless the per-tick cap (`AiSettings::maxThinksPerTick`, 0 none) is reached; then it waits, and the waiting are taken by
   (the tick they came due, id), so none is starved. Those taken are run in ascending stable-id order. A switched-off agent is owed nothing; an
   agent whose entity is gone is removed.
8. **What a leaf may touch** (`AiContext`): itself (`Self`, `Position`), the tick, `Entering` (the first call of this activation or state), its args,
   the blackboard, `PositionOf` another id, the spatial grid the game handed `Update` (`Grid`, `Nearest`, `Nearby`: stable ids), its own random
   stream (`Random`, S8's, created only when drawn) and `Issue` (a command for itself, `player` its `OwnerComponent`'s, `sequence` the world's
   count, into the vector the game handed `Update`, which the game passes to `OrderSystem::Update` with the tick's other commands). No registry, no
   clock. Calls that would change the world while it is updating are refused.
9. **State**: the tick and sequence counters, and per agent its brain, period, due tick, state and node runtime and blackboard. `Encode`/`Decode`
   (strict; refused when a brain it names is missing or has another fingerprint), `Publish(registry, name, &world)` and
   `AiWorld::RegisterContributor(name)` for the state hash (named fields, by one walk shared with `Encode`, so the two cannot drift) and runtime
   checkpoints. Brains, settings and the leaf registry are not state. A game that replaces its scene calls `Clear` (agents and both counters).

## Steps

1. `core/AiBrain` with a new suite `test_ai` (registered, README, counts, UPGRADING): the parser and its line errors, the leaf registry.
2. `core/AiWorld`: agents, blackboard arena, the think schedule.
3. The behaviour tree and the state machine, with pinned traces per node type.
4. `AiContext`: spatial grid, random stream, commands; leaf registry re-resolution; brain reload.
5. `Encode`/`Decode`, the hash and checkpoint contributors.
6. The driver: a Runtime slot restored, a replay, a 50,000-tick soak with a pin.
7. ARCHITECTURE 12i, the testing queue rows, the tracker, As built.

## Tests and controls

- Parser: every refusal with the line it names; a fixture brain loads. Control: the same file with the fault moved down a line names the new line.
- Traces: each node type driven by leaves whose answers the test scripts through the blackboard, against strings written by hand. Control: the
  same script on a brain with one node type swapped gives another trace.
- State machine: enter, update, exit order, `AfterTicks`, `Not`, the first transition wins, one a think.
- Schedule: phase, cap order, fairness at 5,000 agents. Control: the fairness check fails on a schedule that serves by id alone.
- Context: nearest and nearby against the grid, a command that moves a unit through `OrderSystem`, its owner's player, a stream per agent that only
  a draw creates.
- State: round trip, truncations and single-byte changes refused or carried exactly, the hash moves with each part of the state, a Runtime slot
  restored bit for bit (control: a Gameplay one is not), a replay reproduced (control: another brain diverges), a 50,000-tick run twice and with the
  entities made backwards (control: a change at one tick is seen), with a pinned fold.

## Owner decisions

See As built; each is in the local testing queue, Section 5.

## Not built

A visual editor; leaves from a plugin or a script (the ABI is untouched); perception, utility scoring and GOAP (later nodes); halt callbacks on an
aborted action; any-state transitions; sub-trees shared between brains; a component or inspector section; scene or gameplay-save persistence;
debugging views (HS9).

## As built

Built on `cloud/bk-ai` from `3446079`, 26 December 2026, GCC 13.3, Linux x64, Release with `-DSUPERSONIC_WERROR=ON`.

### Commits

| Commit | What it is |
|---|---|
| `f928901` | this card |
| `95c5518` | `core/AiBrain` (the parser with line errors, the typed blackboard, the leaf registry), the fixture `guard.aibrain`, the new suite `test_ai` (133 suites) |
| `42999f1` | `core/AiWorld`: agents by stable id, the blackboard arena, the think schedule |
| `ef92a3a` | the behaviour tree and the state machine, traced node by node |
| `026ff4e` | `AiContext`: the spatial grid, a random stream per agent, commands; leaf re-resolution; brain reload |
| `a3120b6` | `Encode`/`Decode`, the state hash and runtime checkpoint contributors |
| `a071545` | a runtime checkpoint and a replay under the driver, and the pinned 50,000-tick run |
| `4f2e71e` | a checkpoint that names a state nobody entered is refused |
| the closing commit | this section, ARCHITECTURE 12i, the queue rows, the tracker row |

### What stands

The design above, points 1 to 9, with no new component, no tick step, no plugin ABI and no file format of an existing asset changed. `test_ai` is 12,255 checks (floor 12,200). The long run's pin is `kAiPin`, `16013081584268420012`, read on GCC 13.3, Linux x64.

### Where it differs from the row and the design

- **No running-node stack.** The row asks for a status array plus a stack of depth 16. The stack is implicit: each composite remembers its running child (design point 5), so nothing can disagree with it. The depth limit of 16 is kept, on the file.
- **The long run compares bytes, not the hash.** Every 500 ticks of the 50,000 the state's bytes and every unit's position to the bit are compared (twice, and with the entities made backwards), then folded into the pin. The hash is the same walk as the bytes, and `test_ai` holds that a byte the bytes carry moves it.
- **The contributor's name is the game's** (`RegisterContributor(name)`), as `FormationStore`'s is, not a fixed `Ai`.
- **A changed brain refuses `Decode`, not the restore.** Design point 9's refusal holds for the bytes. `SaveGame::Restore` checks only that the contributor is registered, so such a checkpoint is restored with no agents and an error in the log. A review found the docs saying the checkpoint was refused.
- **A period remembers where it came from.** An agent added with period 0 takes a reloaded brain's `Period`; one given its own keeps it (the top bit of the encoded period word). A review found the old period kept.

### Seen to fail first, and controls

Each step's cases were run against stubs and failed before the code was written: the brain parser (178 of 323 checks), the schedule (5,131 of 5,526), tree and state machine (100 of 7,737), the leaf context and reload (12 of 7,837), the state bytes and hash (30 of 7,999); the never-entered state rules (3). The driver cases were written after the code they cover and are held by controls instead. Planted defects caught, each then restored:

- the tree: no reactive abort, the cooldown ignored, `AfterTicks` ignored, `Parallel` running finished children again;
- the context and reload: blackboard values not kept on reload, the leaf registry's version ignored, `Add` allowed while updating, every agent drawing from one stream;
- the state: the memos left out of the bytes (62 failures), the due tick written as 0 (47), a brain's fingerprint not checked (33), a part of the state left out of the hash (34);
- the checkpoint: the load doing nothing (4), the tick not restored (1,495), the command count not restored (12).

The suite's own controls: a brain with one node type swapped gives another trace; a schedule that serves by id alone starves an agent; a Gameplay slot does not bring the agents back; a replay of a brain whose `Wait` is one tick longer diverges at tick 60; a scout that stops seeing at tick 25,000 changes the snapshot after it and none before.

### Checks run

`test_ai` under `-Werror` after every step, `bash tools/check.sh docs` green. No other suite's code changed. The full gate is the integration's.

### Owner decisions

Ten, in the second table of section 5 of the [local testing queue](../../2026-12-05-local-testing-queue.md): the leaves (native C++ only, so no ABI minor is taken and 14.22 is free), text assets with no editor, what a leaf may reach (no user pointer), AI kept out of gameplay saves, composites resuming by default, the cap's order, how commands are issued, what a reload keeps, and the package trees.

### Left

MSVC and a second CPU: queue rows BK.HS8.01 and 02. Nothing shows an AI on screen, so no eyes row. Not built: perception, utility scoring, GOAP, a visual editor, plugin or script leaves, halt callbacks, any-state transitions, shared sub-trees, a component or inspector section, persistence in scenes and gameplay saves, debugging views (HS9), a benchmark of thousands of agents (the schedule test runs 5,000 but times nothing).
