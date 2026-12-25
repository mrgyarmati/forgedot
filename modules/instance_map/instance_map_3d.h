/**************************************************************************/
/*  instance_map_3d.h                                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "instance_map_data.h"
#include "instance_map_type.h"

#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "core/variant/typed_array.h"
#include "scene/3d/node_3d.h"

class Camera3D;

// Draws, collides and tracks very large numbers of static objects without one node each.
//
// Instances are rows in a batch's transform buffer. A sparse three-level grid over the XZ plane
// (64 m, 256 m and 1024 m squares) indexes them. The distance to the camera decides which level is
// drawn, with one MultiMesh per square and type, so draw calls stay low nearby and at the horizon.
class InstanceMap3D : public Node3D {
	GDCLASS(InstanceMap3D, Node3D);

public:
	static constexpr int STRIDE = 12; // Floats per transform, in MultiMesh buffer order.
	static constexpr int INDEX_BITS = 20;
	static constexpr int64_t MAX_BATCH_SIZE = int64_t(1) << INDEX_BITS;
	// Keeps every ID below 2^52, so that IDs survive a round trip through a double (in JSON, for example).
	static constexpr int64_t MAX_BATCHES = int64_t(1) << 32;

private:
	static constexpr int LEVELS = 3;
	static constexpr int CHILDREN_PER_SIDE = 4;
	static constexpr real_t LEVEL_SIZE[LEVELS] = { 64.0, 256.0, 1024.0 };
	// A square is replaced by its children when the camera is closer than this.
	static constexpr real_t SPLIT_DISTANCE[LEVELS] = { 0.0, 320.0, 1280.0 };
	// Extra distance before going back to a coarser state, so that nothing flickers at a border.
	static constexpr real_t HYSTERESIS = 16.0;
	static constexpr real_t CAMERA_STEP = 1.0;
	static constexpr real_t TELEPORT_DISTANCE = 256.0;
	static constexpr float MAX_COORDINATE = 1.0e6;

	enum Detail {
		DETAIL_NEAR,
		DETAIL_MID,
		DETAIL_FAR,
		DETAIL_HIDDEN,
	};

	struct Batch {
		int64_t id = 0;
		int type = 0;
		int count = 0;
		Vector<float> transforms;
	};

	struct InstanceRef {
		uint32_t slot = 0; // In `batches`.
		uint32_t index = 0;
	};

	// The drawn instances of one layer in one cell.
	struct Block {
		RID multimesh;
		RID instance;
		RID mesh;
		Detail detail = DETAIL_HIDDEN;
		bool shadows = false;
		bool dirty = false;
		bool urgent = false; // Must be redrawn in the next frame, whatever the budget.
	};

	// One square of the grid. Layers are numbered type * 2, plus 1 for removed instances.
	struct Cell {
		int level = 0;
		Vector2i coords;
		Cell *children[CHILDREN_PER_SIDE * CHILDREN_PER_SIDE] = {};
		LocalVector<uint32_t> counts; // Instances per layer, including those of child cells.
		LocalVector<Block> blocks;
		LocalVector<LocalVector<InstanceRef>> layers; // Only in level 0.
		bool split = false;
	};

	TypedArray<InstanceMapType> types;
	LocalVector<Ref<InstanceMapType>> type_cache;

	LocalVector<Batch *> batches;
	LocalVector<uint32_t> free_slots;
	HashMap<int64_t, uint32_t> batch_slots;
	HashMap<Vector2i, Cell *> roots;
	int64_t instance_count = 0;

	HashSet<int64_t> removed; // IDs. Kept when their batch is removed.

	Ref<InstanceMapData> data;
	HashSet<int64_t> data_batches; // Added from the data so far, including those removed again since.

	real_t distance_scale = 1.0;
	int max_updates_per_frame = 20000;

	Vector3 last_camera;
	bool drawn = false;
	bool draw_dirty = false;
	bool force_updates = false;
	int64_t update_budget = 0;

#ifndef PHYSICS_3D_DISABLED
	static constexpr real_t COLLIDER_STEP = 4.0;

	struct Collider {
		RID body;
		uint64_t pass = 0;
	};

	struct CollisionTarget {
		ObjectID id;
		Vector3 position;
		bool active = false;
	};

	HashMap<int64_t, Collider> colliders;
	HashMap<RID, int64_t> body_instances;
	LocalVector<CollisionTarget> collision_targets;
	real_t collision_distance = 32.0;
	uint32_t collision_layer = 1;
	uint64_t collider_pass = 0;
	bool colliders_dirty = false;

	void _create_collider(int64_t p_instance, const Batch &p_batch, int p_index);
	void _free_collider(int64_t p_instance);
	void _free_colliders();
	void _update_colliders();
#endif // PHYSICS_3D_DISABLED

	static _FORCE_INLINE_ int _layer(int p_type, bool p_removed) { return p_type * 2 + (p_removed ? 1 : 0); }
	static _FORCE_INLINE_ bool _is_hole(const Batch &p_batch, int p_index) { return is_hole(p_batch.transforms.ptr() + p_index * STRIDE); }
	static Transform3D _get_local_transform(const Batch &p_batch, int p_index);
	static Vector3 _get_local_origin(const Batch &p_batch, int p_index);
	static real_t _get_cell_distance(const Cell *p_cell, const Vector3 &p_position);

	const Batch *_find_instance(int64_t p_instance, int &r_index) const;
	Cell *_get_leaf(const Vector3 &p_origin, bool p_create, Cell **r_path = nullptr);
	void _add_ref(const Vector3 &p_origin, int p_layer, const InstanceRef &p_ref, bool p_urgent);
	void _remove_ref(const Vector3 &p_origin, int p_layer, const InstanceRef &p_ref, bool p_urgent);
	void _mark_drawn_cell(Cell **p_path, int p_layer, bool p_urgent);
	static void _free_cell(Cell *p_cell);

	template <typename F>
	void _visit_cell(const Cell *p_cell, const Vector3 &p_position, real_t p_radius, int p_type, F &p_visitor) const;
	template <typename F>
	void _visit(const Vector3 &p_position, real_t p_radius, int p_type, F p_visitor) const;

	bool _set_removed(int64_t p_instance);
	bool _clear_removed(int64_t p_instance);

	Detail _pick_detail(const InstanceMapType *p_type, bool p_removed, real_t p_distance, Detail p_current) const;
	static RID _pick_mesh(const InstanceMapType *p_type, bool p_removed, Detail p_detail, AABB &r_aabb);
	void _gather(const Cell *p_cell, int p_layer, const AABB &p_mesh_aabb, float *&r_write, AABB &r_aabb) const;
	void _build_block(Cell *p_cell, int p_layer, Block &p_block, const AABB &p_mesh_aabb);
	static void _free_block(Block &p_block);
	static void _free_blocks(Cell *p_cell);
	void _free_all_blocks();
	void _update_blocks(Cell *p_cell, real_t p_distance);
	void _update_cell(Cell *p_cell);
	void _update_drawing();
	template <typename F>
	static void _for_each_block(Cell *p_cell, F &p_function);

	void _types_changed();
	void _load_data();
	void _unload_data();
	void _update_data_batch(int64_t p_batch, const LocalVector<int> &p_indices);
	void _data_changed(const PackedInt64Array &p_instances);

protected:
	static void _bind_methods();
	void _notification(int p_what);

public:
#ifdef TOOLS_ENABLED
	static Camera3D *(*get_editor_camera_func)(); // Used by the editor.
#endif // TOOLS_ENABLED

	void set_types(const TypedArray<InstanceMapType> &p_types);
	TypedArray<InstanceMapType> get_types() const { return types; }

	void set_data(const Ref<InstanceMapData> &p_data);
	Ref<InstanceMapData> get_data() const { return data; }

	void set_distance_scale(real_t p_scale);
	real_t get_distance_scale() const { return distance_scale; }

	void set_max_updates_per_frame(int p_instances);
	int get_max_updates_per_frame() const { return max_updates_per_frame; }

	static PackedFloat32Array pack_transforms(const TypedArray<Transform3D> &p_transforms);
	static bool is_hole(const float *p_transform);
	static Error check_transforms(const PackedFloat32Array &p_transforms);
	static int64_t make_instance_id(int64_t p_batch, int64_t p_index);
	static int64_t get_instance_batch(int64_t p_instance);
	static int get_instance_index(int64_t p_instance);

	Error add_batch(int64_t p_batch, int p_type, const PackedFloat32Array &p_transforms);
	void remove_batch(int64_t p_batch);
	bool has_batch(int64_t p_batch) const;
	void clear();

	bool has_instance(int64_t p_instance) const;
	int get_instance_type(int64_t p_instance) const;
	Transform3D get_instance_transform(int64_t p_instance) const;
	int64_t get_instance_count() const { return instance_count; }

	bool remove_instance(int64_t p_instance);
	bool restore_instance(int64_t p_instance);
	bool is_instance_removed(int64_t p_instance) const;
	int get_removed_count() const { return removed.size(); }

	PackedByteArray get_state() const;
	Error set_state(const PackedByteArray &p_state);

	int64_t find_nearest_instance(const Vector3 &p_position, real_t p_radius, int p_type = -1) const;
	PackedInt64Array find_instances(const Vector3 &p_position, real_t p_radius, int p_type = -1) const;

	int get_drawn_multimesh_count() const;

#ifndef PHYSICS_3D_DISABLED
	void set_collision_distance(real_t p_distance);
	real_t get_collision_distance() const { return collision_distance; }

	void set_collision_layer(uint32_t p_layer);
	uint32_t get_collision_layer() const { return collision_layer; }

	void add_collision_target(Node3D *p_target);
	void remove_collision_target(Node3D *p_target);
	int64_t get_instance_from_body(const RID &p_body) const;
	int get_collider_count() const { return colliders.size(); }
#endif // PHYSICS_3D_DISABLED

	PackedStringArray get_configuration_warnings() const override;

	~InstanceMap3D();
};
