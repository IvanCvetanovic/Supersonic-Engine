# Detailed plan, 27 November 2026: the detail files

The overview is [2026-11-27-detailed-plan.md](../2026-11-27-detailed-plan.md), the status table is [2026-11-27-plan-tracker.md](../2026-11-27-plan-tracker.md). This directory holds what the overview refers to by id. It was one 1.8 MB file when it was generated; it is split here because GitHub does not render a file that size and nobody reads one. Nothing in it was changed by the split.

## Design cards, Waves 0 to 2

Each card was written from the engine code by one agent and attacked by a second, then revised. Weeks are guesses (person-weeks of one developer with an AI assistant). `UPG` is whether a game could notice the change: yes, additive or no.

| Id | Title | Wave | Weeks | UPG | Depends on |
|---|---|---|---|---|---|
| [E0](cards/E0.md) | Reconcile the two engine lines (main and friction-fixed-tangent) | 0 | 1.5-3.5 | yes | none |
| [S7](cards/S7.md) | Time control: pause, scale, hit-stop, world hold, unscaled time (a pacing dial that never changes what a tick does) | 0 | 2-3.5 | yes | E0 |
| [S8](cards/S8.md) | Deterministic RNG service, the particle RNG hazard, and the remaining legs of the determinism proof | 0 | 2-3.4 | yes | E0 |
| [X2](cards/X2.md) | Stable entity ids and references | 0 | 3-4.5 | yes | E0 |
| [S6](cards/S6.md) | Identity, groups, lookup by name or tag, and signals for scripts | 0 | 3-4.5 | additive | X2, S4 |
| [S4](cards/S4.md) | Native seam and script API breadth (plugin ABI) | 0 | 3-4.5 | yes | X2 |
| [S22a](cards/S22a.md) | Debug-draw emission of colliders, joints and contacts | 0 | 2.7-3.5 | additive | E0, F8, F13 |
| [S28](cards/S28.md) | Performance guardrails: speed suite, GPU pass timers, capture labels, physics statistics | 0 | 3.8-6.5 | additive | E0, F8 |
| [F8](cards/F8.md) | GPU-pass test harness | 0 | 1.8-3.2 | additive | E0 |
| [F13](cards/F13.md) | Fixture suite: scenes that exercise what AllPasses and MainScene do not, with md5 baselines | 0 | 1.6-2.6 | no | E0, F8 |
| [S9](cards/S9.md) | Window, cursor confinement, present mode and frame limiter | 0 | 2.2-3.9 | yes | E0 |
| [F3](cards/F3.md) | Trusted shader build path | 0 | 2.4-4.1 | additive | E0 |
| [HU17](cards/HU17.md) | Headless run and an extractable fixed-step driver (no window, device or audio) | 0 | 5-6 | yes | E0, S7 |
| [S1](cards/S1.md) | Physics filtering, triggers and collision events | 1 | 3-4.5 | yes | E0, S32, S4, X2 |
| [S32](cards/S32.md) | Physics project settings | 1 | 2-3 | additive | E0, S7 |
| [S3](cards/S3.md) | Query layer: exact shapes, multi-hit rays, overlap by shape, point queries | 1 | 3.5-5.5 | yes | E0 |
| [X1](cards/X1.md) | Shape casts: sphere, capsule and box sweeps against every collider kind | 1 | 4-6 | yes | E0, S3 |
| [S2](cards/S2.md) | Character controller and platformer physics (2D and 3D) | 1 | 8.3-10.5 | additive | E0, S1, S3, S4, X1 |
| [S35](cards/S35.md) | Tilemap collision, one-way and moving platforms, tile import | 1 | 5.9-10 | additive | E0, S3, S2, X1 |
| [S5](cards/S5.md) | Entity lifecycle: tree prefabs, subtree destroy, activation, gated pooling | 1 | 4.8-7.8 | yes | E0, X2, S4 |
| [S22b](cards/S22b.md) | Collider and trigger gizmos, 2D collider editing, collider picking | 1 | 2.5-3.9 | yes | S22a |
| [S10](cards/S10.md) | Audio voice, spatial and listener core | 2 | 4.4-7.5 | yes | E0 |
| [S11](cards/S11.md) | Gameplay audio API, transport and formats | 2 | 5.5-11 | yes | S10, S4 |
| [S13](cards/S13.md) | UI layout and presentation | 2 | 6.7-10.5 | yes | E0 |
| [S14](cards/S14.md) | UI widgets and integration | 2 | 6.1-9.8 | yes | S13, S4, E0 |
| [S12](cards/S12.md) | Gamepad and input processing: four stable pad slots, per-pad bindings, stick processing, an input map asset, rebinding, rumble | 2 | 7.8-12.1 | yes | E0, S4 |

## Item-level entries, Waves 3 to 5 and lane T

| Id | Title | Where | Weeks | UPG | Depends on |
|---|---|---|---|---|---|
| [S15](items-wave-3.md) | 2D rendering basics (layers, y-sort, batching, nine-slice, pixel-art import) | Wave 3 | 3.4-7.4 | additive | none |
| [S16](items-wave-3.md) | 2D camera (follow, dead zone, look-ahead, bounds, shake) | Wave 3 | 4.3-7.7 | additive | X2, S4 |
| [S17](items-wave-3.md) | Hierarchy hints and interpolation residual | Wave 3 | 1.8-3.8 | additive | none |
| [S18](items-wave-3.md) | Animation gameplay set (sockets, tween and easing, animation events) | Wave 3 | 4.7-8.3 | additive | S4, S6 |
| [S27](items-wave-3.md) | Feedback and juice (effect lifecycle, variation, emitter control) | Wave 3 | 2.7-6 | additive | E0, S4, S5, S8, S11, S18, X2, X6 |
| [X6](cards/X6.md) | Emitter shapes, bursts, play control | Wave 3 | 1.7-3.7 | additive | E0, S4, S8, F13 |
| [S21](items-wave-3.md) | Post-stack, HDR, bloom, anti-aliasing, IBL | Wave 3 | 6.8-13.7 | additive | E0, F3, F8, F13, S28 |
| [S19](items-wave-4.md) | Scene switching with persistent state | Wave 4 | 2-4.5 | additive | S4, HU17 |
| [X4](items-wave-4.md) | Async and additive scene loading | Wave 4 | 3-6.5 | additive | S19, S31 |
| [S20](items-wave-4.md) | Save-game and player settings | Wave 4 | 3.5-6.5 | additive | S19, X2, S10, S12 |
| [S31](items-wave-4.md) | Asset hot reload | Wave 4 | 2-4 | additive | E0 |
| [S23](items-wave-4.md) | Editor placement tools (snapping, pivots, navigation) | Wave 4 | 4-7.5 | no | none |
| [S24](items-wave-5.md) | Navigation (A*, path smoothing) | Wave 5 | 1.5-3 | additive | none |
| [S25](cards/S25.md) | Terrain (heightmap asset) | Wave 5 | 3-5.5 | additive | none |
| [S26](items-wave-5.md) | Networking (network time, input buffering, transport, bad-link simulation) | Wave 5 | 8-13 | additive | E0, S7, S8, S12, HU17 |
| [S29](items-lane-t.md) | Console, logging, assertions | Lane T (any time) | 2.7-4.9 | additive | E0, S4 |
| [S30](items-lane-t.md) | Hot reload of gameplay code | Lane T (any time) | 3.6-5.7 | yes | E0, S4 |
| [S33](items-lane-t.md) | Export (command line and CI) and third-party notices | Lane T (any time) | 2-3.5 | additive | E0, X5 |
| [X5](items-lane-t.md) | Export presets | Lane T (any time) | 1.5-2.5 | additive | E0 |
| [S34](items-lane-t.md) | Audio debugging and profiling | Lane T (any time) | 1.5-3.5 | additive | E0, S10, S11 |

## Item-level entries, Wave 6 (HUSK asks)

**Planned on 19 December 2026 and built in the cloud on 24 December, every item but HK4 and HK16; none is verified on the owner's machines yet** (the [tracker](../2026-11-27-plan-tracker.md) has each one's status, and each card says what it did not build). The source is [the HUSK document](../2026-12-17-husk-engine-limits.md), what the agent that builds HUSK says the engine kept it from doing; every claim of it is in the 40-row ledger of [items-wave-6.md](items-wave-6.md) with its status at engine commit `9be84c5` (some are already done by Waves 0 to 3). This is not Lane T, which older plan data calls "wave 6". Eighteen items are scheduled for 35.3-62.3 person-weeks (41.1-72.8 with the optional stages; S21's 6.8-13.7 are not counted); HK16 is not scheduled. The weeks are not in the detailed plan's roll-up for Waves 0 to 5. Nothing in it needs a script ABI minor. Two shader batches were planned and one is optional. Both planned ones have landed (W6-2, with S21's group B and HK6 stage A, on 29 December 2026).

| Id | Title | Where | Weeks | UPG | Depends on |
|---|---|---|---|---|---|
| [HK1](cards/HK1.md) | Crowd-scale skinning: a loud, settable, larger joint palette, visible units first | Wave 6 (HUSK asks) | 1.5-3 | additive | none |
| [HK2](cards/HK2.md) | Animation control: clip start phase, a joint's world transform, per-joint rotation overrides | Wave 6 (HUSK asks) | 2-4 | additive | none |
| [HK3](cards/HK3.md) | Level of detail: a second mesh with a switch distance | Wave 6 (HUSK asks) | 2-4 | additive | none (step 4: HK1) |
| [HK4](items-wave-6.md) | Many copies of one prop: batching across entities (opt-in) | Wave 6 (HUSK asks) | 0.8-2 | additive | none (after HK3) |
| [HK5](cards/HK5.md) | Shadow settings: distance, split lambda, per-kind sizes, runtime resize | Wave 6 (HUSK asks) | 2.5-4.5 | additive | none |
| [HK6](cards/HK6.md) | Post: parametric colour grade, scene depth as a texture, ambient occlusion | Wave 6 (HUSK asks) | 4-7 (A 1.8-3.2, B 2.2-3.8); C +2.5-4.5, not scheduled | additive | S21, F8, F13, S28 |
| [HK7](cards/HK7.md) | Height fog | Wave 6 (HUSK asks) | 0.8-1.5 | additive | F3, F13 |
| [HK8](cards/HK8.md) | More shadow-casting lamps: a settable budget, then more than 2 and 2 | Wave 6 (HUSK asks) | 2.5-4.5 | additive | HK5 |
| [HK9](cards/HK9.md) | A game's own surface shaders: a material names its fragment shader | Wave 6 (HUSK asks) | 3-5 (A); B +1.5-3 | additive | F13, S28, F3 |
| [HK10](cards/HK10.md) | Decals: a ground-bias flag now, projected decals later | Wave 6 (HUSK asks) | 0.7-1.2 (A); B +0.8-1.5 | additive | S15; B: HK9, HK6 |
| [HK11](cards/HK11.md) | Blended soils on a ground mesh | Wave 6 (HUSK asks) | 2-3 | additive | F13, F3 |
| [HK12](cards/HK12.md) | An emissive map | Wave 6 (HUSK asks) | 1-1.5 | additive | F13 |
| [HK13](cards/HK13.md) | Update a HUD image without stopping the GPU; HUD image mips | Wave 6 (HUSK asks) | 1.5-2.5 | additive | none |
| [HK14](cards/HK14.md) | Particles: textured, additive, unlit, and (after HK6) soft | Wave 6 (HUSK asks) | 2-3.5 (+0.5-1 soft) | additive | X6, S15, S31; after HK10 A and HK9 step 4; soft step: HK6 B |
| [HK15](cards/HK15.md) | The interface list: hide flag, fill images, text measurement, filled world quad, order within a layer | Wave 6 (HUSK asks) | 2-3.5 | additive | none |
| [HK16](items-wave-6.md) | Render a model into a HUD rectangle (NOT NOW) | Wave 6 (HUSK asks), not scheduled | 3-5.5 if built | additive | HP2, F8, F13, HK13 |
| [HK17](cards/HK17.md) | Music that steps back for speech, and a limiter that does not cut | Wave 6 (HUSK asks) | 1.5-2.5 | additive | none |
| [HK18](cards/HK18.md) | Muffling and echo | Wave 6 (HUSK asks) | 2.5-4.1 | additive | none |
| [HK19](cards/HK19.md) | Streaming of long music | Wave 6 (HUSK asks) | 3-5 | additive | none |

## Other

- [hidden-rows.md](hidden-rows.md): 58 costed entries for capabilities the first analysis could not see (strategy, shooter, universal), and the options for an embedded scripting language.
- [parallel-simulation.md](parallel-simulation.md): the research item, a measurement before any threading of the simulation.
