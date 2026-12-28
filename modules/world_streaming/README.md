# World streaming

`WorldStreamer3D` keeps only the parts of a large world that are near its targets. How to use it is described in the class reference (`doc_classes/`). This file explains how it works.

The module has no game rules in it. It decides which cells exist, and tells scripts when to save and restore them. What that state means is up to the project. Build without the module using `module_world_streaming_enabled=no`.

It doesn't depend on `InstanceMap3D`. An `InstanceMap3D` streams its own drawing and collision, so one for the whole world can stay loaded next to the streamer. Content that is generated per cell can be added to it as a batch when `cell_loaded` is emitted, and removed when `cell_unloading` is.

## The life of a cell

| Stage | Thread | What happens |
| --- | --- | --- |
| Queued | Main | The nearest cells go first. Up to four are loaded at the same time. |
| Loading | Worker | `ResourceLoader` loads the scene file. |
| Instantiating | Worker | The nodes are created. |
| Ready | Main | Waits for its turn. `cell_prepared` is emitted at the end. |
| Adding | Main | One node per step enters the tree. |
| Loaded | Main | `cell_loaded` is emitted. |
| Removing | Main | One node per step is freed, last one first. |

- Steps of adding and removing take turns until `time_limit` is used up. There is at least one step per frame, so that a slow computer gets there too.
- A cell that is no longer needed while it is loading is thrown away without any signals. One that has started to enter the tree is finished first, so that `cell_saving` never sees half a cell.
- Cells without a file go through the same stages with an empty node.

## Adding nodes one by one

A node enters the tree together with everything below it, and that can't be interrupted. The streamer therefore takes plain grouping nodes apart: it detaches the children, adds the node, and then adds the children. Nodes with a script or a type of their own, and instances of other scenes, stay whole, because their code may expect its children in `_ready()`.

`Node::add_child()` warns if the owner of the new child isn't above it yet, and clearing the owner would break `%UniqueName` and `owner` in `_ready()`. So the streamer calls `Node::_add_child_nocheck()`, as `SceneState` does. The `friend` declaration for this in `scene/main/node.h` is the module's only change to existing files.

## Threads

- The thread that creates nodes has its own message queue, as threads of `ResourceLoader` do. Deferred calls from new nodes then run before the main thread sees them.
- Files are taken from `ResourceLoader` one frame after they are loaded. Taking them at once can leak them, if the loader's thread is the last one to let go.
- The main thread never waits for a worker, except when the streamer is deleted or its cells are laid out differently. While it waits, it keeps the rendering server going, because the worker may depend on it.
- In the editor, only the file is loaded on a worker, because tool scripts don't expect to be created on another thread.

## Far view

`WorldFarView` draws simplified tiles where cells aren't loaded, and `WorldFarViewBaker` creates them. They only share the names of the files, `far_<level>_<x>_<y>.res`.

Tiles form a quadtree. Level 0 has the size of a cell, and each level above has twice the size and the same limit of triangles, up to level 4 with 16×16 cells. A tile is replaced by the four below it when the camera is closer than twice its size, so all tiles look about equally detailed on the screen, and twice the distance adds only one more ring of tiles.

**Drawing.** The streamer updates the far view after its own steps, so a cell and its tile change places within one frame. The tiles above a loaded cell are always split, so that nothing coarse covers it. Elsewhere, a tile stays until all of its replacements are in memory. Large tiles load first, to fill the horizon quickly. All tiles share one material with vertex colors, and none casts shadows. The current camera decides what is shown, so a dedicated server without a camera loads nothing.

**Baking** makes level 0 from the scenes of the cells, and all others from the four tiles below them. For each tile:

1. Every material becomes a color per vertex. Textures are averaged within each triangle, so palettes keep their colors and patterns become their average.
2. Triangles larger than the cubes of a grid are split, and the vertices within each cube are merged, at their average position and with their average color, weighted by area. Things smaller than a cube vanish, but the ground below them takes on their color. A forest becomes a green, slightly raised layer instead of disappearing.
3. meshoptimizer removes triangles in flat areas of one color.
4. If there are still too many triangles, steps 2 and 3 are repeated with larger cubes.
5. Triangles that merging has turned around are turned back, because their backs would be holes in the ground.
6. The edges of a tile are moved to straight lines between fixed points, which are at the exact height of the ground. Tiles of one level therefore meet exactly, however they were simplified. The next level adds the missing vertices on both sides before it merges its four sources, so that they have no cracks between them.
7. A strip hangs down from the edges, to hide gaps between tiles of different levels. It is left out when the next level is made.

Each file contains a hash of its sources: for level 0, the cell's file, all files it uses except for scripts, and the settings. For other levels, the hashes of the tiles below. Only tiles with a different hash are baked again. Raise `WorldFarViewBaker::VERSION` when changing the algorithm.

Scenes are loaded on the main thread, and the simplification runs on all threads.

## Editor

- The preview uses the same code as the game, with the editor's camera as the only target. Its nodes are internal children without an owner, so they are never saved.
- "Move Children into Cells" packs the nodes themselves, not copies, because copies lose changes inside of instanced scenes. All files are prepared before anything is changed.
- Undo restores the exact bytes of a file, but only if nobody has changed it since.

## Limits

- One node, or one instance of a scene, is the smallest step. A single node that is expensive to add can exceed the time limit. The most common case is a large collision mesh, because the physics engine builds it on the main thread: 2,048 triangles took 2 to 3 ms in a test.
- With the Compatibility renderer, meshes and textures are uploaded on the main thread, outside of the time limit.
- Cells form a flat grid with one size and one load distance. There are no layers.
- The far view doesn't know what has changed in the running game. A house that players have built or removed looks right only while its cell is loaded.
- A cell and its tile change places at once, without a fade.
- Targets are followed, not predicted. Fast ones need a longer load distance.
- Connections and node paths from a cell to nodes outside of it are lost when nodes are moved into cells.
