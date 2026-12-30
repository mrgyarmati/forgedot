# Forgedot releases

Each release has a section below. The same text is used for its
[GitHub release](https://github.com/mrgyarmati/forgedot/releases), which also has
the downloads. For the changes that come from Godot itself, see
[CHANGELOG.md](CHANGELOG.md).

[How versions work](#how-versions-work) and [how to make a release](#making-a-release)
are explained at the end.

## Next release

### Improved

- **Cached sun shadows cause fewer slow frames.** When the camera or the sun has moved far
  enough, the cached shadows have to be drawn again. This is now spread over up to 16
  frames instead of happening in one. In a test with 6,000 objects and a camera that
  drives at 25 m/s, the busiest frame drew 865 shadow casters instead of 6,121. Objects
  that stop moving are added to the cache without drawing the others again.
- **Changing the scene no longer redraws all cached sun shadows.** When a cached object is
  moved, changed or removed, only the area that its shadow covered is drawn again. This
  helps games that load and free parts of their world while the player moves. In a test
  with 2,800 objects and groups of trees that are added and freed at 15 m/s, the busiest
  frame drew 937 shadow casters instead of 4,643. Without the cache, it was 1,379.
- **The slowest frames are now faster than without the cache.** In a drive through a
  village (Radeon RX 9070 XT, Direct3D 12, 1920x1080), 99% of the frames took less than
  4.6 ms with cached shadows, compared to 5.6 ms with normal ones. In 4.8.1-f4, it was
  7.1 ms with cached and 6.2 ms with normal shadows.

This needs a third shadow texture in video memory, with the size of one split. That is
8 MB with a shadow map size of 4096 and four splits. All shadows are still drawn in one
frame when the camera jumps to another place, or when so many objects change that most of
a split is affected.

## 4.8.1-f4

Large worlds with a horizon: a simplified view of distant cells, cheaper sun shadows,
and fast 3D navigation while cells load. It is based on the same Godot version as
4.8.1-f3.

### New

- **Far view for `WorldStreamer3D`.** Cells beyond the load distance can be shown as
  simplified versions, so that hills and forests fill the horizon. Press
  **Bake Far View** in the 3D editor, or call `bake_far_view()` from a tool. Baking
  again only updates cells that have changed.

In a hilly 8×8 km test world of 1,024 cells with up to 600 trees each, baking took
about 55 seconds on a 4-core cloud computer and made 45 MB of files. With a view of
8 km, the far view added about 75 draw calls and 280,000 triangles per frame. On a fast
PC (Radeon RX 9070 XT, Ryzen 9 5950X, 1920×1080), it added at most 0.12 ms to the average
frame with any renderer, and about 16 MB of video memory. It hasn't been measured on a
slow PC yet.

- **Cached sun shadows.** With **Directional Shadow > Cache Enabled** on a
  `DirectionalLight3D`, the shadows of objects that don't move are kept instead of being
  drawn again in every frame. Moving objects are drawn on top. Nothing has to be marked
  as static, and it works with a sun that turns slowly. It is off by default, and needs
  a second shadow map in video memory. Shadows are about 25% less detailed at the same
  shadow map size.

On a fast PC (Radeon RX 9070 XT, Ryzen 9 5950X, 1920×1080), the average frame took 30 to
44% less time with the cache, while the camera walked and turned and the sun moved as in
a 20-minute day:

| Renderer | 6,000 objects | 20,000 objects |
| --- | --- | --- |
| Forward+ (Vulkan) | 1.62 → 1.13 ms | 3.04 → 1.79 ms |
| Forward+ (Direct3D 12) | 1.50 → 1.03 ms | 2.86 → 1.62 ms |
| Mobile (Vulkan) | 2.02 → 1.36 ms | 5.27 → 3.03 ms |
| Compatibility (OpenGL) | 3.10 → 1.99 ms | 7.75 → 5.43 ms |

Frames that update the cache cost more. With 20,000 objects, the slowest 1% of frames
took longer with the cache than without: at least 4.8 instead of 4.4 ms with Vulkan, and
10.0 instead of 7.2 ms in Mobile. While the camera only turned, they were faster with the
cache, too. It used 33 MB more video memory with a shadow map size of 4096.

### Improved

- **3D navigation in large worlds.** Adding or removing a navigation region compared
  every open edge on the map with every other, which made streamed cells join their
  neighbors late. In a test with a 4×4 group of 256 m cells and 400 obstacles per cell,
  the map was up to date 0.15 seconds after adding a cell, compared to 8.4 seconds.
- **3D path searches** no longer look at every polygon on the map. In the same test,
  40 searches over 40 m took 4 ms instead of 104 ms, and 40 searches over 300 m took
  18 ms instead of 141 ms. Finding the closest point on the map is faster, too.

Both find the same connections and paths as before. This was measured without drawing,
on a 4-core cloud computer.

### Documentation

- The class reference of `WorldStreamer3D` warns about the limit for physics bodies,
  which a large world can exceed, and about cells beyond the edge of the map.

### Updating from 4.8.1-f3

Install the export templates of this release again, even if you have those of
4.8.1-f3. Both use the same folder, so the editor does not notice that the old ones
are outdated.

### Known limits

- `WorldStreamer3D`, its far view, `InstanceMap3D`, and cached sun shadows have not been
  measured on low-end computers yet.
- A single node that is expensive to add, such as one with a large collision mesh, can
  exceed the time limit of `WorldStreamer3D`.
- The far view doesn't show changes made in the running game, casts no shadows, and
  changes to the full cell at once, without a fade.
- Cached sun shadows work for one light in one viewport at a time. A changed shader
  parameter of a material only shows in the shadow at the next update of the cache.
- The brush places instances upright and has no slope limit. Single instances can't
  be selected or moved in the editor yet. Painted instances don't follow the ground
  when it is changed later.
- 2D navigation is not faster. Only 3D navigation has changed.
- The downloads are for 64-bit Windows on Intel and AMD processors. For other
  platforms, build the editor and the export templates from source. Godot's own
  export templates do not contain Forgedot's features.
- The downloads do not support C#.
- The project manager's update check looks for new versions of Godot, not Forgedot.

## 4.8.1-f3

Large worlds that load around the players, and a tree brush that works on Terrain3D's
ground. It is based on the same Godot version as 4.8.1-f2.

### New

- **`WorldStreamer3D`** loads and unloads large worlds in square cells around one or
  more players. Files are loaded and nodes are created in the background, and then
  added and removed within a time limit per frame. A state can be stored for every
  cell, so that changes survive unloading and can be saved.
- **Tools for cells** in the 3D editor: a preview of the cells around the camera,
  moving nodes from a scene into the cells at their positions, with undo, and opening
  the cell at the camera.
- **The `InstanceMap3D` brush paints on terrain add-ons** that can tell where their
  ground is. This works with Terrain3D and its default settings. Before, instances
  ended up at height 0, often hidden below the ground. Other terrains can take part by
  adding one method, which the `InstanceMap3D` class reference describes.

In test rides through an 8×8 km world on a fast PC (Ryzen 9 5950X, Radeon RX 9070 XT),
with drawing, no frame took longer than 16.7 ms, the limit for 60 FPS. With 3,000 nodes
per 256 m cell, the slowest frame took 16.5 ms, compared to 24.9 ms with a script that
adds each cell at once. With 8 players apart from each other it was 6.9 ms, compared to
36.1 ms. With few nodes per cell and one player, both are fast enough, and the script
was sometimes faster.

### Fixed

- Meshes such as `BoxMesh`, when they are used for the first time on several threads at
  once, could print an error about a missing surface. Loading cells in the background
  made this more likely.
- The editor could crash on exit when it closed while it was still generating its class
  documentation, for example after `--import` with a new version. This fix comes from
  Godot's development version.

### Updating from 4.8.1-f2

Install the export templates of this release again, even if you have those of
4.8.1-f2. Both use the same folder, so the editor does not notice that the old ones
are outdated.

### Known limits

- `WorldStreamer3D` and `InstanceMap3D` have not been measured on low-end computers yet.
- A single node that is expensive to add, such as one with a large collision mesh, can
  exceed the time limit.
- Distant cells have no simplified version. Beyond the load distance, nothing is shown.
- The brush places instances upright and has no slope limit. Single instances can't
  be selected or moved in the editor yet. Painted instances don't follow the ground
  when it is changed later.
- The downloads are for 64-bit Windows on Intel and AMD processors. For other
  platforms, build the editor and the export templates from source. Godot's own
  export templates do not contain `InstanceMap3D` and `WorldStreamer3D`.
- The downloads do not support C#.
- The project manager's update check looks for new versions of Godot, not Forgedot.

## 4.8.1-f2

Faster scripts on Windows, and a splash screen that shows what the editor is
loading. It is based on the same Godot version as 4.8.1-f1.

### New

- **Faster GDScript function calls** in the Windows downloads. In tests with the
  Windows editor, function calls were 37% faster than in 4.8.1-f1 and 30% faster than
  in Godot 4.8. Sorting with a script function or lambda was 10 to 14% faster than in
  4.8.1-f1. Exported games should gain less, which has not been measured.
- **Loading progress on the splash screen** of the editor and the project manager,
  with the current step and the version. Exported games are not affected.

### Updating from 4.8.1-f1

Install the export templates of this release again, even if you have those of
4.8.1-f1. Both use the same folder, so the editor does not notice that the old ones
are outdated.

### Known limits

- `InstanceMap3D` has not been measured on low-end computers yet.
- The brush places instances upright and has no slope limit. Single instances can't
  be selected or moved in the editor yet.
- The downloads are for 64-bit Windows on Intel and AMD processors. For other
  platforms, build the editor and the export templates from source. Godot's own
  export templates do not contain `InstanceMap3D`.
- The downloads do not support C#.
- The project manager's update check looks for new versions of Godot, not Forgedot.

## 4.8.1-f1

The first Forgedot release. It is based on Godot's `4.8` branch as of
December 17, 2026: Godot 4.8 plus the first fixes for 4.8.1, which Godot had not
released yet.

### New

- **`InstanceMap3D`** draws hundreds of thousands of static objects, such as trees
  and rocks, without a node for each one. Every instance has a permanent ID and can
  be removed and restored on its own. Detail levels depend on the distance, and
  collision exists only near the nodes you choose.
- **Paint brush and eraser** for `InstanceMap3D` in the 3D editor, with undo.
- **Forgedot's own editor look**, in dark and light. To use Godot's instead, set
  **Interface > Theme > Look** to **Godot** in the Editor Settings.
- **Forgedot's name, logo, and version number.** Scripts can read the release number
  with `Engine.get_version_info().get("forgedot_release", 0)`.

### Known limits

- `InstanceMap3D` has not been measured on low-end computers yet.
- The brush places instances upright and has no slope limit. Single instances can't
  be selected or moved in the editor yet.
- The downloads are for 64-bit Windows on Intel and AMD processors. For other
  platforms, build the editor and the export templates from source. Godot's own
  export templates do not contain `InstanceMap3D`.
- The downloads do not support C#.
- In a test with the Windows editor, calling script functions took about 9% longer
  than in Godot 4.8. The cause is not known yet. Four other script tests were within
  about 1% of Godot.
- The project manager's update check looks for new versions of Godot, not Forgedot.

## How versions work

A Forgedot version such as **4.8.1-f2** has two parts:

- **4.8.1** is the version of Godot that it is based on. It tells you which
  documentation, add-ons, and projects fit. Between Godot releases, it is the
  version that Godot's branch is working towards.
- **f2** is the number of the Forgedot release. It goes up by one with every
  release and never starts over, not even when the Godot version changes. After
  4.8.1-f2 comes 4.8.1-f3 or, with a newer Godot, 4.8.2-f3.

The editor shows this version in the bottom bar, the project manager, the About
dialog, and **Help > Copy System Info**. The longer form also has the build name,
the exact Godot version, and the Git commit:

```
Forgedot v4.8.1-f1.release (Godot 4.8.1.rc) [0123456789]
```

Builds that are published as a release have the build name `release`. All others
have `custom_build`, and show the number of the latest release or the one being
prepared. Use the commit to tell those apart.

### For scripts, add-ons, and tools

Anything that programs read keeps Godot's format, so that existing projects and
add-ons work: the `major`, `minor`, `patch`, `hex`, `status`, and `string` entries
of `Engine.get_version_info()`, the output of `--version`, the version numbers of
the GDExtension interface, the feature tags in `project.godot`, and the export
template folder. The additional `forgedot_release` entry of
`Engine.get_version_info()` has the number of the Forgedot release.

In C++ code, use `FORGEDOT_VERSION` and the related macros in `core/version.h` to
show the version to people, and the `GODOT_VERSION_*` numbers for everything else.

## Making a release

1. In one pull request:
   - Set `forgedot_release` in `version.py` to the new number, unless it is the first
     release. The Godot version in that file only changes by merging from Godot.
   - Set `MyAppVersion` in `misc/dist/windows/godot.iss` to the new version.
   - Add a section for the release at the top of this file.
2. Build the editor and the export templates from the commit that will be released,
   with `production=yes` and the environment variable `BUILD_NAME` set to `release`.
   The working tree must have no uncommitted changes. Use a compiler as recent as the
   one Godot uses for its official builds, because older ones can make scripts slower.
3. Start each build on its platform and open a project with it. Check that
   **About Forgedot** shows the right version and commit.
4. Merge the pull request with a merge commit, so that the built commit becomes part
   of the `4.8` branch.
5. Create a GitHub release. Its tag is the version, such as `4.8.1-f2`, and points to
   the commit that was built. Use this file's section as the description, say what
   the downloads leave out, and attach them.

Never move a tag or replace a download after publishing. If something is wrong, make
a new release.
