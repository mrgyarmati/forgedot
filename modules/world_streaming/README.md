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

## Editor

- The preview uses the same code as the game, with the editor's camera as the only target. Its nodes are internal children without an owner, so they are never saved.
- "Move Children into Cells" packs the nodes themselves, not copies, because copies lose changes inside of instanced scenes. All files are prepared before anything is changed.
- Undo restores the exact bytes of a file, but only if nobody has changed it since.

## Limits

- One node, or one instance of a scene, is the smallest step. A single node that is expensive to add can exceed the time limit. The most common case is a large collision mesh, because the physics engine builds it on the main thread: 2,048 triangles took 2 to 3 ms in a test.
- With the Compatibility renderer, meshes and textures are uploaded on the main thread, outside of the time limit.
- Cells form a flat grid with one size and one load distance. There are no layers and no simplified versions of distant cells.
- Targets are followed, not predicted. Fast ones need a longer load distance.
- Connections and node paths from a cell to nodes outside of it are lost when nodes are moved into cells.
