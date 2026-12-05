# Contributing

Thanks for looking. This is a solo project that is meant to be readable, so the
bar for a change is less "does it work" than "will the next person understand
why it is like that".

## Before you start

- **Build and run the tests first.** `ctest --test-dir build -C Debug` should be
  seventy-nine green suites before you change anything (plus `test_shaderlock`, which needs
  only CMake, and `test_reporttext`, which is green, or Skipped when there is no JDK; see
  [AGENTS.md](AGENTS.md)). The two
  labelled `device` (`test_device` and `test_gpupass`) are Skipped, not green, where there is no
  Vulkan device or window. If it is not, that is the bug worth reporting.
- **Install the Vulkan SDK.** Without the validation layers, invalid Vulkan
  usage does not produce an error — it produces an access violation, or nothing
  at all until the code runs on someone else's driver. Two showstopper bugs
  survived six commits in this repository for exactly that reason. See
  [AGENTS.md](AGENTS.md).

## What a change should carry

**A test, if the bug could come back.** Every suite in `tests/` exists because
something actually broke; the header comment on each one says what. A fix
without a test that fails before it is a fix that gets undone.

**A reason, in the code.** Comments here explain *why*, not *what* — the
constraint, the alternative that was rejected, the failure that motivated the
line. `// increment i` is noise; `// Cull against the LIGHT's frustum, not the
camera's: an object behind the viewer can still cast into view` is the reason
the next person does not "simplify" it.

**An [UPGRADING.md](UPGRADING.md) entry, if a game could notice.** The engine may
make breaking changes when they make it better, and the games that build against it
are upgraded by hand. The entry goes in the same commit as the change: what the game
will see, what it has to do, and which of its tests are expected to move. A
breaking change with no entry is the one thing that policy does not allow.

**Zero warnings.** MSVC builds at `/W4`, GCC and Clang at `-Wall -Wextra
-Wpedantic`. Vendored code under `third_party/` is excluded from that; the
project's own code never is.

## Things that are easy to get wrong here

- **Shaders.** CMake regenerates the `.spv` blobs only when it finds `glslc`.
  Without it, your GLSL edit is silently ignored and the committed blob is used
  instead. The committed blobs are the output of ONE compiler, the SDK named in
  `assets/shaders/compiler.pin`: with `assets/shaders/shaders.lock` populated, a
  `glslc` that is not that one writes into the build tree and not into `assets/shaders`,
  and says so. A cloud session never commits a `.spv`: it writes the GLSL, a handoff
  (`docs/handoffs/shaders/TEMPLATE.md`) and `bash tools/shaders.sh plan`'s lists, and
  the owner's PC builds the blobs and the lock with the pinned compiler, source and
  blobs landing together. `bash tools/shaders.sh status` says which blobs are stale
  with no compiler at all; `--strict` is the gate before a game bumps its pin.
- **The uniform buffer layout.** `UniformBufferObject` is declared in
  `VulkanPipeline.hpp` and, on the GLSL side, in exactly one place:
  `assets/shaders/scene_ubo.glsl`, which every shader that needs it includes.
  Those two move together, or the shaders read the buffer at the wrong offsets
  — which produces wrong lighting, not an error.

  It used to be written out by hand in three shaders, and two of them had
  already drifted: both declared `Light` as three `vec4` against the four C++
  writes, which under std140 put `lights[]` at offset 464 with a 48-byte stride
  where C++ writes 608 with 64. It was inert only by luck — the two that had
  drifted read nothing but `view` and `proj`, which sit at offsets 0 and 64 and
  are correct in every version of the block. A uniform block mismatch is not a
  validation error. It is just wrong numbers.
- **Frame ordering.** `SupersonicApp::Run` owns the order of the frame and is commented where it is
  load-bearing; the tick itself is `SimulationDriver::Simulate`, and a change that has to say where in it
  acts names the step (`input-phase`, `tracker`, ...: the table in ARCHITECTURE.md 8f), never a line number.
  Run and `SimulationDriver::RunFrame` (the headless frame) are two statements of one order, and a
  source-text case in `tests/test_simdriver.cpp` fails when they disagree. The offscreen target may only be recreated at the top of the
  frame, and world transforms are resolved twice on purpose.
- **Serialization.** A component that is not written by `SceneSerializer` is
  silently destroyed by Play/Stop and by undo. If you add a component with
  authored data, add it to the serializer and to `test_undo` in the same change.
- **Activation.** Anything that simulates or draws entities tests
  `Activation::IsActive` (ARCHITECTURE.md 3d): an entity that is switched off, or
  hangs under one that is, is absent to it - skipped, or reacted to where a skip
  would leave something running (a sounding voice), and never one of the systems
  that must see it (the transform pass, the hash, the scene writer). Read
  `Activation::Any(registry)` ONCE before the loop, not per entity. A system added
  without the test is caught only by the next person who switches something off,
  by a body that still collides or a quad that is still drawn; `test_activation`
  holds a census, and `tools/verify-activation.sh` holds the picture.

## Style

Four spaces, no tabs, `PascalCase` for types and public methods, `camelCase`
for locals and private members, `m_` prefix on member variables, `k` prefix on
compile-time constants. Match the file you are editing; it is more important
that a file be internally consistent than that it match a rule.

## Commits and pull requests

Write the commit message for someone reading `git log` in a year: what changed,
and what was wrong before. CI is set to manual dispatch to conserve Actions minutes; run it from the
Actions tab before opening a PR. It builds on Windows and Linux and runs the suites on
both, so a pull request that goes red there will not be merged until it is
green.

## Licence

Contributions are accepted under the [MIT licence](LICENSE) that covers the
rest of the project.
