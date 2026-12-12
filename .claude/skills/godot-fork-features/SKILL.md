---
name: godot-fork-features
description: Reference for every capability the custom Godot fork (AxelStrem/godot, built from the local-development branch) adds on top of upstream Godot - what each feature does, the classes, properties, methods, annotations and project settings it adds, and how to use them from GDScript. Load it before using, changing, rebasing or documenting any engine capability that upstream Godot does not have, before writing game code that relies on the fork, and before adding a new feature to the fork (so nothing is built twice).
---

# Godot fork features

The owner's fork of Godot carries small engine additions the owner's games (chiefly Black Spores)
need and upstream does not have. Each one lives on its own branch off `master` - `feature-<name>`
for features, `hotfix-<name>` for fixes - and the games are built from `local-development`,
which is `master` with the ready branches merged in.

This file describes what each addition does and how to use it. Everything here is also reachable
from script: a property shown as `name` has `set_name()`/`get_name()` (or `is_name()`) too.

**Is it in the game?** "In" below means present in `local-development` as of 2026-12-03. The
authoritative answer is the project's `branches.ps1`, which reports per branch whether it is
merged and whether its tip has moved on since. A feature that is "not merged" exists only on
its branch: code built from `local-development` does not have it.

**Where it came from.** Many branches are thousands of commits behind `master`. To see a
feature's own changes, diff against the merge base: `git diff $(git merge-base master <branch>) <branch>`.
Branches marked *origin* exist only as `origin/<branch>`.

Sections: [Lights](#lights) - [Audio](#audio) - [Images, noise, textures](#images-noise-and-textures) -
[Meshes, materials, text](#meshes-materials-and-text) - [Scenes and scripting](#scenes-and-scripting) -
[Editor, import, project](#editor-import-and-project) - [Game modules](#game-modules) -
[Fixes](#fixes-nothing-to-use) - [Keeping this file current](#keeping-this-file-current)

---

## Lights

All three extend upstream's `AreaLight3D`. Each property also has a `RenderingServer` call for
use with raw light RIDs: `light_area_set_spread_angle(light, angle)`,
`light_area_set_spread_attenuation(light, attenuation)`, `light_area_set_spread_bleed(light, bleed)`,
`light_area_set_use_node_scale(light, enable)`, `light_area_set_line_mode(light, enable)`.

### Area light cone - `feature-area-light-cone` (*origin*, in)

An area light normally lights the whole hemisphere in front of it. This limits it to a beam in front
of the rectangle - a frustum that starts at the rectangle's edges and widens with distance - with a
soft edge. Spotlight-like panels, windows casting a shaft of light.

| property | type | default | meaning |
| --- | --- | --- | --- |
| `area_spread_angle` | float, degrees 0-180 | `180.0` | Full opening angle of the beam (each side leans out by half of it). `180` is upstream behaviour: no limit. |
| `area_spread_attenuation` | float (exp-easing) | `1.0` | Shape of the fade across the beam: at relative distance `t` from the rectangle's footprint (0) to the beam's edge (1), light is `mix(bleed, 1, 1 - t ^ attenuation)`. |
| `area_spread_bleed` | float 0-1 | `0.0` | Light left outside the beam. `0` cuts it off; `0.2` keeps 20% outside, and inside it fades from full down to 20%. |

Not applied in line mode.

```gdscript
var light := AreaLight3D.new()
light.area_spread_angle = 35.0
light.area_spread_attenuation = 2.0
light.area_spread_bleed = 0.05
```

### Area light size from the node's scale - `feature-area-light-scale` (*origin*, in)

| property | type | default |
| --- | --- | --- |
| `area_use_node_scale` | bool | `false` |

When `true`, the light's emitting rectangle follows the node's scale (so it can be sized with the
scale gizmo, or animated), instead of being fixed by `area_size` alone with scale ignored. Setting it
also toggles `Node3D.disable_scale` accordingly.

### Line light - `feature-line-light` (*origin*, in)

| property | type | default |
| --- | --- | --- |
| `area_line_mode` | bool | `false` |

When `true`, the area light emits from a line instead of a rectangle - fluorescent tubes, light
strips, glowing filaments. The line lies along the **longer** side of `area_size`; its length is
that side. **Forward+ only** (the node shows a configuration warning otherwise). Has cluster/culling
support of its own (`cluster_builder_rd`, `rendering_light_culler`).

---

## Audio

### Area audio source - `feature-area-audio-source` (*origin*, in)

A 3D sound is heard as coming from the nearest point of a line or a box rather than from the node's
origin - a river, a corridor of machinery, a room-sized hum. Properties on `AudioStreamPlayer3D`, in
the inspector group "Area Source":

| property | type | default | meaning |
| --- | --- | --- | --- |
| `area_source_mode` | `AudioStreamPlayer3D.AreaSourceMode` | `AREA_SOURCE_DISABLED` | `AREA_SOURCE_DISABLED` (0), `AREA_SOURCE_LINE` (1), `AREA_SOURCE_BOX` (2). |
| `area_source_line_start`, `area_source_line_end` | Vector3, local metres | | The segment, for `LINE`. |
| `area_source_box_min`, `area_source_box_max` | Vector3, local metres | | Opposite corners of the box, for `BOX`. |

```gdscript
$River.area_source_mode = AudioStreamPlayer3D.AREA_SOURCE_LINE
$River.area_source_line_start = Vector3(-40, 0, 0)
$River.area_source_line_end = Vector3(40, 0, 0)
```

### Interaural time difference (ITD) - `feature-itd` (*origin*, in; the tip has one commit not merged)

Adds real binaural cues to 3D panning of `AudioStreamPlayer3D`: the small delay between the ears
(ITD), head shadow (high frequencies attenuated at the far ear) and pinna notches. Automatic - nothing
to set up. Also includes fixes to `AudioFilterSW` and `AudioStreamPolyphonic`.

For listening tests, each cue can be switched off globally:

```gdscript
# Bit 0: ITD, bit 1: head shadow, bit 2: pinna notches. 7 (all on) is the default.
AudioServer.set_hrtf_debug_mask(0b001)  # ITD only
print(AudioServer.get_hrtf_debug_mask())
```

### Send effect - `feature-send-effect` (*origin*, in; the tip has one commit not merged)

A new bus effect, `AudioEffectSend`, sends a copy of the bus's signal at that point in the chain to
another bus, as an aux send on a mixing desk (shared reverb, sidechains). The original signal
continues down its own bus unchanged.

| property | type | default |
| --- | --- | --- |
| `send_bus` | StringName - name of the target bus | empty |
| `send_amount_db` | float, -80 to +24 dB | `0.0` |

```gdscript
var send := AudioEffectSend.new()
send.send_bus = &"Reverb"
send.send_amount_db = -6.0
AudioServer.add_bus_effect(AudioServer.get_bus_index(&"SFX"), send)
```

### Upward compression - `feature-upward-compression` (*origin*, in)

`AudioEffectCompressor` can also *lift* signal below a threshold (upward compression), alongside its
usual downward compression - quiet details brought up without squashing peaks.

| property | range | meaning |
| --- | --- | --- |
| `upward_threshold_db` | -200 to 0 dB, default `-200` | Signal below this is raised. At `-100` or lower, upward compression is off. |
| `upward_ratio` | 1 to 48, default `1` | `1` is off. |
| `upward_attack_us` | 20 to 20000 µs, default `5000` | |
| `upward_release_ms` | 20 to 2000 ms, default `300` | |

Off by default: set both a threshold above -100 dB and a ratio above 1 to use it.

### Interactive music honours `pitch_scale` - `feature-interactive-music-pitch-scale` (*origin*, in)

`AudioStreamInteractive` used to mix its clips at a fixed rate of 1.0, so the player's
`pitch_scale` was silently ignored. It is now passed down to the child streams. Use it as for any
other stream - e.g. slow only the soundtrack (`$Music.pitch_scale = 0.8`) without touching
`AudioServer.playback_speed_scale`, which would slow every sound.

### MIDI port and timestamp - `feature-midi-port-identification` (*origin*, in)

`InputEventMIDI` says which input device an event came from and when, so several MIDI controllers can
be told apart.

| property | type | meaning |
| --- | --- | --- |
| `midi_input` | int | Index of the input port the event arrived on (the same index as in `OS.get_connected_midi_inputs()`). `device` is set to it too. |
| `timestamp` | int | Windows: milliseconds since the MIDI input was opened, from the driver. Web: `Time.get_ticks_msec()` on arrival. Other platforms do not fill it (0). |

```gdscript
func _input(event):
    if event is InputEventMIDI:
        print("port ", event.midi_input, " at ", event.timestamp, " ms: ", event.message)
```

This branch also carries an older copy of **`Curve3DMesh`**, superseded by its own branch (see [Curve3DMesh](#curve3dmesh---feature-curve3d-mesh-in)).
The `input_event_cooked.*` and `midi_driver_cooked.*` files at the repository root are the code this
was ported from; they are not compiled.

---

## Images, noise and textures

### Luminance image formats - `feature-luminance-formats` (in; the tip has two commits not merged)

Five new `Image.Format` values for single- and two-channel high-precision images - heightmaps,
masks and SDFs that 8-bit greyscale bands:

| format | channels | storage | GPU format (RD) |
| --- | --- | --- | --- |
| `Image.FORMAT_L16` | luminance | 16-bit unsigned normalised | `R16_UNORM`, swizzled to `(L, L, L, 1)` |
| `Image.FORMAT_LA16` | luminance + alpha | 16-bit unsigned normalised | `R16G16_UNORM`, swizzled to `(L, L, L, A)` |
| `Image.FORMAT_LH` | luminance | half float | `R16_SFLOAT` |
| `Image.FORMAT_LAH` | luminance + alpha | half float | `R16G16_SFLOAT` |
| `Image.FORMAT_LF` | luminance | 32-bit float | `R32_SFLOAT` |

Sampled in a shader they read like `FORMAT_L8`/`LA8`: the luminance is in `.rgb`. Supported in
`Image` (create, convert, get/set pixel, save/load as resources), the RD renderers and the
Compatibility renderer.

```gdscript
var img := Image.create_empty(512, 512, false, Image.FORMAT_L16)
img.set_pixel(0, 0, Color(0.1234, 0, 0))   # luminance kept to 16 bits
var tex := ImageTexture.create_from_image(img)
```

**Caveat:** they are appended at the end of upstream's enum, just before `FORMAT_MAX`. Resources
save the format as a bare number, so if upstream ever adds formats of its own, these numbers shift
and resources saved with them must be re-saved.

`Image.bump_map_to_normal_map(bump_scale := 1.0, format := Image.FORMAT_RGBA8)` gained the `format`
argument, so a normal map can be produced at 16-bit or float precision; it also uses a centred
finite-difference kernel now, removing a half-pixel axis bias.

### 16-bit and float noise textures - `feature-16bit-noise-textures` (in)

Noise textures are no longer limited to 8 bits per channel.

- `NoiseTexture2D.image_format` and `NoiseTexture3D.image_format` (int; inspector choices `L8`,
  `L16`, `LH`, `LF`, the `Image.FORMAT_*` values) - the format the noise is generated in. With a
  `color_ramp` the result is coloured as before.
- `Noise.get_image()`, `get_seamless_image()`, `get_image_3d()` and `get_seamless_image_3d()` gained
  a final `format` argument (default `Image.FORMAT_L8`).
- `NoiseTexture2D` normal maps (`as_normal_map`) are produced at the matching precision.

```gdscript
var tex := NoiseTexture2D.new()
tex.noise = FastNoiseLite.new()
tex.image_format = Image.FORMAT_L16
```

Builds on `feature-luminance-formats` for the formats.

### Noise smoothing - `feature-noise-smoothing` (*origin*, in; the tip has one commit not merged)

| property | on | range | default |
| --- | --- | --- | --- |
| `blur_strength` | `NoiseTexture2D`, `NoiseTexture3D` | 0-8 | `0` |

Blurs the noise as it is generated - softer, rounder noise without lowering the frequency.

### Gradient from 3D noise - `feature-noise-gradient3d` (*origin*, in)

| property | on | default |
| --- | --- | --- |
| `generate_gradient` | `NoiseTexture3D` | `false` |

When `true`, the texture holds the noise's **gradient** instead of its value: each texel is
`(d/dx, d/dy, d/dz)` by central differences (wrapping at the edges), remapped from [-1, 1] to
[0, 1] and stored as RGB8. Decode in a shader with `texture(tex, uvw).rgb * 2.0 - 1.0`. Needs a depth
of at least 3; `color_ramp` is hidden and ignored while it is on.

### ShaderTexture2D - `feature-shader-texture` (*origin*, in)

A `Texture2D` resource whose pixels are produced by a shader, once, and then used as an ordinary
texture - procedural masks, gradients, baked patterns - with no viewport to manage. Lives in
`modules/shader_texture`.

| property | type | default/notes |
| --- | --- | --- |
| `shader` | `Shader` | A **`canvas_item`** shader. It is drawn over a rectangle covering the whole texture, so `UV` runs 0-1 across it. |
| `shader_parameters` | Dictionary | The shader's uniforms. They also appear in the inspector as individual properties; `set_shader_parameter(name, value)` / `get_shader_parameter(name)`. |
| `width`, `height` | int, px | |
| `channels` | `CHANNEL_L`, `CHANNEL_RG`, `CHANNEL_RGB`, `CHANNEL_RGBA` | Channels kept. |
| `precision` | `PRECISION_8`, `PRECISION_16`, `PRECISION_HALF`, `PRECISION_FLOAT` | `PRECISION_FLOAT` added by `feature-shadertexture-float32`. Together with `channels` it picks the image format (e.g. `L` + `16` is `FORMAT_L16`, `RG` + `HALF` is `FORMAT_RGH`). |
| `generate_mipmaps` | bool | |

The texture is regenerated when a property or the shader changes. The editor gains a shader
parameter editor for it and a "Create Shader" option in the resource picker.

```gdscript
var st := ShaderTexture2D.new()
st.shader = preload("res://shaders/radial_mask.gdshader")   # shader_type canvas_item;
st.width = 256
st.height = 256
st.channels = ShaderTexture2D.CHANNEL_L
st.precision = ShaderTexture2D.PRECISION_16
st.set_shader_parameter("radius", 0.4)
$Sprite2D.texture = st
```

### 32-bit 2D HDR and float ShaderTexture2D - `feature-shadertexture-float32` (*origin*, in)

Adds `PRECISION_FLOAT` to `ShaderTexture2D`, and to make it possible, a full-precision 2D HDR
buffer for any viewport:

| property | on | default |
| --- | --- | --- |
| `use_hdr_2d_full_precision` | `Viewport` (and `RenderingServer.viewport_set_use_hdr_2d_full_precision(viewport, enabled)` / `viewport_is_using_hdr_2d_full_precision(viewport)`) | `false` |

With `use_hdr_2d` on, this requests a 32-bit float per channel buffer instead of 16-bit half
float - for viewports whose texture is sampled as data (a `ViewportTexture` read back as heights,
say). No effect without `use_hdr_2d`; renderers that cannot do it fall back to 16-bit silently.
Contains `feature-shader-texture` and `feature-16bit-noise-textures`.

---

## Meshes, materials and text

### Billboard width and billboard UVs - `feature-enhanced-billboard` (*origin*, in)

On `BaseMaterial3D` (`StandardMaterial3D`, `ORMMaterial3D`):

| property | type | default |
| --- | --- | --- |
| `billboard_uv` (flag `BaseMaterial3D.FLAG_BILLBOARD_UV`) | bool | `false` |
| `billboard_width` | float 0-10 | |

With `billboard_uv` on, each vertex is pushed sideways by `(UV.y - 0.5) * billboard_width` along the
direction perpendicular to both its tangent and the view - so a thin strip mesh (a ribbon, a trail,
a `Curve3DMesh` with the `Flat` profile) is widened in the vertex shader to face the camera, keeping
its own UVs and its path, a fixed world width wide. The mesh needs tangents.

```gdscript
var mat := StandardMaterial3D.new()
mat.set_flag(BaseMaterial3D.FLAG_BILLBOARD_UV, true)
mat.billboard_width = 0.3
```

### Curve3DMesh - `feature-curve3d-mesh` (in)

A `PrimitiveMesh` swept along a `Curve3D`: cables, tentacles, roads, rails - or, with
`PROFILE_MESH`, a source mesh repeated along the curve and bent by it. It began on the MIDI branch,
which still carries an older copy; `feature-curve3d-mesh` holds the current code and supersedes it.

| property | type | notes |
| --- | --- | --- |
| `curve` | `Curve3D` | The path. |
| `profile` | `PROFILE_FLAT`, `PROFILE_CROSS`, `PROFILE_TUBE`, `PROFILE_MESH` | Flat ribbon, crossed ribbons, a round tube, or `profile_mesh` bent along the curve. |
| `segments` | int, default 2 | `CROSS`: the number of crossed ribbons (≥ 2). `TUBE`: the number of sides (≥ 3). `FLAT` and `MESH` ignore it. |
| `width` | float, default 0.5 | Width (diameter for a tube). With `PROFILE_MESH`, the source's scale across the curve: 1.0 keeps its size. |
| `width_curve` | `Curve` | Width multiplier along the length (0 at the start, 1 at the end). |
| `tesselation_mode` | `TESSELATION_ADAPTIVE`, `TESSELATION_BAKED` (default), `TESSELATION_DISABLED` | How the curve is sampled: adaptive (by `tesselation_tolerance`), the curve's own baked points, or only its control points. |
| `tesselation_tolerance` | float, default 4.0 | For adaptive tessellation; lower gives more points. |
| `corner_threshold` | float, radians (the inspector shows degrees), default 30° | Angle above which a bend is treated as a corner. |
| `smooth_shaded_corners` | bool, default true | Smooth normals across corners; false flat-shades them. |
| `up_vector` | Vector3 | Which way is "up" for the profile along the curve. |
| `follow_curve` | bool, default true | Orient the profile by the curve's own tilt instead of `up_vector`. |
| `extend_edges` | bool | Extend the ends along the tangent to cover the width (open curves only). |
| `scale_uv_by_length`, `scale_uv_by_width` | bool | UVs in world units along/across instead of 0-1. |
| `tile_segment_uv` | bool, default true | `CROSS` only: each ribbon gets its own UV region. |
| `interleave_vertices` | bool | Drop every other vertex on each edge, the edges taking turns: a zigzag strip with about half the vertices. Not for `TUBE`. |
| `filter_overlaps` | bool | Remove edge vertices that fold back on the inside of tight bends. |
| `profile_mesh` | `Mesh` | `PROFILE_MESH`: the mesh to repeat. Only surface 0 is used, and it must be triangles. |
| `profile_mesh_axis` | `PROFILE_MESH_AXIS_X`, `_Y`, `_Z` (default) | `PROFILE_MESH`: the source axis laid along the curve. Of the other two, the next in X, Y, Z order goes across and the last up (default: X across, Y up). |
| `profile_mesh_tile_length` | float, m, default 0 | `PROFILE_MESH`: the length of one copy; the curve holds `round(length / tile_length)` copies (1 to 1024), stretched to fill it exactly. 0 = the source's own size along the axis. |

With `PROFILE_MESH`, the source's UVs are copied unchanged, so a texture repeats with every copy.
Its UV2s are kept **only with `add_uv2` on** (otherwise the result has no UV2; with `add_uv2` and a
source without UV2, every UV2 is (0, 0)), and no lightmap size hint is computed. `extend_edges`,
`interleave_vertices`, `filter_overlaps`, `segments`, `tile_segment_uv`, `scale_uv_by_length`,
`scale_uv_by_width`, `corner_threshold` and `smooth_shaded_corners` do not apply to it. Sharp
corners are not mitred, so the mesh pinches there.

```gdscript
var m := Curve3DMesh.new()
m.curve = $Path3D.curve
m.profile = Curve3DMesh.PROFILE_TUBE
m.width = 0.1
m.segments = 8
$MeshInstance3D.mesh = m

# A rail: one 2 m piece of track, laid along the path end to end.
var rail := Curve3DMesh.new()
rail.curve = $Path3D.curve
rail.profile = Curve3DMesh.PROFILE_MESH
rail.profile_mesh = preload("res://track_piece.mesh")
rail.profile_mesh_axis = Curve3DMesh.PROFILE_MESH_AXIS_Z
rail.profile_mesh_tile_length = 2.0
rail.width = 1.0  # keep the piece's own width
rail.add_uv2 = true  # keep the piece's UV2 for lightmaps
```

### MeshMergeTool - committed directly on `local-development` (in)

A `RefCounted` that merges many meshes into one `ArrayMesh`, for static props that would otherwise be
hundreds of draw calls. Surfaces are grouped by surface index, vertex format, primitive type and
material: each group becomes one surface of the result.

| member | |
| --- | --- |
| `append_mesh(mesh, transform, shadow_mesh = null) -> Error` | Adds a mesh placed at `transform`. `shadow_mesh` is an optional separate shadow mesh for it. |
| `commit(flags := 0) -> ArrayMesh` | The merged mesh. `flags` are `Mesh.ArrayFormat` compression flags, as in `SurfaceTool.commit()`. |
| `commit_shadow_mesh(flags := 0) -> ArrayMesh` | The merged shadow mesh (assign it to the result's `shadow_mesh`). |
| `merge_shadow_meshes` | bool, default `true`: whether shadow meshes are collected. |
| `clear()` | Starts over. |

```gdscript
var tool := MeshMergeTool.new()
for mi in $Props.get_children():
    tool.append_mesh(mi.mesh, mi.transform)
var merged := tool.commit()
merged.shadow_mesh = tool.commit_shadow_mesh()
```

It has no branch of its own - a breach of the merges-only rule for `local-development`, to be moved
to a `feature-` branch at some point.

### Invert normals - `feature-mesh-invert-normals` (*origin*, in)

Editor only. Select a `MeshInstance3D`; the **Mesh** menu in the 3D viewport toolbar gains
**Invert Normals**, which flips the mesh's normals, tangent handedness and triangle winding -
blend shapes and LODs included - and turns a solid into an interior (a room from a box, a sky dome).
Works on triangle meshes; undoable.

### Label3D glyph positions - `feature-extended-label3d` (*origin*, in)

Two methods on `Label3D` report where each glyph ended up, so effects or objects can be attached to
individual letters:

| method | returns |
| --- | --- |
| `generate_glyph_positions()` | `PackedVector3Array` - for each glyph of the main text, the pen position it was drawn at (left end of the glyph on its line), in the label's local space, `pixel_size` and alignment applied, `z = 0`. |
| `generate_glyph_sizes()` | `PackedVector3Array` - the size of each glyph, in the same units, `z = 0`. |

Despite the names, they compute nothing: they return what the label recorded the last time it
rebuilt its mesh. After changing the text, read them once the label has updated (the next frame).
Glyphs are counted after shaping, so ligatures and combining marks make the count differ from the
string's length; outline passes are not included.

---

## Scenes and scripting

### Custom scene instantiation - `feature-custom-instantiation` (in; the tip has one commit not merged)

A scene can rewrite what it is about to instantiate **before** the nodes are created - remove
children, multiply them, replace properties, flatten a nested scene - instead of instancing
everything and then deleting and editing. `PackedScene.instantiate()` first builds a plan
(`SceneInstantiationPlan`) of the nodes to create; while the plan is materialised, each node whose
class or script defines the hook is handed its own plan entry right after it is created and its
properties are set, and **before its children are created**, so whatever it changes in its subtree
takes effect.

```gdscript
# Spawner.gd - attached to the root of a scene, or any node inside one.
func _customize_scene_instantiation(plan: SceneInstantiationPlanNode) -> void:
    for child in plan.get_children():
        if child.get_type() == &"Marker3D":
            child.prune()                              # never created
        elif child.get_name() == &"Enemy":
            var copies := child.duplicate(4)           # 4 more siblings, returned as plan nodes
            for i in copies.size():
                copies[i].set_name("Enemy%d" % (i + 2))
                copies[i].set_property(&"position", Vector3(i * 2, 0, 0))
```

`SceneInstantiationPlanNode` (one node of the plan):

| method | |
| --- | --- |
| `get_plan_id()`, `get_name()`, `set_name(name)`, `get_type()` | Identity; `get_type()` is the class name. |
| `get_parent()`, `get_child_count()`, `get_child(i)`, `get_children()` | Navigate the plan. |
| `has_property(name)`, `get_property(name, default = null)`, `set_property(name, value)`, `clear_property_override(name)` | Read and override the values the node will be created with. |
| `prune()` | Do not create this node or its subtree. |
| `duplicate(additional_count) -> Array` | Insert that many copies of this subtree right after it; returns their plan nodes. Not on the plan's root. |
| `flatten_into_parent()` | Drop this node but keep its children, reparented to its parent. Not on the root. |
| `extract_scene() -> PackedScene` | This subtree, as planned, packed into a scene of its own. |
| `get_source_path()`, `get_source_scene_path()` | The node's path in the scene it came from, and that scene's file. |
| `get_origin()` | `ORIGIN_LOCAL` (defined in the scene being instantiated), `ORIGIN_NESTED_SCENE` (root of an instanced sub-scene), `ORIGIN_OWNER_ADDED` (added under an instance by the scene that instances it), `ORIGIN_DUPLICATED` (made by `duplicate()`). |
| `is_instance_root()` | Whether it is the root of an instanced sub-scene. |

`SceneInstantiationPlan.get_root_plan_id()` and `get_root_node()` reach the whole plan.

**Older hook**: `_filter_scene_children(children: Array) -> Array`. It receives one Dictionary per
child - `{ "id", "name", "type", "properties" }` - and returns the ones to keep. A child left out is
pruned; one returned several times is duplicated; a returned dictionary's `name` and `properties`
are applied to it. A node defining both hooks gets only `_customize_scene_instantiation`.

Scenes in which no node defines either hook are instantiated by upstream's code path, unchanged and
at no extra cost.

### Tweaks: stackable property modifiers - `feature-tweaks` (in)

Several sources (perks, buffs, equipment, auras) modify one script variable at the same time, without
losing its base value and without each source having to undo exactly what it did. Built for
perks.

1. Mark the variable `@tweakable` (class variables of scripts that extend `Node`; not static):

   ```gdscript
   @tweakable var speed := 5.0
   @tweakable var can_dash := false
   ```

2. Create a tweak with `Node.create_tweak()`, and **keep the returned `Tweak`**: the modification lasts
   while a reference to it is held, and is removed when the last reference goes (set it to `null`,
   or free the object holding it).

   ```gdscript
   var haste: Tweak = create_tweak(player, &"speed", 1.5, Tweak.ACTION_MULTIPLY)
   var boots: Tweak = create_tweak(player, &"speed", 2.0, Tweak.ACTION_ADD, 10)
   haste.value = 1.25   # change it in place; the result is recomputed
   haste = null         # haste gone, boots still apply
   ```

| API | |
| --- | --- |
| `Node.create_tweak(object, property_path, value, action := Tweak.ACTION_SET, priority := 0) -> Tweak` | A constant modifier. |
| `Node.create_tweak_dynamic(object, property_path, source_object, source_property, action := Tweak.ACTION_SET, priority := 0) -> Tweak` | A modifier whose operand is another object's property (e.g. a stat that adds the player's `strength`), kept up to date as that property is re-evaluated - so the source should be `@tweakable` too. |
| `Tweak.value` | The operand; settable. |
| `Tweak.ACTION_SET`, `ACTION_ADD`, `ACTION_SUBTRACT`, `ACTION_MULTIPLY`, `ACTION_DIVIDE`, `ACTION_AND`, `ACTION_OR` | What the tweak does to the value it receives. |
| `Object.get_base_value(property)` | The value as last assigned, without tweaks. |
| `Object.get_tweaked(property, add_to_base)` | What the tweaked value would be if the base were `base + add_to_base` - to preview an upgrade. |

Evaluation: start from the base, then apply tweaks in ascending `priority`, ties in creation order;
the result is what reading the variable returns. Assigning to the variable sets the **base** and
re-evaluates. So `ADD` at priority 10 runs after a `MULTIPLY` at priority 0.

### Linked exports - `feature-export-linked` (*origin*, in)

An exported variable that is a window onto a property of another node, rather than a copy: the
inspector, `set()`/`get()` and saved scenes all read and write the target property directly. Useful
to surface a child's setting on a scene's root.

```gdscript
@export_linked("Model/Mesh", "material_override") var body_material
@export_linked("Light", "light_energy") var brightness
```

Arguments: the node path (relative to this node) and the property name. The variable has no storage
of its own - its type and hints are taken from the target property at run time - and if the target
node is missing, reads and writes fail. It cannot be combined with another `@export` annotation or
be static. Inside the script, go through `self.brightness`, or the target node itself.

### Exposed nodes - `feature-expose-nodes` (*origin*, in)

A node inside a sub-scene can be marked as exposed to the scene that instances it: it then shows in
the owning scene's tree dock, can be selected and have its properties overridden and saved there,
without turning on **Editable Children** for the whole instance. Exposure can be passed on again
from a scene that is itself instanced (re-exposure).

- Editor: right-click a node in the scene tree dock, **Exposed to Owner** (a check item).
- Script:

| method on `Node` | |
| --- | --- |
| `set_exposed_to_owner(exposed)`, `is_exposed_to_owner()` | Flag on a node, for its own scene's owner. |
| `set_exposed_node_to_owner(node, exposed)` | From a scene root: expose a descendant - its own, or one exposed to it by a nested scene (re-exposure). |
| `is_exposed_node_to_owner(node)`, `can_expose_node_to_owner(node)` | Queries for the same. |

Saved in scenes as `exposed_children` in the scene state (and an `exposed` tag in `.tscn`).

### Spatial index - `feature-spatial-index` (in)

`SpatialIndex3D`, a `Node` that answers "what is within this radius" and "what is nearest" over a set
of tracked `Node3D`s using a uniform grid, instead of a loop over every node. Lives in
`modules/spatial_index`; full class reference in its `doc_classes/SpatialIndex3D.xml`.

| member | |
| --- | --- |
| `cell_size` | Vector3, default `(10, 10, 10)`. A component of `0` ignores that axis entirely (not divided, not counted in distances): `Vector3(8, 0, 8)` searches the XZ plane. A size near the usual query radius works well. |
| `auto_refresh` | bool, default `true`: re-read tracked positions once per physics frame. |
| `track(node, mask := 1)`, `untrack(node)`, `is_tracked(node)`, `set_mask(node, mask)`, `get_mask(node)`, `clear()`, `get_tracked_count()` | Tracking. `mask` is a bit set the game defines (team, "resource", ...). |
| `refresh()` | Re-read positions now (e.g. right after spawning). |
| `query_radius(center, radius, mask := 0xFFFFFFFF, exclude = null) -> Array[Node3D]` | All within the radius, unordered. |
| `query_nearest(center, mask := 0xFFFFFFFF, max_radius := INF, exclude = null) -> Node3D` | Nearest, or `null`. |
| `query_k_nearest(center, k, mask := 0xFFFFFFFF, max_radius := INF, exclude = null) -> Array[Node3D]` | Up to `k`, nearest first. |

A query finds only nodes whose mask shares a bit with the query's. Freed nodes are dropped by
themselves; nodes out of the tree stay tracked but are not found. Main thread only.

```gdscript
var index := SpatialIndex3D.new()
index.cell_size = Vector3(10, 0, 10)
add_child(index)
index.track(enemy, 1 << 0)
var near := index.query_radius(player.global_position, 30.0, 1 << 0)
```

---

## Editor, import and project

### Mount a folder into `res://` - `feature-mount-directory` (in)

`ProjectSettings.mount_directory(path, mount_point, replace_files := true) -> bool` makes the files of
a plain folder loadable under `res://` without packing them - mods, hot-loaded content, test data:

```gdscript
ProjectSettings.mount_directory("user://mods/my_mod", "res://mods/my_mod")
var s = load("res://mods/my_mod/scripts/thing.gd")
```

- `path` is a `user://` or absolute path; `mount_point` is a path in `res://`, or `res://` itself.
  Folders whose names start with a dot are skipped.
- With `replace_files`, a mounted file shadows a project file at the same path.
- The file list is read once, by the call: changed contents are seen on next open and deleted files
  stop being served, but new files need another call. Resources already loaded stay loaded.
- There is no import data: `class_name` in mounted scripts is not registered, `uid://` paths are
  unknown, and images and other assets that need importing cannot be `load()`ed - read them with
  `FileAccess` or `Image.load_from_file()`.
- `DirAccess` does not see the mounted files and cannot write there.

### Tooltip side - `feature-tooltip-side` (**not merged**)

Project setting `display/mouse_cursor/tooltip_position_side`: `0` Right (default) or `1` Left. Puts
tooltips on the left of the pointer, so a hand on a tablet does not cover them; the x of
`display/mouse_cursor/tooltip_position_offset` is applied away from the cursor on either side, and a
tooltip that does not fit flips to the other side. Read for every tooltip, so
`ProjectSettings.set_setting()` at run time takes effect.

### Imported sub-resources saved as references - `feature-externalize-import-meshes` (*origin*, in)

Automatic. When a node copied out of an imported scene (`.blend`, `.glb`, `.gltf`) is saved into a
`.tscn`, its meshes and materials (paths like `res://models/foo.blend::ArrayMesh_xxx`) are saved as
`ExtResource` references to the imported file instead of being embedded as inline sub-resources -
which used to blow a `.tscn` up from kilobytes to hundreds of megabytes and broke the link to the
source asset.

### Runtime lightmap baking - `feature-runtime-baking` (*origin*, in)

`LightmapGI.bake_runtime(from_node) -> LightmapGI.BakeError` bakes lightmaps while the game runs,
keeping the result in memory (no files written, no reimport) - for procedurally built levels.
`from_node` is the root of the meshes and lights to bake; `null` means the `LightmapGI`'s parent, as
with the editor's bake.

```gdscript
var err = $LightmapGI.bake_runtime(level_root)
if err != LightmapGI.BAKE_ERROR_OK:
    push_warning("lightmap bake failed: %d" % err)
```

**Needs the lightmapper**, which upstream only builds into editor builds (`lightmapper_rd` has
`can_build = editor_build`): in an export template it returns `BAKE_ERROR_NO_LIGHTMAPPER`. Baking
blocks the calling thread for as long as the bake takes.

---

## Game modules

Whole modules written for Black Spores rather than patches to upstream code. Their APIs are
game-specific; read the headers for the full set.

### Wave function collapse - `feature-wfc` (in), `modules/wfc`

Builds a level from tiles: a graph of slots, each to be filled with one option (a scene), solved so
that every pair of neighbours has matching connections, then turned into nodes.

- **`WFCCatalog`** (Resource) - `rules`: a Dictionary of adjacency rules:
  ```gdscript
  {
      "@connection_pairs": { "door": ["door"], "plug": ["socket"] },  # what may face what
      "room": {                                   # an element type
          "@rotation_sides": ["n", "e", "s", "w"],  # sides that rotate with the tile
          "n": [["corridor", "door"], ["wall", "none"]],  # side: [[option, connection(s)], ...]
          "e": [...],
      },
  }
  ```
  `"none"` is the empty connection.
- **`WFCCatalogSet`** (Resource) - `catalogs: Array[WFCCatalog]`; `merge_rules()` merges them.
- **`WFCParam`** (Resource) - one option: `option` (name), `probability` (weight), `enabled`, `scene`
  (`PackedScene`), `symmetry_fold` (1-8; how many rotations are distinct).
- **`WFCNeighbor`** (Resource) - a side of an element: `name`, `inv_name` (the opposite side's name),
  `type`, `offset`, `wobble`, `angle`, `angular_wobble`, `connection`, `primary`, `rotation_lock`.
- **`WFCElement`** (Node3D) - a slot placed in the level: `type`, `options: Array[WFCParam]`,
  `neighbor_points: Array[WFCNeighbor]`, `resolve_priority`, `defer_collapse`; after solving
  `selected_option`, `resolved_data`, `get_connected_neighbor(side)`, `materialize()`,
  `clear_materialized()`, and the virtual `_post_materialize()`.
- **`WFCSolver`** (Node) - `catalog_set`, `graph_processor`, `cell_size`, `seed`, `auto_materialize`.
  `add_element(element)`, `add_branch(root)` (adds every `WFCElement` under `root`),
  `connect_neighbors()`, then `resolve()` / `resolve_sync()` / `resolve_async()`, or one branch with
  `resolve_branch_sync(root, root_global_transform)` / `resolve_branch_async(...)`; `materialize()`,
  `reset()`, `cleanup()`, `is_solving()`, `get_last_error()`, `get_last_resolved_elements()`. Signals
  `solve_started` and `solve_completed(success: bool, error: String)`.
- **`WFCGraph`**, **`WFCGraphElement`** - the graph as the solver sees it (`get_elements()`,
  `get_elements_of_type(type)`, `get_element(id)`; per element `get_allowed_options()`,
  `disable_option()`, `keep_only_options()`, `set_selected_option()`, `get_neighbors()`, ...).
- **`WFCGraphProcessor`** (Resource) - subclass it in script and override `_pre_resolve(graph)` /
  `_post_resolve(graph)` to constrain or post-process the graph around solving.

The game's wrapper scripts are `wfc/WFC.gd` (extends `WFCSolver`) and `wfc/WFCElement.gd` at the
repository root of `local-development`.

### Spores - branch `engine-spores` (*origin*, merged into `local-development`), `modules/spore`

The spore-spread simulation of Black Spores, in C++ for speed.

- **`SporeManager`** (Object) - spores (`add_spore`, `add_spore_with_time`, `remove_spore`,
  `shrink_spore`, `*_in_chamber` variants, `update(delta)`), their state (`STATE_DEAD`,
  `STATE_START_DELAY`, `STATE_CONNECTING`, `STATE_ACTIVE`, `STATE_DYING`, `STATE_MATURE`,
  `STATE_SHRINKING`) and profile (`PROFILE_NORMAL`, `PROFILE_STRAIN`); queries (`query_nearby`,
  `query_sphere`, `query_spores_in_range`, `is_any_spore_in_range`, `is_any_dangerous_spore_in_range`,
  `get_spore_position`, `get_spore_radius`); wards (`set_wards`, `is_spore_warded`,
  `on_wards_changed`); per-chamber render data (`get_spore_transforms_for_chamber`,
  `get_spore_buffer_for_chamber`, ...); and the cell grid the spread runs on (`add_cell`,
  `set_chamber_entry_cells`, `propagate_depths`, `advance_sweeps`, `get_cell_depth`,
  `ensure_depths_computed`, ...). Tuning properties: `start_delay`, `max_radius_normal/strain`,
  `phase1/2/3_duration`, `depth_lifecycle_*`, `mature_phase_enabled`, `overlap_*`, `prune_*`,
  `depth_noise_*`, `catch_up_*`, `payback_speed_multiplier`, `force_limit_shrink_speed`,
  `client_mode`, `spore_res`. See `modules/spore/spore_manager.h`.
- **`SporeGrid`** (Object) - `get_spore_count()`.

### Tentacle renderer - committed directly on `local-development` (in), `modules/tentacle_renderer`

- **`TentacleCluster`** (`MultiMeshInstance3D`) - draws many tentacles of one spatial cluster as one
  multimesh: `add_tentacle(id, start, end, born_at, thickness)`, `remove_tentacle(id)` (and
  `*_no_sync` variants followed by one `sync()`), `has_tentacle`, `clear`, `get_tentacle_count`,
  `set_origin(origin)` (for LOD distance), `set_lod(lod)` with `LOD_HIGH` (96 segments),
  `LOD_MEDIUM` (48), `LOD_LOW` (16), `LOD_VERY_LOW` (8), `LOD_CULLED`. Look and animation come from the
  shared `ShaderMaterial`, driven from GDScript.
- **`TentacleRenderer`** (Object) - registered but unused, left from an earlier overlay approach.

Neither `spore` nor `tentacle_renderer` nor `MeshMergeTool` has a `feature-` branch.

---

## Fixes (nothing to use)

Branches that change behaviour without adding API:

| branch | status | what it fixes |
| --- | --- | --- |
| `feature-multiplayer-path-cache-retry` (*origin*) | in (as a direct commit) | The multiplayer node path cache gave up when the scene tree finished loading after a peer had connected - a deadlock. |
| `hotfix-backbuffer-rect` | in | `BackBufferCopy` with a rect copied the wrong region: the rect is now taken in screen space. |
| `hotfix-uniform-set-diagnostics` | in | Adds diagnostics when a null or invalid uniform set is bound, to find the source of such errors. |
| `hotfix-exit-deferred-flush` | not merged | A crash at exit: deferred calls are flushed before the servers are finalised. |
| `hotfix-oversampling-children` | not merged | Scaling a canvas item did not update text oversampling for its children. |
| `fix-spirv-shader-name` | not merged | `shader_create_from_spirv` dropped the shader's name. Prepared for an upstream PR. |
| `fix-particles-uniform-set-ordering` | upstream already | Particles' uniform set was fetched before they were updated. Already in Godot; drop on the next rebase. |
| `hotfix-loader-yield-starvation`, `hotfix-resource-loader-deadlock` | history only | Attempts at the 4.8 resource-loader deadlock; neither is a working fix. |

---

## Keeping this file current

This file lives on its own branch, `feature-fork-reference`, which is merged into
`local-development` like any feature. Whenever a feature is added, or what one does or how it is
used changes, or one is dropped:

1. Edit this file on `feature-fork-reference` - never on the feature's own branch (two feature
   branches editing it would conflict at every merge) and never directly on `local-development`.
2. Describe the feature as the others are: what it does, its branch and whether it is merged, every
   class/property/method/setting/annotation it adds with types and defaults, a short example, and
   its caveats.
3. Merge `feature-fork-reference` into `local-development`.
4. Keep the one-line summary in the project's `features.md` in step.
