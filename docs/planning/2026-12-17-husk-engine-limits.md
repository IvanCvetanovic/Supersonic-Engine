# What the engine kept HUSK from doing, 17 December 2026

*Source document for Wave 6. Written by the agent that builds HUSK (the owner's RTS game) and handed to the engine
planning session by the owner on 19 December 2026, kept here verbatim so the plan can quote it. It was checked in the
source of engine commit `1a05128` (Penumbra's pin), which is OLDER than the engine's tip: every claim is re-checked
against the tip in [items-wave-6.md](2026-11-27-plan/items-wave-6.md) before anything is built, and some are already
done by Waves 0 to 3.*

For the owner to decide what is worth building into Supersonic. HUSK changed nothing in
`engine/`. Everything here was checked in the source of engine commit `1a05128`, so look again
after the next engine update. "Read" means found in the code; "measured" means it was seen to
happen. The list of 14 December (`2026-12-14-engine-asks.md`) still holds; what matters most
from it is repeated here, with what this round added.

## Worth doing first

The first four change what the player sees the most; the fifth is for weaker computers.

### 1. More animated units at once
- **Wanted:** battles of 200 and more, every unit moving.
- **Missing:** the engine poses 1024 joints a frame (`kMaxPaletteMatrices`,
  `renderer/VulkanRenderer.hpp:389`) and counts units that are off the screen.
- **Instead:** models are kept to few joints, and when the joints run short the fallen sink into
  the ground early (`HuskArt.cpp`, `kJointBudget`).
- **The player sees:** stiffer models than StarCraft 2's, bodies that vanish sooner, and, past
  about 230 units, some that stand frozen (measured on 14 December).
- **Smallest change:** skip units outside the view when gathering, then raise the number to 8192.
- **Importance:** high.

### 2. Shadows further from the camera
- **Wanted:** shadows on the whole screen at every zoom.
- **Missing:** the distance is fixed at 60. `ShadowCascades::Build` takes one
  (`renderer/ShadowCascades.hpp:68`), but the renderer calls it without
  (`renderer/VulkanRenderer.cpp:1755`) and `RenderSettings` has no such field.
- **Instead:** soft dark discs under the units, faded in from camera distance 46.
- **The player sees:** when zoomed out, cliffs, trees and buildings lose their shadows and the
  picture goes flat.
- **Smallest change:** a `shadowDistance` in `RenderSettings`, handed to `Build`.
- **Importance:** high, and the cheapest item on this list.

### 3. Contact shade (ambient occlusion) and colour grading
- **Wanted:** the dark creases and the strong mood per map that give StarCraft 2 its look.
- **Missing:** after the scene there is bloom, exposure and one tone curve. No ambient occlusion
  pass, no grading, no vignette. The scene's depth is not available to a shader (read).
- **Instead:** shade is painted into textures and vertex colours, and each map's mood is made
  with its lights and fog colour alone.
- **The player sees:** units and props that look placed on the ground rather than standing in it.
- **Smallest change:** grading first (a lookup table or lift, gamma, gain in
  `bloom_composite.frag`). Ambient occlusion needs the depth as a texture.
- **Importance:** high.

### 4. A game's own surface shaders
- **Wanted:** flowing water and lava, a hologram for a building being placed, a dissolve for the
  dying, shields, fog of war that darkens each surface.
- **Missing:** every surface goes through the one `shader.frag`. A material cannot name another.
- **Instead:** the fog of war is a dark sheet stretched in front of the camera, and water is a
  flat glossy surface with a ripple texture.
- **The player sees:** water without depth or foam, and fog that darkens by place on the screen
  and so cannot also drain the colour of what it covers.
- **Smallest change:** an optional fragment shader per material, with time and a few numbers.
- **Importance:** high if water, shields and dissolves are wanted; it would also serve number 3's grading of fog.

### 5. Two costs that hit weaker computers
Both measured on this PC, on the R9700 and on the processor's own small graphics chip.
- **A changing HUD picture stops the graphics card.** `UIImageStore::Update`
  (`renderer/UIImageStore.cpp:66`) waits three times for it to finish everything. HUSK redraws the
  minimap's fog at most once a second because of it, so it can lag by a second; each time costs
  4 to 11 ms on the R9700 and 340 ms on the small chip. Smallest change: record the copy in the
  frame's own commands, with a staging buffer per frame in flight.
- **One number sizes every shadow map** (`core/GameRuntime.hpp:135`), for the sun and for lamps.
  On the small chip a frame took 172 ms at 3072 and 52 ms at 1024. HUSK has a graphics setting
  for it that needs a restart. Smallest change: a second number for the lamps' maps, and both
  changeable while running.
- **Importance:** high for weak computers, low for strong ones.

## Useful

| What | Missing today | What HUSK does, and what it costs | Smallest change |
|---|---|---|---|
| Decals on the ground | transparent things sort by distance first; `sortKey` only breaks exact ties (`RenderSystem.cpp:159`) | rings, scorch marks and cracks are built into meshes that follow the ground; they cannot lie over cliffs or units | a "draw on the ground, before other transparent things" flag, later real projected decals |
| Soft smoke and fire | no depth to read in a shader | smoke shows a hard line where it meets the ground | the depth texture of number 3 |
| A particle system for effects | emitters make small lit cubes at a steady rate: no texture, no burst, no additive blending (`Components.hpp:1885`) | HUSK has its own, rebuilt on the CPU every frame in five draws. It works well; the cost is game code the next game must write again | textures, bursts, unlit and additive modes |
| A glow texture | glow is one colour per material section (`Components.hpp:947`) | glowing parts are separate pieces of the model, which means more draws | an emissive map |
| A weapon or light fixed to a bone | nothing gives the place of a joint (read) | muzzle flashes start at a height by unit type, not at the barrel | a function that returns a joint's world transform |
| Aiming while walking | one clip per unit, cross-faded; no layers, and no way to turn a single joint (`Components.hpp:1669`) | a turret is aimed by stopping a clip of one full turn at the right angle, so wheels and tracks do not turn; soldiers turn as a whole body | a short list of joint rotations applied on top of the clip |
| Several soils blended on the ground | one set of textures and one scale per material (`Components.hpp:680`, `:1017`) | each map is painted into one 4096 x 4096 image at load: softer ground when zoomed in, most on the large maps | a detail texture with its own scale; better, four soils and a weight map |
| Mist that lies in hollows | fog knows distance, not height (`shader.frag:1028`) | large soft sheets over the ground, kept thin because they grey high and low ground alike | a base height and falloff beside `fogDensity` |
| Lower detail at a distance | no levels of detail | every unit is drawn in full however small it is on the screen, so models are kept simple | a second mesh with a switch distance |
| Holding the pointer in the window | only normal, hidden and locked (`Input.hpp:202`) | scrolling at the screen's edge loses the pointer to a second monitor in a window | a `Confined` mode (GLFW has it) |
| Many copies of one prop | only single-section models in a row are drawn together | scenery is merged into tiles when a map loads, 0.3 to 0.5 s | instancing per section |
| Shadows for more lamps | 2 point and 2 spot lights cast shadows (`PointShadow.hpp:32`, `SpotLight.hpp:25`) | lamps at night light through walls | a larger, settable number |

## Sound

| What | Missing today | What HUSK does |
|---|---|---|
| Volume groups, and music that steps back for speech | every sound is on its own; nothing named a bus, ducking or a limiter was found | all of it is in `HuskAudio.cpp`, voice by voice |
| A limiter | the mixer cuts off at full scale (`AudioMixer.hpp`) | HUSK guesses the sum and turns the effects down together, so battles are a little quieter than they need be. Measured: 33 samples were cut in a test battle before, none now |
| Muffling and echo | no filters or reverb | none: a fight far away sounds like a quiet one close by |
| Streaming of long music | a clip is loaded whole | every piece of music is held in memory unpacked |

## Interface

| What | Missing today | What HUSK does |
|---|---|---|
| Pictures that stay sharp when small | HUD images have no smaller versions of themselves (`UIImageStore.cpp`) | HUSK shrinks every icon itself for the screen's size (`HuskPaint.cpp`) |
| Order within a layer | shapes, then images, then panels, then buttons | everything is spread over many numbered layers |
| A filled square on the ground | world shapes are ring, disc and line (`Components.hpp:2099`) | the build grid is thin lines instead of tinted squares (seen) |
| World shapes behind buildings | they are drawn over the finished picture, with no depth test (`UISystem.cpp:505`) | grid lines cross the fronts of near buildings (seen) |
| The width of a text | only the drawing code can measure one | HUSK has a table of letter widths; accented letters and other fonts would come out wrong, which matters for translations |
| A talking 3D portrait | a model cannot be drawn into a HUD rectangle | still pictures |
| Pausing | animations run by themselves; there is no time scale | the shell stops and restarts each animation by hand |

Small ones that cost the player nothing today: images cannot fill the screen as panels can, the
HUD cannot be hidden with one flag, a new animation clip always starts at zero, `order` is not
respected within a HUD layer, and the function keys have no names in `Key`.

## Not the engine

These look like engine limits and are the game's own, so there is nothing to decide about the
engine here.

- A mission file cannot place a landmark, so the stone door is placed by the mission's title.
- The stone door does not open: it is one still model.
