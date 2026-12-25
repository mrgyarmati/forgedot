/**************************************************************************/
/*  instance_map_3d.cpp                                                   */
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

#include "instance_map_3d.h"

#include "core/config/engine.h"
#include "core/io/marshalls.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "scene/3d/camera_3d.h"
#include "scene/main/viewport.h"
#include "scene/resources/3d/world_3d.h"
#include "servers/rendering/rendering_server.h"

#ifndef PHYSICS_3D_DISABLED
#include "servers/physics_3d/physics_server_3d.h"
#endif // PHYSICS_3D_DISABLED

static constexpr uint8_t STATE_MAGIC[4] = { 'I', 'M', 'A', 'P' };
static constexpr uint32_t STATE_VERSION = 1;
static constexpr int64_t STATE_HEADER_SIZE = 12;
static constexpr int64_t STATE_ENTRY_SIZE = 8;

static constexpr int64_t MAX_BUILT_IN_INSTANCES = 2000;

#ifdef TOOLS_ENABLED
Camera3D *(*InstanceMap3D::get_editor_camera_func)() = nullptr;
#endif // TOOLS_ENABLED

// Instance data.

bool InstanceMap3D::is_hole(const float *p_transform) {
	for (int row = 0; row < 3; row++) {
		for (int column = 0; column < 3; column++) {
			if (p_transform[row * 4 + column] != 0.0f) {
				return false;
			}
		}
	}
	return true;
}

static Transform3D unpack_transform(const float *p_transform) {
	const float *t = p_transform;
	return Transform3D(Basis(t[0], t[1], t[2], t[4], t[5], t[6], t[8], t[9], t[10]), Vector3(t[3], t[7], t[11]));
}

Error InstanceMap3D::check_transforms(const PackedFloat32Array &p_transforms) {
	ERR_FAIL_COND_V_MSG(p_transforms.size() % STRIDE != 0, ERR_INVALID_DATA, "The transforms must have 12 floats per instance.");
	const float *r = p_transforms.ptr();
	for (int64_t i = 0; i < p_transforms.size(); i++) {
		// Written so that NaN fails too.
		ERR_FAIL_COND_V_MSG(!(Math::abs(r[i]) <= MAX_COORDINATE), ERR_INVALID_DATA, vformat("Instance %d has an invalid transform.", i / STRIDE));
	}
	for (int64_t i = 0; i < p_transforms.size(); i += STRIDE) {
		ERR_FAIL_COND_V_MSG(!is_hole(r + i) && unpack_transform(r + i).basis.determinant() == 0.0, ERR_INVALID_DATA, vformat("Instance %d has a scale of zero on some axes only.", i / STRIDE));
	}
	return OK;
}

Transform3D InstanceMap3D::_get_local_transform(const Batch &p_batch, int p_index) {
	return unpack_transform(p_batch.transforms.ptr() + p_index * STRIDE);
}

Vector3 InstanceMap3D::_get_local_origin(const Batch &p_batch, int p_index) {
	const float *t = p_batch.transforms.ptr() + p_index * STRIDE;
	return Vector3(t[3], t[7], t[11]);
}

const InstanceMap3D::Batch *InstanceMap3D::_find_instance(int64_t p_instance, int &r_index) const {
	if (p_instance < 0) {
		return nullptr;
	}
	const uint32_t *slot = batch_slots.getptr(get_instance_batch(p_instance));
	if (!slot) {
		return nullptr;
	}
	const Batch *batch = batches[*slot];
	r_index = get_instance_index(p_instance);
	if (r_index >= batch->count || _is_hole(*batch, r_index)) {
		return nullptr;
	}
	return batch;
}

PackedFloat32Array InstanceMap3D::pack_transforms(const TypedArray<Transform3D> &p_transforms) {
	PackedFloat32Array packed;
	packed.resize(p_transforms.size() * STRIDE);
	float *w = packed.ptrw();
	for (int i = 0; i < p_transforms.size(); i++) {
		const Transform3D transform = p_transforms[i];
		for (int row = 0; row < 3; row++) {
			*w++ = transform.basis.rows[row].x;
			*w++ = transform.basis.rows[row].y;
			*w++ = transform.basis.rows[row].z;
			*w++ = transform.origin[row];
		}
	}
	return packed;
}

int64_t InstanceMap3D::make_instance_id(int64_t p_batch, int64_t p_index) {
	ERR_FAIL_COND_V(p_batch < 0 || p_batch >= MAX_BATCHES, -1);
	ERR_FAIL_COND_V(p_index < 0 || p_index >= MAX_BATCH_SIZE, -1);
	return (p_batch << INDEX_BITS) | p_index;
}

int64_t InstanceMap3D::get_instance_batch(int64_t p_instance) {
	return p_instance >> INDEX_BITS;
}

int InstanceMap3D::get_instance_index(int64_t p_instance) {
	return p_instance & (MAX_BATCH_SIZE - 1);
}

Error InstanceMap3D::add_batch(int64_t p_batch, int p_type, const PackedFloat32Array &p_transforms) {
	ERR_FAIL_COND_V(p_batch < 0 || p_batch >= MAX_BATCHES, ERR_INVALID_PARAMETER);
	ERR_FAIL_INDEX_V(p_type, (int)type_cache.size(), ERR_INVALID_PARAMETER);
	ERR_FAIL_COND_V_MSG(batch_slots.has(p_batch), ERR_ALREADY_EXISTS, vformat("Batch %d already exists.", p_batch));
	const int64_t count = p_transforms.size() / STRIDE;
	ERR_FAIL_COND_V_MSG(count > MAX_BATCH_SIZE, ERR_INVALID_DATA, vformat("A batch can have at most %d instances.", MAX_BATCH_SIZE));
	const Error error = check_transforms(p_transforms);
	if (error != OK) {
		return error;
	}

	Batch *batch = memnew(Batch);
	batch->id = p_batch;
	batch->type = p_type;
	batch->count = count;
	batch->transforms = p_transforms;

	InstanceRef ref;
	if (free_slots.is_empty()) {
		ref.slot = batches.size();
		batches.push_back(batch);
	} else {
		ref.slot = free_slots[free_slots.size() - 1];
		free_slots.resize(free_slots.size() - 1);
		batches[ref.slot] = batch;
	}
	batch_slots[p_batch] = ref.slot;

	for (int i = 0; i < count; i++) {
		if (_is_hole(*batch, i)) {
			continue;
		}
		const bool gone = !removed.is_empty() && removed.has(make_instance_id(p_batch, i));
		ref.index = i;
		_add_ref(_get_local_origin(*batch, i), _layer(p_type, gone), ref, false);
		instance_count++;
	}
#ifndef PHYSICS_3D_DISABLED
	colliders_dirty = true;
#endif // PHYSICS_3D_DISABLED
	return OK;
}

void InstanceMap3D::remove_batch(int64_t p_batch) {
	const uint32_t *slot_ptr = batch_slots.getptr(p_batch);
	ERR_FAIL_NULL_MSG(slot_ptr, vformat("Batch %d doesn't exist.", p_batch));
	const uint32_t slot = *slot_ptr;
	Batch *batch = batches[slot];

	// Filter each cell once, instead of searching it for every instance.
	HashSet<Cell *> visited;
	for (int i = 0; i < batch->count; i++) {
		if (_is_hole(*batch, i)) {
			continue;
		}
		instance_count--;
		Cell *path[LEVELS];
		Cell *leaf = _get_leaf(_get_local_origin(*batch, i), false, path);
		if (visited.has(leaf)) {
			continue;
		}
		visited.insert(leaf);
		for (int layer = _layer(batch->type, false); layer <= _layer(batch->type, true); layer++) {
			if (layer >= (int)leaf->layers.size()) {
				break;
			}
			LocalVector<InstanceRef> &refs = leaf->layers[layer];
			uint32_t kept = 0;
			for (uint32_t j = 0; j < refs.size(); j++) {
				if (refs[j].slot != slot) {
					refs[kept++] = refs[j];
				}
			}
			const uint32_t dropped = refs.size() - kept;
			if (dropped == 0) {
				continue;
			}
			refs.resize(kept);
			for (Cell *cell : path) {
				cell->counts[layer] -= dropped;
			}
			_mark_drawn_cell(path, layer, false);
		}
	}

#ifndef PHYSICS_3D_DISABLED
	LocalVector<int64_t> gone;
	for (const KeyValue<int64_t, Collider> &E : colliders) {
		if (get_instance_batch(E.key) == p_batch) {
			gone.push_back(E.key);
		}
	}
	for (const int64_t id : gone) {
		_free_collider(id);
	}
#endif // PHYSICS_3D_DISABLED

	batch_slots.erase(p_batch);
	batches[slot] = nullptr;
	free_slots.push_back(slot);
	memdelete(batch);
}

bool InstanceMap3D::has_batch(int64_t p_batch) const {
	return batch_slots.has(p_batch);
}

void InstanceMap3D::clear() {
	_free_all_blocks();
#ifndef PHYSICS_3D_DISABLED
	_free_colliders();
#endif // PHYSICS_3D_DISABLED
	for (const KeyValue<Vector2i, Cell *> &E : roots) {
		_free_cell(E.value);
	}
	roots.clear();
	for (Batch *batch : batches) {
		if (batch) {
			memdelete(batch);
		}
	}
	batches.clear();
	free_slots.clear();
	batch_slots.clear();
	instance_count = 0;
	removed.clear();
}

bool InstanceMap3D::has_instance(int64_t p_instance) const {
	int index;
	return _find_instance(p_instance, index) != nullptr;
}

int InstanceMap3D::get_instance_type(int64_t p_instance) const {
	int index;
	const Batch *batch = _find_instance(p_instance, index);
	return batch ? batch->type : -1;
}

Transform3D InstanceMap3D::get_instance_transform(int64_t p_instance) const {
	int index;
	const Batch *batch = _find_instance(p_instance, index);
	ERR_FAIL_NULL_V_MSG(batch, Transform3D(), vformat("Instance %d doesn't exist.", p_instance));
	const Transform3D local = _get_local_transform(*batch, index);
	return is_inside_tree() ? get_global_transform() * local : get_transform() * local;
}

// Grid.

InstanceMap3D::Cell *InstanceMap3D::_get_leaf(const Vector3 &p_origin, bool p_create, Cell **r_path) {
	const Vector2i leaf_coords(Math::floor(p_origin.x / LEVEL_SIZE[0]), Math::floor(p_origin.z / LEVEL_SIZE[0]));
	Cell *cell = nullptr;
	for (int level = LEVELS - 1; level >= 0; level--) {
		// Two bits per level, because every cell has 4x4 children. The shift rounds down for negatives too.
		const Vector2i coords(leaf_coords.x >> (2 * level), leaf_coords.y >> (2 * level));
		Cell *next = nullptr;
		Cell **link = nullptr;
		if (cell) {
			link = &cell->children[(coords.y & 3) * CHILDREN_PER_SIDE + (coords.x & 3)];
			next = *link;
		} else if (Cell **root = roots.getptr(coords)) {
			next = *root;
		}
		if (!next) {
			if (!p_create) {
				return nullptr;
			}
			next = memnew(Cell);
			next->level = level;
			next->coords = coords;
			if (link) {
				*link = next;
			} else {
				roots[coords] = next;
			}
		}
		cell = next;
		if (r_path) {
			r_path[level] = cell;
		}
	}
	return cell;
}

void InstanceMap3D::_mark_drawn_cell(Cell **p_path, int p_layer, bool p_urgent) {
	int level = LEVELS - 1;
	while (level > 0 && p_path[level]->split) {
		level--;
	}
	Cell *cell = p_path[level];
	if (cell->blocks.size() <= (uint32_t)p_layer) {
		cell->blocks.resize(p_layer + 1);
	}
	cell->blocks[p_layer].dirty = true;
	// Distant cells are large and a change there is hard to see, so they wait for the budget.
	cell->blocks[p_layer].urgent |= p_urgent && level == 0;
	draw_dirty = true;
}

void InstanceMap3D::_add_ref(const Vector3 &p_origin, int p_layer, const InstanceRef &p_ref, bool p_urgent) {
	Cell *path[LEVELS];
	Cell *leaf = _get_leaf(p_origin, true, path);
	if (leaf->layers.size() <= (uint32_t)p_layer) {
		leaf->layers.resize(p_layer + 1);
	}
	leaf->layers[p_layer].push_back(p_ref);
	for (Cell *cell : path) {
		while (cell->counts.size() <= (uint32_t)p_layer) {
			cell->counts.push_back(0);
		}
		cell->counts[p_layer]++;
	}
	_mark_drawn_cell(path, p_layer, p_urgent);
}

void InstanceMap3D::_remove_ref(const Vector3 &p_origin, int p_layer, const InstanceRef &p_ref, bool p_urgent) {
	Cell *path[LEVELS];
	Cell *leaf = _get_leaf(p_origin, false, path);
	ERR_FAIL_NULL(leaf);
	ERR_FAIL_UNSIGNED_INDEX((uint32_t)p_layer, leaf->layers.size());
	LocalVector<InstanceRef> &refs = leaf->layers[p_layer];
	for (uint32_t i = 0; i < refs.size(); i++) {
		if (refs[i].slot == p_ref.slot && refs[i].index == p_ref.index) {
			refs.remove_at_unordered(i);
			for (Cell *cell : path) {
				cell->counts[p_layer]--;
			}
			_mark_drawn_cell(path, p_layer, p_urgent);
			return;
		}
	}
	ERR_FAIL_MSG("Bug: an instance is missing from its cell.");
}

void InstanceMap3D::_free_cell(Cell *p_cell) {
	for (Cell *child : p_cell->children) {
		if (child) {
			_free_cell(child);
		}
	}
	memdelete(p_cell);
}

real_t InstanceMap3D::_get_cell_distance(const Cell *p_cell, const Vector3 &p_position) {
	const real_t size = LEVEL_SIZE[p_cell->level];
	const Vector2 position(p_position.x, p_position.z);
	const Vector2 corner = Vector2(p_cell->coords) * size;
	return position.distance_to(position.clamp(corner, corner + Vector2(size, size)));
}

template <typename F>
void InstanceMap3D::_visit_cell(const Cell *p_cell, const Vector3 &p_position, real_t p_radius, int p_type, F &p_visitor) const {
	if (_get_cell_distance(p_cell, p_position) > p_radius) {
		return;
	}
	for (const Cell *child : p_cell->children) {
		if (child) {
			_visit_cell(child, p_position, p_radius, p_type, p_visitor);
		}
	}
	for (uint32_t layer = 0; layer < p_cell->layers.size(); layer += 2) {
		if (p_type >= 0 && layer != (uint32_t)_layer(p_type, false)) {
			continue;
		}
		for (const InstanceRef &ref : p_cell->layers[layer]) {
			const Batch &batch = *batches[ref.slot];
			p_visitor(batch, (int)ref.index, _get_local_origin(batch, ref.index));
		}
	}
}

// Calls the visitor for every remaining instance in the cells that the radius touches.
template <typename F>
void InstanceMap3D::_visit(const Vector3 &p_position, real_t p_radius, int p_type, F p_visitor) const {
	for (const KeyValue<Vector2i, Cell *> &E : roots) {
		_visit_cell(E.value, p_position, p_radius, p_type, p_visitor);
	}
}

int64_t InstanceMap3D::find_nearest_instance(const Vector3 &p_position, real_t p_radius, int p_type) const {
	ERR_FAIL_COND_V(!p_position.is_finite() || !(p_radius >= 0.0), -1);
	const Vector3 center = (is_inside_tree() ? get_global_transform() : get_transform()).affine_inverse().xform(p_position);
	int64_t nearest = -1;
	real_t nearest_distance = p_radius * p_radius;
	_visit(center, p_radius, p_type, [&](const Batch &p_batch, int p_index, const Vector3 &p_origin) {
		const real_t distance = center.distance_squared_to(p_origin);
		if (distance > nearest_distance) {
			return;
		}
		const int64_t id = make_instance_id(p_batch.id, p_index);
		// Break ties by ID, so that every peer finds the same instance.
		if (distance < nearest_distance || nearest < 0 || id < nearest) {
			nearest = id;
			nearest_distance = distance;
		}
	});
	return nearest;
}

PackedInt64Array InstanceMap3D::find_instances(const Vector3 &p_position, real_t p_radius, int p_type) const {
	PackedInt64Array found;
	ERR_FAIL_COND_V(!p_position.is_finite() || !(p_radius >= 0.0), found);
	const Vector3 center = (is_inside_tree() ? get_global_transform() : get_transform()).affine_inverse().xform(p_position);
	_visit(center, p_radius, p_type, [&](const Batch &p_batch, int p_index, const Vector3 &p_origin) {
		if (center.distance_squared_to(p_origin) <= p_radius * p_radius) {
			found.push_back(make_instance_id(p_batch.id, p_index));
		}
	});
	found.sort();
	return found;
}

// Removing and restoring.

bool InstanceMap3D::_set_removed(int64_t p_instance) {
	if (removed.has(p_instance)) {
		return false;
	}
	int index;
	const Batch *batch = _find_instance(p_instance, index);
	if (!batch && batch_slots.has(get_instance_batch(p_instance))) {
		return false;
	}
	removed.insert(p_instance);
	if (batch) {
		const InstanceRef ref = { batch_slots[batch->id], (uint32_t)index };
		const Vector3 origin = _get_local_origin(*batch, index);
		_remove_ref(origin, _layer(batch->type, false), ref, true);
		_add_ref(origin, _layer(batch->type, true), ref, true);
	}
#ifndef PHYSICS_3D_DISABLED
	_free_collider(p_instance);
#endif // PHYSICS_3D_DISABLED
	return true;
}

bool InstanceMap3D::_clear_removed(int64_t p_instance) {
	if (!removed.erase(p_instance)) {
		return false;
	}
	int index;
	const Batch *batch = _find_instance(p_instance, index);
	if (batch) {
		const InstanceRef ref = { batch_slots[batch->id], (uint32_t)index };
		const Vector3 origin = _get_local_origin(*batch, index);
		_remove_ref(origin, _layer(batch->type, true), ref, true);
		_add_ref(origin, _layer(batch->type, false), ref, true);
#ifndef PHYSICS_3D_DISABLED
		colliders_dirty = true;
#endif // PHYSICS_3D_DISABLED
	}
	return true;
}

bool InstanceMap3D::remove_instance(int64_t p_instance) {
	ERR_FAIL_COND_V(p_instance < 0 || p_instance >= (MAX_BATCHES << INDEX_BITS), false);
	if (!_set_removed(p_instance)) {
		return false;
	}
	emit_signal(SNAME("instance_removed"), p_instance);
	return true;
}

bool InstanceMap3D::restore_instance(int64_t p_instance) {
	if (!_clear_removed(p_instance)) {
		return false;
	}
	emit_signal(SNAME("instance_restored"), p_instance);
	return true;
}

bool InstanceMap3D::is_instance_removed(int64_t p_instance) const {
	return removed.has(p_instance);
}

PackedByteArray InstanceMap3D::get_state() const {
	LocalVector<int64_t> ids;
	ids.reserve(removed.size());
	for (const int64_t id : removed) {
		ids.push_back(id);
	}
	ids.sort();

	PackedByteArray state;
	state.resize(STATE_HEADER_SIZE + ids.size() * STATE_ENTRY_SIZE);
	uint8_t *w = state.ptrw();
	memcpy(w, STATE_MAGIC, sizeof(STATE_MAGIC));
	encode_uint32(STATE_VERSION, w + 4);
	encode_uint32(ids.size(), w + 8);
	w += STATE_HEADER_SIZE;
	for (const int64_t id : ids) {
		encode_uint64(id, w);
		w += STATE_ENTRY_SIZE;
	}
	return state;
}

Error InstanceMap3D::set_state(const PackedByteArray &p_state) {
	// The state may come from the network, so check all of it before changing anything.
	ERR_FAIL_COND_V(p_state.size() < STATE_HEADER_SIZE, ERR_INVALID_DATA);
	const uint8_t *r = p_state.ptr();
	ERR_FAIL_COND_V_MSG(memcmp(r, STATE_MAGIC, sizeof(STATE_MAGIC)) != 0, ERR_INVALID_DATA, "This isn't an InstanceMap3D state.");
	ERR_FAIL_COND_V_MSG(decode_uint32(r + 4) != STATE_VERSION, ERR_FILE_UNRECOGNIZED, "This InstanceMap3D state has an unsupported version.");
	const int64_t count = decode_uint32(r + 8);
	ERR_FAIL_COND_V(p_state.size() != STATE_HEADER_SIZE + count * STATE_ENTRY_SIZE, ERR_INVALID_DATA);
	r += STATE_HEADER_SIZE;
	int64_t previous = -1;
	for (int64_t i = 0; i < count; i++) {
		const uint64_t id = decode_uint64(r + i * STATE_ENTRY_SIZE);
		ERR_FAIL_COND_V(id >= uint64_t(MAX_BATCHES << INDEX_BITS), ERR_INVALID_DATA);
		ERR_FAIL_COND_V((int64_t)id <= previous, ERR_INVALID_DATA);
		previous = id;
	}

	LocalVector<int64_t> old_ids;
	old_ids.reserve(removed.size());
	for (const int64_t id : removed) {
		old_ids.push_back(id);
	}
	for (const int64_t id : old_ids) {
		_clear_removed(id);
	}
	for (int64_t i = 0; i < count; i++) {
		_set_removed(decode_uint64(r + i * STATE_ENTRY_SIZE));
	}
	return OK;
}

// Drawing.

InstanceMap3D::Detail InstanceMap3D::_pick_detail(const InstanceMapType *p_type, bool p_removed, real_t p_distance, Detail p_current) const {
	const real_t mid_distance = p_type->get_mid_distance() * distance_scale;
	const real_t far_distance = p_type->get_far_distance() * distance_scale;
	const real_t visible_distance = p_type->get_visible_distance() * distance_scale;
	const auto pick = [&](real_t p_at) {
		if ((visible_distance > 0.0 && p_at >= visible_distance) || (p_removed && p_at >= far_distance)) {
			return DETAIL_HIDDEN;
		}
		if (p_removed) {
			return DETAIL_NEAR;
		}
		return p_at >= far_distance ? DETAIL_FAR : (p_at >= mid_distance ? DETAIL_MID : DETAIL_NEAR);
	};
	return CLAMP(p_current, pick(p_distance - HYSTERESIS), pick(p_distance));
}

RID InstanceMap3D::_pick_mesh(const InstanceMapType *p_type, bool p_removed, Detail p_detail, AABB &r_aabb) {
	Ref<Mesh> mesh;
	if (p_removed) {
		mesh = p_type->get_removed_mesh();
	} else {
		if (p_detail == DETAIL_FAR) {
			mesh = p_type->get_far_mesh();
		}
		if (mesh.is_null() && p_detail >= DETAIL_MID) {
			mesh = p_type->get_mid_mesh();
		}
		if (mesh.is_null()) {
			mesh = p_type->get_mesh();
		}
	}
	if (mesh.is_null()) {
		return RID();
	}
	r_aabb = mesh->get_aabb();
	return mesh->get_rid();
}

void InstanceMap3D::_gather(const Cell *p_cell, int p_layer, const AABB &p_mesh_aabb, float *&r_write, AABB &r_aabb) const {
	if (p_layer >= (int)p_cell->counts.size() || p_cell->counts[p_layer] == 0) {
		return;
	}
	for (const Cell *child : p_cell->children) {
		if (child) {
			_gather(child, p_layer, p_mesh_aabb, r_write, r_aabb);
		}
	}
	if (p_cell->level > 0) {
		return;
	}
	const AABB empty;
	for (const InstanceRef &ref : p_cell->layers[p_layer]) {
		const Batch &batch = *batches[ref.slot];
		memcpy(r_write, batch.transforms.ptr() + ref.index * STRIDE, STRIDE * sizeof(float));
		r_write += STRIDE;
		const AABB aabb = _get_local_transform(batch, ref.index).xform(p_mesh_aabb);
		if (r_aabb == empty) {
			r_aabb = aabb;
		} else {
			r_aabb.merge_with(aabb);
		}
	}
}

void InstanceMap3D::_build_block(Cell *p_cell, int p_layer, Block &p_block, const AABB &p_mesh_aabb) {
	const uint32_t count = p_cell->counts[p_layer];
	Vector<float> buffer;
	buffer.resize(count * STRIDE);
	float *write = buffer.ptrw();
	AABB aabb;
	_gather(p_cell, p_layer, p_mesh_aabb, write, aabb);

	// Always upload to a new MultiMesh. Changing the mesh or single instances of an existing one makes
	// the renderer read its buffer back from the GPU, which stalls the frame.
	RenderingServer *rs = RS::get_singleton();
	_free_block(p_block);
	p_block.multimesh = rs->multimesh_create();
	rs->multimesh_allocate_data(p_block.multimesh, count, RSE::MULTIMESH_TRANSFORM_3D);
	rs->multimesh_set_mesh(p_block.multimesh, p_block.mesh);
	rs->multimesh_set_custom_aabb(p_block.multimesh, aabb);
	rs->multimesh_set_buffer(p_block.multimesh, buffer);
	p_block.instance = rs->instance_create2(p_block.multimesh, get_world_3d()->get_scenario());
	rs->instance_set_transform(p_block.instance, get_global_transform());
	rs->instance_geometry_set_cast_shadows_setting(p_block.instance, p_block.shadows ? RSE::SHADOW_CASTING_SETTING_ON : RSE::SHADOW_CASTING_SETTING_OFF);
	update_budget -= count;
}

void InstanceMap3D::_free_block(Block &p_block) {
	if (p_block.instance.is_valid()) {
		RS::get_singleton()->free_rid(p_block.instance);
		RS::get_singleton()->free_rid(p_block.multimesh);
		p_block.instance = RID();
		p_block.multimesh = RID();
	}
}

template <typename F>
void InstanceMap3D::_for_each_block(Cell *p_cell, F &p_function) {
	for (Block &block : p_cell->blocks) {
		if (block.instance.is_valid()) {
			p_function(block);
		}
	}
	for (Cell *child : p_cell->children) {
		if (child) {
			_for_each_block(child, p_function);
		}
	}
}

// Frees everything drawn for a cell and its children, and forgets its state.
void InstanceMap3D::_free_blocks(Cell *p_cell) {
	for (Block &block : p_cell->blocks) {
		_free_block(block);
	}
	p_cell->blocks.clear();
	if (p_cell->split) {
		p_cell->split = false;
		for (Cell *child : p_cell->children) {
			if (child) {
				_free_blocks(child);
			}
		}
	}
}

void InstanceMap3D::_free_all_blocks() {
	for (const KeyValue<Vector2i, Cell *> &E : roots) {
		_free_blocks(E.value);
	}
	drawn = false;
}

void InstanceMap3D::_update_blocks(Cell *p_cell, real_t p_distance) {
	if (p_cell->blocks.size() < p_cell->counts.size()) {
		p_cell->blocks.resize(p_cell->counts.size());
	}
	for (uint32_t layer = 0; layer < p_cell->counts.size(); layer++) {
		Block &block = p_cell->blocks[layer];
		const bool gone = layer & 1;
		const InstanceMapType *type = layer / 2 < type_cache.size() ? type_cache[layer / 2].ptr() : nullptr;

		Detail detail = DETAIL_HIDDEN;
		RID mesh;
		AABB mesh_aabb;
		if (type && p_cell->counts[layer] > 0) {
			detail = _pick_detail(type, gone, p_distance, block.detail);
			if (detail != DETAIL_HIDDEN) {
				mesh = _pick_mesh(type, gone, detail, mesh_aabb);
			}
		}
		if (mesh.is_null()) {
			_free_block(block);
			block = Block();
			continue;
		}

		const real_t shadow_distance = type->get_shadow_distance() * distance_scale;
		const bool shadows = shadow_distance > 0.0 && p_distance < shadow_distance + (block.shadows ? HYSTERESIS : 0.0);
		if (block.instance.is_null() || block.dirty || block.mesh != mesh) {
			if (!force_updates && !block.urgent && update_budget <= 0) {
				draw_dirty = true;
				continue;
			}
			block.mesh = mesh;
			block.shadows = shadows;
			_build_block(p_cell, layer, block, mesh_aabb);
			block.dirty = false;
			block.urgent = false;
		} else if (block.shadows != shadows) {
			block.shadows = shadows;
			RS::get_singleton()->instance_geometry_set_cast_shadows_setting(block.instance, shadows ? RSE::SHADOW_CASTING_SETTING_ON : RSE::SHADOW_CASTING_SETTING_OFF);
		}
		block.detail = detail;
	}
}

void InstanceMap3D::_update_cell(Cell *p_cell) {
	const real_t distance = _get_cell_distance(p_cell, last_camera);
	const bool split = p_cell->level > 0 && distance < SPLIT_DISTANCE[p_cell->level] + (p_cell->split ? HYSTERESIS : 0.0);
	bool swap = split != p_cell->split;
	if (swap && !force_updates && update_budget <= 0) {
		draw_dirty = true;
		swap = false;
	}

	// Finish a swap within the frame, so that the cell is never missing or drawn twice.
	const bool was_forced = force_updates;
	force_updates |= swap;
	if (swap) {
		if (split) {
			for (Block &block : p_cell->blocks) {
				_free_block(block);
			}
			p_cell->blocks.clear();
			p_cell->split = true;
		} else {
			_free_blocks(p_cell);
		}
	}
	if (p_cell->split) {
		for (Cell *child : p_cell->children) {
			if (child) {
				_update_cell(child);
			}
		}
	} else {
		_update_blocks(p_cell, distance);
	}
	force_updates = was_forced;
}

void InstanceMap3D::_update_drawing() {
	if (instance_count == 0 && !draw_dirty) {
		return;
	}
	const Camera3D *camera = nullptr;
#ifdef TOOLS_ENABLED
	if (is_part_of_edited_scene()) {
		camera = get_editor_camera_func ? get_editor_camera_func() : nullptr;
	} else
#endif // TOOLS_ENABLED
	{
		camera = get_viewport()->get_camera_3d();
	}
	if (!camera || !is_visible_in_tree()) {
		return;
	}
	const Vector3 position = get_global_transform().affine_inverse().xform(camera->get_global_position());
	const real_t moved = position.distance_to(last_camera);
	if (drawn && !draw_dirty && moved < CAMERA_STEP) {
		return;
	}
	last_camera = position;
	draw_dirty = false;
	update_budget = max_updates_per_frame;
	// Loading screens and teleports hide a slow frame better than a forest that appears bit by bit.
	force_updates = !drawn || moved > TELEPORT_DISTANCE;
	for (const KeyValue<Vector2i, Cell *> &E : roots) {
		_update_cell(E.value);
	}
	force_updates = false;
	drawn = instance_count > 0;
}

int InstanceMap3D::get_drawn_multimesh_count() const {
	int count = 0;
	const auto add = [&](Block &p_block) {
		count++;
	};
	for (const KeyValue<Vector2i, Cell *> &E : roots) {
		_for_each_block(E.value, add);
	}
	return count;
}

// Collision.

#ifndef PHYSICS_3D_DISABLED
void InstanceMap3D::_create_collider(int64_t p_instance, const Batch &p_batch, int p_index) {
	const Ref<InstanceMapType> &type = type_cache[p_batch.type];
	const Transform3D transform = get_global_transform() * _get_local_transform(p_batch, p_index);
	const Transform3D scale(Basis::from_scale(transform.basis.get_scale()), Vector3());

	// Bodies can't be scaled, so the scale goes to the shape.
	PhysicsServer3D *ps = PhysicsServer3D::get_singleton();
	Collider collider;
	collider.body = ps->body_create();
	ps->body_set_mode(collider.body, PS3DE::BODY_MODE_STATIC);
	ps->body_attach_object_instance_id(collider.body, get_instance_id());
	ps->body_set_collision_layer(collider.body, collision_layer);
	ps->body_set_collision_mask(collider.body, 0);
	ps->body_add_shape(collider.body, type->get_shape()->get_rid(), scale * type->get_shape_transform());
	ps->body_set_state(collider.body, PS3DE::BODY_STATE_TRANSFORM, transform.orthonormalized());
	ps->body_set_space(collider.body, get_world_3d()->get_space());

	collider.pass = collider_pass;
	colliders[p_instance] = collider;
	body_instances[collider.body] = p_instance;
}

void InstanceMap3D::_free_collider(int64_t p_instance) {
	const Collider *collider = colliders.getptr(p_instance);
	if (!collider) {
		return;
	}
	body_instances.erase(collider->body);
	PhysicsServer3D::get_singleton()->free_rid(collider->body);
	colliders.erase(p_instance);
}

void InstanceMap3D::_free_colliders() {
	for (const KeyValue<int64_t, Collider> &E : colliders) {
		PhysicsServer3D::get_singleton()->free_rid(E.value.body);
	}
	colliders.clear();
	body_instances.clear();
	colliders_dirty = true;
}

void InstanceMap3D::_update_colliders() {
	bool changed = colliders_dirty;
	for (uint32_t i = 0; i < collision_targets.size();) {
		CollisionTarget &target = collision_targets[i];
		const Node3D *node = ObjectDB::get_instance<Node3D>(target.id);
		if (!node) {
			collision_targets.remove_at_unordered(i);
			changed = true;
			continue;
		}
		const bool active = node->is_inside_tree();
		if (active != target.active || (active && node->get_global_position().distance_to(target.position) > COLLIDER_STEP)) {
			changed = true;
		}
		i++;
	}
	if (!changed) {
		return;
	}
	colliders_dirty = false;
	collider_pass++;

	const Transform3D to_local = get_global_transform().affine_inverse();
	// Targets can move this much further before the next update.
	const real_t radius = collision_distance + COLLIDER_STEP;
	for (CollisionTarget &target : collision_targets) {
		const Node3D *node = ObjectDB::get_instance<Node3D>(target.id);
		target.active = node->is_inside_tree();
		if (!target.active) {
			continue;
		}
		target.position = node->get_global_position();
		const Vector3 center = to_local.xform(target.position);
		for (uint32_t type = 0; type < type_cache.size(); type++) {
			if (type_cache[type].is_null() || type_cache[type]->get_shape().is_null()) {
				continue;
			}
			_visit(center, radius, type, [&](const Batch &p_batch, int p_index, const Vector3 &p_origin) {
				if (Vector2(p_origin.x - center.x, p_origin.z - center.z).length_squared() > radius * radius) {
					return;
				}
				const int64_t id = make_instance_id(p_batch.id, p_index);
				Collider *collider = colliders.getptr(id);
				if (collider) {
					collider->pass = collider_pass;
				} else {
					_create_collider(id, p_batch, p_index);
				}
			});
		}
	}

	LocalVector<int64_t> unused;
	for (const KeyValue<int64_t, Collider> &E : colliders) {
		if (E.value.pass != collider_pass) {
			unused.push_back(E.key);
		}
	}
	for (const int64_t id : unused) {
		_free_collider(id);
	}
}

void InstanceMap3D::set_collision_distance(real_t p_distance) {
	collision_distance = MAX(p_distance, (real_t)0.0);
	colliders_dirty = true;
}

void InstanceMap3D::set_collision_layer(uint32_t p_layer) {
	collision_layer = p_layer;
	for (const KeyValue<int64_t, Collider> &E : colliders) {
		PhysicsServer3D::get_singleton()->body_set_collision_layer(E.value.body, collision_layer);
	}
}

void InstanceMap3D::add_collision_target(Node3D *p_target) {
	ERR_FAIL_NULL(p_target);
	for (const CollisionTarget &target : collision_targets) {
		if (target.id == p_target->get_instance_id()) {
			return;
		}
	}
	CollisionTarget target;
	target.id = p_target->get_instance_id();
	collision_targets.push_back(target);
	colliders_dirty = true;
}

void InstanceMap3D::remove_collision_target(Node3D *p_target) {
	ERR_FAIL_NULL(p_target);
	for (uint32_t i = 0; i < collision_targets.size(); i++) {
		if (collision_targets[i].id == p_target->get_instance_id()) {
			collision_targets.remove_at_unordered(i);
			colliders_dirty = true;
			return;
		}
	}
}

int64_t InstanceMap3D::get_instance_from_body(const RID &p_body) const {
	const int64_t *id = body_instances.getptr(p_body);
	return id ? *id : -1;
}
#endif // PHYSICS_3D_DISABLED

// Node.

void InstanceMap3D::_types_changed() {
	_free_all_blocks();
	draw_dirty = true;
#ifndef PHYSICS_3D_DISABLED
	_free_colliders();
#endif // PHYSICS_3D_DISABLED
}

void InstanceMap3D::set_types(const TypedArray<InstanceMapType> &p_types) {
	const Callable changed = callable_mp(this, &InstanceMap3D::_types_changed);
	// Stop using the old meshes and shapes while they still exist.
	_types_changed();
	for (const Ref<InstanceMapType> &type : type_cache) {
		if (type.is_valid()) {
			type->disconnect_changed(changed);
		}
	}
	types = p_types;
	type_cache.clear();
	for (int i = 0; i < types.size(); i++) {
		const Ref<InstanceMapType> type = types[i];
		type_cache.push_back(type);
		if (type.is_valid()) {
			type->connect_changed(changed, CONNECT_REFERENCE_COUNTED);
		}
	}
	_load_data();
}

// Adds the batches of the data that aren't known yet and whose type exists.
void InstanceMap3D::_load_data() {
	if (data.is_null()) {
		return;
	}
	for (const int64_t id : data->get_batches()) {
		const int type = data->get_batch_type(id);
		if (!data_batches.has(id) && type < (int)type_cache.size() && add_batch(id, type, data->get_batch_transforms(id)) == OK) {
			data_batches.insert(id);
		}
	}
}

void InstanceMap3D::_unload_data() {
	for (const int64_t id : data_batches) {
		if (has_batch(id)) {
			remove_batch(id);
		}
	}
	data_batches.clear();
}

// Replaces a loaded batch by its current version in the data, which differs only at the given indices.
void InstanceMap3D::_update_data_batch(int64_t p_batch, const LocalVector<int> &p_indices) {
	InstanceRef ref;
	ref.slot = batch_slots[p_batch];
	Batch &batch = *batches[ref.slot];
	const auto get_layer = [&](int p_index) {
		return _layer(batch.type, !removed.is_empty() && removed.has(make_instance_id(p_batch, p_index)));
	};
	for (const int index : p_indices) {
		if (index >= batch.count || _is_hole(batch, index)) {
			continue;
		}
		ref.index = index;
		_remove_ref(_get_local_origin(batch, index), get_layer(index), ref, true);
		instance_count--;
#ifndef PHYSICS_3D_DISABLED
		_free_collider(make_instance_id(p_batch, index));
#endif // PHYSICS_3D_DISABLED
	}
	batch.transforms = data->get_batch_transforms(p_batch);
	batch.count = batch.transforms.size() / STRIDE;
	for (const int index : p_indices) {
		if (_is_hole(batch, index)) {
			continue;
		}
		ref.index = index;
		_add_ref(_get_local_origin(batch, index), get_layer(index), ref, true);
		instance_count++;
	}
#ifndef PHYSICS_3D_DISABLED
	colliders_dirty = true;
#endif // PHYSICS_3D_DISABLED
}

void InstanceMap3D::_data_changed(const PackedInt64Array &p_instances) {
	if (p_instances.is_empty()) {
		_unload_data();
	} else {
		PackedInt64Array ids = p_instances;
		ids.sort();
		LocalVector<int> indices;
		for (int64_t i = 0; i < ids.size(); i++) {
			const int64_t batch = get_instance_batch(ids[i]);
			if (i == 0 || ids[i] != ids[i - 1]) {
				indices.push_back(get_instance_index(ids[i]));
			}
			if (i + 1 == ids.size() || get_instance_batch(ids[i + 1]) != batch) {
				if (data_batches.has(batch) && has_batch(batch)) {
					_update_data_batch(batch, indices);
				}
				indices.clear();
			}
		}
	}
	_load_data();
	update_configuration_warnings();
}

void InstanceMap3D::set_data(const Ref<InstanceMapData> &p_data) {
	if (data == p_data) {
		return;
	}
	const Callable changed = callable_mp(this, &InstanceMap3D::_data_changed);
	if (data.is_valid()) {
		data->disconnect(SNAME("instances_changed"), changed);
	}
	_unload_data();
	data = p_data;
	if (data.is_valid()) {
		data->connect(SNAME("instances_changed"), changed);
	}
	_load_data();
	update_configuration_warnings();
}

PackedStringArray InstanceMap3D::get_configuration_warnings() const {
	PackedStringArray warnings = Node3D::get_configuration_warnings();
	if (data.is_valid() && data->is_built_in() && data->get_instance_count() > MAX_BUILT_IN_INSTANCES) {
		warnings.push_back(RTR("The placed instances are saved inside the scene file, which makes it large and slow to save. Save the Data property as a separate \".res\" file."));
	}
	return warnings;
}

void InstanceMap3D::set_distance_scale(real_t p_scale) {
	distance_scale = MAX(p_scale, (real_t)0.01);
	draw_dirty = true;
}

void InstanceMap3D::set_max_updates_per_frame(int p_instances) {
	max_updates_per_frame = MAX(p_instances, 1);
}

void InstanceMap3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_WORLD: {
			set_notify_transform(true);
			set_process_internal(true);
#ifndef PHYSICS_3D_DISABLED
			// Colliders are for the running game. The editor would only waste time on them.
			set_physics_process_internal(!Engine::get_singleton()->is_editor_hint());
#endif // PHYSICS_3D_DISABLED
		} break;

		case NOTIFICATION_EXIT_WORLD: {
			_free_all_blocks();
#ifndef PHYSICS_3D_DISABLED
			_free_colliders();
#endif // PHYSICS_3D_DISABLED
		} break;

		case NOTIFICATION_TRANSFORM_CHANGED: {
			const Transform3D transform = get_global_transform();
			const auto move = [&](Block &p_block) {
				RS::get_singleton()->instance_set_transform(p_block.instance, transform);
			};
			for (const KeyValue<Vector2i, Cell *> &E : roots) {
				_for_each_block(E.value, move);
			}
			draw_dirty = true;
#ifndef PHYSICS_3D_DISABLED
			_free_colliders();
#endif // PHYSICS_3D_DISABLED
		} break;

		case NOTIFICATION_VISIBILITY_CHANGED: {
			if (is_inside_tree() && !is_visible_in_tree()) {
				_free_all_blocks();
			}
		} break;

		case NOTIFICATION_INTERNAL_PROCESS: {
			_update_drawing();
		} break;

#ifndef PHYSICS_3D_DISABLED
		case NOTIFICATION_INTERNAL_PHYSICS_PROCESS: {
			_update_colliders();
		} break;
#endif // PHYSICS_3D_DISABLED
	}
}

void InstanceMap3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_types", "types"), &InstanceMap3D::set_types);
	ClassDB::bind_method(D_METHOD("get_types"), &InstanceMap3D::get_types);
	ClassDB::bind_method(D_METHOD("set_data", "data"), &InstanceMap3D::set_data);
	ClassDB::bind_method(D_METHOD("get_data"), &InstanceMap3D::get_data);
	ClassDB::bind_method(D_METHOD("set_distance_scale", "scale"), &InstanceMap3D::set_distance_scale);
	ClassDB::bind_method(D_METHOD("get_distance_scale"), &InstanceMap3D::get_distance_scale);
	ClassDB::bind_method(D_METHOD("set_max_updates_per_frame", "instances"), &InstanceMap3D::set_max_updates_per_frame);
	ClassDB::bind_method(D_METHOD("get_max_updates_per_frame"), &InstanceMap3D::get_max_updates_per_frame);

	ClassDB::bind_static_method("InstanceMap3D", D_METHOD("pack_transforms", "transforms"), &InstanceMap3D::pack_transforms);
	ClassDB::bind_static_method("InstanceMap3D", D_METHOD("make_instance_id", "batch", "index"), &InstanceMap3D::make_instance_id);
	ClassDB::bind_static_method("InstanceMap3D", D_METHOD("get_instance_batch", "instance"), &InstanceMap3D::get_instance_batch);
	ClassDB::bind_static_method("InstanceMap3D", D_METHOD("get_instance_index", "instance"), &InstanceMap3D::get_instance_index);

	ClassDB::bind_method(D_METHOD("add_batch", "batch", "type", "transforms"), &InstanceMap3D::add_batch);
	ClassDB::bind_method(D_METHOD("remove_batch", "batch"), &InstanceMap3D::remove_batch);
	ClassDB::bind_method(D_METHOD("has_batch", "batch"), &InstanceMap3D::has_batch);
	ClassDB::bind_method(D_METHOD("clear"), &InstanceMap3D::clear);

	ClassDB::bind_method(D_METHOD("has_instance", "instance"), &InstanceMap3D::has_instance);
	ClassDB::bind_method(D_METHOD("get_instance_type", "instance"), &InstanceMap3D::get_instance_type);
	ClassDB::bind_method(D_METHOD("get_instance_transform", "instance"), &InstanceMap3D::get_instance_transform);
	ClassDB::bind_method(D_METHOD("get_instance_count"), &InstanceMap3D::get_instance_count);

	ClassDB::bind_method(D_METHOD("remove_instance", "instance"), &InstanceMap3D::remove_instance);
	ClassDB::bind_method(D_METHOD("restore_instance", "instance"), &InstanceMap3D::restore_instance);
	ClassDB::bind_method(D_METHOD("is_instance_removed", "instance"), &InstanceMap3D::is_instance_removed);
	ClassDB::bind_method(D_METHOD("get_removed_count"), &InstanceMap3D::get_removed_count);
	ClassDB::bind_method(D_METHOD("get_state"), &InstanceMap3D::get_state);
	ClassDB::bind_method(D_METHOD("set_state", "state"), &InstanceMap3D::set_state);

	ClassDB::bind_method(D_METHOD("find_nearest_instance", "position", "radius", "type"), &InstanceMap3D::find_nearest_instance, DEFVAL(-1));
	ClassDB::bind_method(D_METHOD("find_instances", "position", "radius", "type"), &InstanceMap3D::find_instances, DEFVAL(-1));
	ClassDB::bind_method(D_METHOD("get_drawn_multimesh_count"), &InstanceMap3D::get_drawn_multimesh_count);

	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "types", PROPERTY_HINT_ARRAY_TYPE, MAKE_RESOURCE_TYPE_HINT(InstanceMapType::get_class_static())), "set_types", "get_types");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "data", PROPERTY_HINT_RESOURCE_TYPE, InstanceMapData::get_class_static()), "set_data", "get_data");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "distance_scale", PROPERTY_HINT_RANGE, "0.1,4,0.05,or_greater"), "set_distance_scale", "get_distance_scale");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "max_updates_per_frame", PROPERTY_HINT_RANGE, "1000,100000,1000,or_greater"), "set_max_updates_per_frame", "get_max_updates_per_frame");

#ifndef PHYSICS_3D_DISABLED
	ClassDB::bind_method(D_METHOD("set_collision_distance", "distance"), &InstanceMap3D::set_collision_distance);
	ClassDB::bind_method(D_METHOD("get_collision_distance"), &InstanceMap3D::get_collision_distance);
	ClassDB::bind_method(D_METHOD("set_collision_layer", "layer"), &InstanceMap3D::set_collision_layer);
	ClassDB::bind_method(D_METHOD("get_collision_layer"), &InstanceMap3D::get_collision_layer);
	ClassDB::bind_method(D_METHOD("add_collision_target", "target"), &InstanceMap3D::add_collision_target);
	ClassDB::bind_method(D_METHOD("remove_collision_target", "target"), &InstanceMap3D::remove_collision_target);
	ClassDB::bind_method(D_METHOD("get_instance_from_body", "body"), &InstanceMap3D::get_instance_from_body);
	ClassDB::bind_method(D_METHOD("get_collider_count"), &InstanceMap3D::get_collider_count);

	ADD_GROUP("Collision", "collision_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "collision_distance", PROPERTY_HINT_RANGE, "0,200,1,or_greater,suffix:m"), "set_collision_distance", "get_collision_distance");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "collision_layer", PROPERTY_HINT_LAYERS_3D_PHYSICS), "set_collision_layer", "get_collision_layer");
#endif // PHYSICS_3D_DISABLED

	ADD_SIGNAL(MethodInfo("instance_removed", PropertyInfo(Variant::INT, "instance")));
	ADD_SIGNAL(MethodInfo("instance_restored", PropertyInfo(Variant::INT, "instance")));
}

InstanceMap3D::~InstanceMap3D() {
	clear();
}
