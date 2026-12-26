# Instance map

`InstanceMap3D` draws hundreds of thousands of static objects without a node for each one. It is similar in purpose to the hierarchical instanced static meshes of other engines. How to use it is described in the class reference (`doc_classes/`). This file explains how it works.

The module has no game rules in it: health, tools, drops and regrowth belong in the project that uses it. All of its code is in `modules/instance_map`, so it doesn't conflict with changes in the rest of the engine. Build without it using `module_instance_map_enabled=no`.

## Data

- A **batch** is a buffer of transforms with a number chosen by the user. The map keeps a reference to that buffer and doesn't copy it.
- An **instance ID** is `batch << 20 | index`. It depends on nothing else, so it is the same on every peer and in every session. IDs stay below 2^52, so they can be stored as a `double`.
- Removed IDs are kept in one set, separate from the batches. Batches can therefore be loaded and unloaded in any order without losing changes.

## Placed instances

`InstanceMapData` stores the instances that are placed in the editor. `InstanceMap3D` loads them as ordinary batches, in the editor and in the running game.

- Its batches are numbered from 2^31 upwards, which leaves the lower half to code.
- It only ever adds to the end of a batch. Erasing writes a transform of zeros, which the map skips, and batches stay even when they are empty. An ID is therefore never given to another instance, not even after undoing.
- There is one batch per type and 256 m square, so areas can later be stored in separate files without changing any ID.
- `instances_changed` lists the IDs that changed, and the map updates only those.

A stroke of the brush in `editor/` is one undo step. The brush takes the nearest ground of these, and if there is none, it paints at the height of the node:

- collision shapes, found with a physics ray
- the triangles of visible meshes
- nodes with a method `get_intersection(from: Vector3, direction: Vector3) -> Vector3`, which returns the global position where a ray meets the ground, or one that isn't on the ray, such as `Vector3.INF`. This is for terrains that are shaped by a shader, which have no triangles to test. [Terrain3D](https://github.com/TokisanGames/Terrain3D) has this method already. A script needs `@tool` to be called in the editor.

## Drawing

A sparse grid on the XZ plane has cells of 1024 m, 256 m and 64 m. Each cell holds 4×4 cells of the next size, and only the smallest ones list instances.

- Cells are drawn as a whole, with one MultiMesh per type. When the camera comes closer than 1280 m to a 1024 m cell, or 320 m to a 256 m cell, its children are drawn instead. This keeps the number of draw calls low at every distance.
- The change happens within one frame, so a cell is never missing or drawn twice.
- `max_updates_per_frame` spreads this work over several frames. The first frame and teleports ignore it. Removing or restoring an instance in a 64 m cell always shows in the next frame.
- Every change uploads a new MultiMesh. Changing the mesh or a single transform of an existing one makes the renderer read its buffer back from the GPU, which stalls the frame.
- Everything runs on the CPU, because the Compatibility renderer has no compute shaders.

## Collision

Each instance near a collision target gets its own static body, so a body's `RID` identifies the instance. The set of bodies is updated when a target has moved 4 m. Until then, bodies reach 4 m further than `collision_distance`.

## Limits

- Instances don't follow the ground when it is changed later. Shape the terrain first.
- A dab of the brush ends after 50 ms, so it can place fewer instances where `get_intersection()` is slow.
- The brush places instances upright and has no slope limit. Single instances can't be selected or moved yet.
- Two people can't edit copies of the same `InstanceMapData` and merge them, because both copies hand out the same new IDs.
- The editor follows the camera of the 3D view that was used last, so other views show the same level of detail.
- Level of detail follows one camera, so split screen shares it.
- Detail levels switch at once, without a fade.
