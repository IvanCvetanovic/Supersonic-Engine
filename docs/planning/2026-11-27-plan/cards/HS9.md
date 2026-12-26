# HS9: AI debugging and visual logger

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HS9:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 1.5-3 person-weeks (guess, the row's) | depends on: HS8, S22a, S29 (all built) | UPGRADING entry: additive (the row says none unless a menu changes; two menu entries and a `--debug-draw` word are added)

**Built today (checked against the code at `bef85a6`)**
- HS8's runtime: `AiWorld` (`src/core/AiWorld.hpp`) holds the agents by stable id, their blackboards (12-byte cells, one arena a brain) and node runtime. `think` is at `AiWorld.cpp:432`, `tickNode` (one node's turn; the node status array) at `:472`, `stepStates` at `:546`, `AiContext::Issue` at `:190`. It can be asked for `Status`, `NodeStatus`, `StateName` and blackboard values; it cannot be asked for a brain's nodes, and it keeps no history. `AiWorld::Publish` puts a world in the registry context for the state hash; nothing lists the published worlds.
- S22a's emission: `DebugDraw::Emit` (`DebugDraw.cpp:678`) writes into `WorldShapes` once a frame, after the second transform pass (`SupersonicApp.cpp:2342`), when a `DebugDrawSettings` switch is on. The switches are `--debug-draw` (`LaunchOptions.cpp:355`) and the View > Debug Draw menu (`EditorLayer.cpp:800`); the `[DebugDraw]` block counts lines.
- S29: `SUPERSONIC_LOG_*` with categories, the ring buffer and the Console panel.
- World-anchored text: `UITextComponent` with `worldSpace` (`UISystem::Render`, called at `EditorLayer.cpp:588` for a game and `:1286` for the editor viewport). There is no way to draw such text without an entity, and every entity is folded into the state hash (`StateHash.cpp:524` walks the entity storage).
- The unit side: `NavAgentComponent::State` (velocity, heading, goal, target, path, cursor); the crowd's wanted velocity lives in `CrowdStore` (`CrowdAvoidance.hpp:75`), which has no accessor for it. No perception system exists.
- A replay's checkpoint `N` is the world after `N` ticks (`RecordingSession::Step`), and `SimulationClock::runTick` is incremented before the `layers` step, so a think during the k-th tick is read with `runTick` k.

**Design**

1. **`core/AiTrace.hpp/.cpp`**: the ring buffers. `AiTraceThink` is one think of one agent: the AI world's tick, the run tick, the brain, the answer, the state, the steps in order (a tree node entered with its status, a running child abandoned, a transition tried, a state's enter, update and exit), the blackboard changes (marked "written by the think" or "set between thinks") and the commands issued. `AiTrace` keeps a ring of them per watched stable id (240 by default, 65,536 at most, 1,024 agents at most). The world fills one scratch record and `Commit` swaps it into the ring, so the buffers circulate and no pointer into a ring is ever held while a leaf runs.
2. **The world records, and nothing reads the record back.** `AiWorld` owns an `AiTrace` (`Trace()`), so no pointer can dangle. In `think`, only a watched agent gets a record; a node, hook or command is appended where it happens. Nothing of the trace is in `Encode`, the state hash or a checkpoint. `Clear` and a successful `Decode` empty the thinks and keep the watches (a restore starts the history over); replacing a brain forgets the thinks of its agents (their node numbers meant the old file).
3. **Zero allocation when off**: with no watch, a think costs one branch on an empty vector; with watches, an unwatched agent costs a binary search. No buffer exists until a watch does.
4. **The read side**: `AiWorld::Inspect(id, AiAgentView&)`, `BrainData`, `BrainName` and the static `Published(registry)`.
5. **`core/AiDebug.hpp/.cpp`**: `Describe` (the agent's tree with each node's status, or its states, and its blackboard), `Dump` (every watched agent's thinks as text, each with `tick` and `run`), `WriteDump` (through `AtomicFile`, logged under the `Ai` category), `Emit` (lines) and `CollectLabels` (world points and text).
6. **The overlay** draws the watched agents, or every agent of the published worlds when none is watched anywhere (so `--debug-draw ai` alone shows something). Per agent: a cross; the NavAgent's way (to the target, or along the rest of its path) and a ring where it ends; a line to each entity a blackboard `Id` names; a cross at each blackboard `Vec3` that differs from its default; a velocity arrow (half a second of travel) and, when the game gives its `CrowdStore`, a second one for what the unit wanted; and a perception cone when the brain has a `Float` key named `perception.range` (and optionally `perception.angle`, the whole angle in degrees), aimed along the unit's heading. The plane (XZ by default), the key names and the crowd are `AiDebugSettings` in the registry context. Read-only: a const registry, no pool created, no random number.
7. **Labels** ("name brain: state or running node, status") are drawn over the picture with ImGui from the value list, for watched agents only. They are NOT `UITextComponent` entities: an entity is in the state hash, and the trace must not move it.
8. **S22a reused**: `DebugDrawSettings::ai` (and `aiLines`, a palette entry, the "AI lines" row), `--debug-draw ai` (part of `all`), View > Debug Draw > AI.
9. **The panel** (`editor/AiDebugPanel`, Window > AI Debugger): worlds, agents with a "trace" box, the selected agent's tree or states and blackboard, its recent thinks, and "write to file". Read-only apart from the watches, which are not state. Selecting an entity in the hierarchy that is an agent selects it.

**Steps**
1. This card (commit alone).
2. `core/AiTrace`, the recording hooks and the read side in `AiWorld`; new suite `tests/test_aidebug.cpp` (`add_engine_test`, counts, README row).
3. `AiDebug`'s text: `Describe`, `Dump`, `WriteDump`.
4. The overlay, the labels, the `CrowdStore` accessors, `DebugDrawSettings::ai` and `--debug-draw ai`.
5. The editor panel, the menu entries and the labels on screen.
6. The determinism cases: a run with everything on against one with it off, a replay under the driver with tracing on, the allocation count.
7. ARCHITECTURE 12j, UPGRADING, queue rows, tracker, `## As built`.

**Tests and controls**
- Traces written by hand: a tree's steps with a reactive abort and blackboard changes from both sides; a state machine's transitions taken, refused and too early; commands; a ring that wraps keeps the newest; a brain replaced forgets; `Decode` and `Clear` empty the thinks and keep the watch; an unwatched agent has none. **Control**: the same script on another brain gives another trace.
- Text: `Describe` and `Dump` against expected strings; the file written equals `Dump`; **control**: a path that cannot be written is refused with a log line.
- Overlay: the lines of each item at their points (vertex positions, colours), the cone's edges at the stated angle, nothing for a switched-off agent, watched-or-all. **Control**: each item removed takes its lines away.
- Determinism: state hash and AI bytes equal tick for tick with everything on and off (overlay, labels, `Describe`, dump every tick). **Controls**: one blackboard value changed at one tick is seen; a label made as a `UITextComponent` entity moves the hash. A recorded run replays with tracing on; **control**: another brain diverges.
- Allocations: none in an `Update` with no watch, after warm-up; **control**: the first think of a watched agent allocates.
- Panel: a headless ImGui frame; it draws more with an agent selected, writes nothing into the registry (hash and storages equal).

**Owner decisions** (simplest choice that does not close the other door; each in the [local testing queue](../../2026-12-05-local-testing-queue.md), section 5)
- The editor panel is in the first cut (the row's open question), read-only: no breakpoints, stepping or editing values.
- Labels are drawn over the picture, not as `UITextComponent` entities.
- The overlay shows the watched agents, or all when none is watched; labels only for watched ones.
- The perception cone comes from blackboard keys (`perception.range`, `perception.angle`), since no perception system exists.
- No launch option to dump a trace: a game calls `AiDebug::WriteDump`, or the panel does.
- A restore (`Decode`) or `Clear` empties the history.

**Not built**: breakpoints or stepping, editing values from the panel, a launch option for the dump, recording agents that do not think (cap, period, switched off: they show as gaps), perception, a timeline view.
