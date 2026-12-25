/**************************************************************************/
/*  instance_map_data.cpp                                                 */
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

#include "instance_map_data.h"

#include "instance_map_3d.h"

#include "core/object/class_db.h"

static constexpr int STRIDE = InstanceMap3D::STRIDE;

int64_t InstanceMapData::_count_instances(const PackedFloat32Array &p_transforms) {
	int64_t count = 0;
	for (int64_t i = 0; i < p_transforms.size(); i += STRIDE) {
		if (!InstanceMap3D::is_hole(p_transforms.ptr() + i)) {
			count++;
		}
	}
	return count;
}

void InstanceMapData::_add_batch(const Batch &p_batch) {
	const uint32_t slot = batches.size();
	batches.push_back(p_batch);
	batch_slots[p_batch.id] = slot;
	open_batches[Vector3i(p_batch.type, p_batch.area.x, p_batch.area.y)] = slot;
	next_batch = MAX(next_batch, p_batch.id + 1);
}

const InstanceMapData::Batch *InstanceMapData::_find_batch(int64_t p_batch) const {
	const uint32_t *slot = batch_slots.getptr(p_batch);
	return slot ? &batches[*slot] : nullptr;
}

// Also finds erased instances, whose transform is all zeros.
const float *InstanceMapData::_find_instance(int64_t p_instance) const {
	if (p_instance < 0) {
		return nullptr;
	}
	const Batch *batch = _find_batch(InstanceMap3D::get_instance_batch(p_instance));
	const int64_t offset = int64_t(InstanceMap3D::get_instance_index(p_instance)) * STRIDE;
	return batch && offset < batch->transforms.size() ? batch->transforms.ptr() + offset : nullptr;
}

void InstanceMapData::_instances_changed(const PackedInt64Array &p_instances) {
#ifdef TOOLS_ENABLED
	set_edited(true); // Makes the editor save the file along with the scene.
#endif // TOOLS_ENABLED
	emit_signal(SNAME("instances_changed"), p_instances);
	emit_changed();
}

PackedInt64Array InstanceMapData::add_instances(int p_type, const PackedFloat32Array &p_transforms) {
	PackedInt64Array ids;
	ERR_FAIL_COND_V(p_type < 0, ids);
	if (InstanceMap3D::check_transforms(p_transforms) != OK) {
		return ids;
	}
	const int64_t count = p_transforms.size() / STRIDE;
	ERR_FAIL_COND_V_MSG(_count_instances(p_transforms) != count, ids, "Can't add an instance with a scale of zero.");
	ERR_FAIL_COND_V_MSG(next_batch + count > InstanceMap3D::MAX_BATCHES, ids, "All instance IDs are used.");
	if (count == 0) {
		return ids;
	}

	ids.resize(count);
	int64_t *write = ids.ptrw();
	for (int64_t i = 0; i < count; i++) {
		const float *transform = p_transforms.ptr() + i * STRIDE;
		const Vector2i area(Math::floor(transform[3] / AREA_SIZE), Math::floor(transform[11] / AREA_SIZE));
		const Vector3i key(p_type, area.x, area.y);
		const uint32_t *slot = open_batches.getptr(key);
		if (!slot || batches[*slot].transforms.size() / STRIDE >= InstanceMap3D::MAX_BATCH_SIZE) {
			Batch batch;
			batch.id = next_batch;
			batch.type = p_type;
			batch.area = area;
			_add_batch(batch);
			slot = open_batches.getptr(key);
		}
		Batch &batch = batches[*slot];
		const int64_t offset = batch.transforms.size();
		batch.transforms.resize(offset + STRIDE);
		memcpy(batch.transforms.ptrw() + offset, transform, STRIDE * sizeof(float));
		write[i] = InstanceMap3D::make_instance_id(batch.id, offset / STRIDE);
	}
	instance_count += count;
	_instances_changed(ids);
	return ids;
}

Error InstanceMapData::set_instances(const PackedInt64Array &p_instances, const PackedFloat32Array &p_transforms) {
	ERR_FAIL_COND_V_MSG(p_transforms.size() != p_instances.size() * STRIDE, ERR_INVALID_PARAMETER, "The transforms must have 12 floats per instance.");
	const Error error = InstanceMap3D::check_transforms(p_transforms);
	if (error != OK) {
		return error;
	}
	for (const int64_t id : p_instances) {
		ERR_FAIL_NULL_V_MSG(_find_instance(id), ERR_DOES_NOT_EXIST, vformat("Instance %d was never added.", id));
	}
	if (p_instances.is_empty()) {
		return OK;
	}
	for (int64_t i = 0; i < p_instances.size(); i++) {
		Batch &batch = batches[batch_slots[InstanceMap3D::get_instance_batch(p_instances[i])]];
		float *old = batch.transforms.ptrw() + int64_t(InstanceMap3D::get_instance_index(p_instances[i])) * STRIDE;
		const float *transform = p_transforms.ptr() + i * STRIDE;
		instance_count += int(InstanceMap3D::is_hole(old)) - int(InstanceMap3D::is_hole(transform));
		memcpy(old, transform, STRIDE * sizeof(float));
	}
	_instances_changed(p_instances);
	return OK;
}

PackedFloat32Array InstanceMapData::get_instances(const PackedInt64Array &p_instances) const {
	PackedFloat32Array transforms;
	for (const int64_t id : p_instances) {
		ERR_FAIL_NULL_V_MSG(_find_instance(id), transforms, vformat("Instance %d was never added.", id));
	}
	transforms.resize(p_instances.size() * STRIDE);
	float *write = transforms.ptrw();
	for (const int64_t id : p_instances) {
		memcpy(write, _find_instance(id), STRIDE * sizeof(float));
		write += STRIDE;
	}
	return transforms;
}

Error InstanceMapData::erase_instances(const PackedInt64Array &p_instances) {
	PackedFloat32Array zeros;
	zeros.resize_initialized(p_instances.size() * STRIDE);
	return set_instances(p_instances, zeros);
}

bool InstanceMapData::has_instance(int64_t p_instance) const {
	const float *transform = _find_instance(p_instance);
	return transform && !InstanceMap3D::is_hole(transform);
}

PackedInt64Array InstanceMapData::get_batches() const {
	PackedInt64Array ids;
	for (const Batch &batch : batches) {
		ids.push_back(batch.id);
	}
	return ids;
}

int InstanceMapData::get_batch_type(int64_t p_batch) const {
	const Batch *batch = _find_batch(p_batch);
	ERR_FAIL_NULL_V_MSG(batch, -1, vformat("Batch %d doesn't exist.", p_batch));
	return batch->type;
}

PackedFloat32Array InstanceMapData::get_batch_transforms(int64_t p_batch) const {
	const Batch *batch = _find_batch(p_batch);
	ERR_FAIL_NULL_V_MSG(batch, PackedFloat32Array(), vformat("Batch %d doesn't exist.", p_batch));
	return batch->transforms;
}

void InstanceMapData::reset_state() {
	batches.clear();
	batch_slots.clear();
	open_batches.clear();
	next_batch = FIRST_BATCH;
	instance_count = 0;
}

// Saving and loading.

void InstanceMapData::_set_batches(const Array &p_batches) {
	reset_state();
	for (const Variant &value : p_batches) {
		const Dictionary saved = value;
		Batch batch;
		batch.id = saved.get("id", -1);
		batch.type = saved.get("type", -1);
		batch.area = saved.get("area", Vector2i());
		batch.transforms = saved.get("transforms", PackedFloat32Array());
		// Keep loading after a damaged batch. The other IDs don't depend on it.
		ERR_CONTINUE_MSG(batch.id < FIRST_BATCH || batch.id >= InstanceMap3D::MAX_BATCHES || batch_slots.has(batch.id), vformat("Skipped a batch with the invalid number %d.", batch.id));
		ERR_CONTINUE_MSG(batch.type < 0 || batch.transforms.size() / STRIDE > InstanceMap3D::MAX_BATCH_SIZE || InstanceMap3D::check_transforms(batch.transforms) != OK, vformat("Skipped batch %d because its data is invalid.", batch.id));
		_add_batch(batch);
		instance_count += _count_instances(batch.transforms);
	}
	emit_signal(SNAME("instances_changed"), PackedInt64Array());
	emit_changed();
}

Array InstanceMapData::_get_batches() const {
	Array saved;
	for (const Batch &batch : batches) {
		Dictionary value;
		value["id"] = batch.id;
		value["type"] = batch.type;
		value["area"] = batch.area;
		value["transforms"] = batch.transforms;
		saved.push_back(value);
	}
	return saved;
}

void InstanceMapData::_bind_methods() {
	ClassDB::bind_method(D_METHOD("add_instances", "type", "transforms"), &InstanceMapData::add_instances);
	ClassDB::bind_method(D_METHOD("set_instances", "instances", "transforms"), &InstanceMapData::set_instances);
	ClassDB::bind_method(D_METHOD("get_instances", "instances"), &InstanceMapData::get_instances);
	ClassDB::bind_method(D_METHOD("erase_instances", "instances"), &InstanceMapData::erase_instances);
	ClassDB::bind_method(D_METHOD("has_instance", "instance"), &InstanceMapData::has_instance);
	ClassDB::bind_method(D_METHOD("get_instance_count"), &InstanceMapData::get_instance_count);

	ClassDB::bind_method(D_METHOD("get_batches"), &InstanceMapData::get_batches);
	ClassDB::bind_method(D_METHOD("get_batch_type", "batch"), &InstanceMapData::get_batch_type);
	ClassDB::bind_method(D_METHOD("get_batch_transforms", "batch"), &InstanceMapData::get_batch_transforms);

	ClassDB::bind_method(D_METHOD("_set_batches", "batches"), &InstanceMapData::_set_batches);
	ClassDB::bind_method(D_METHOD("_get_batches"), &InstanceMapData::_get_batches);
	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "_batches", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_NO_EDITOR | PROPERTY_USAGE_INTERNAL), "_set_batches", "_get_batches");

	ADD_SIGNAL(MethodInfo("instances_changed", PropertyInfo(Variant::PACKED_INT64_ARRAY, "instances")));
}
