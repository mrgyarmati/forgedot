/**************************************************************************/
/*  instance_map_data.h                                                   */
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

#include "core/io/resource.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"

// Instances that were placed by hand, saved with the scene or in a file of their own.
//
// Saved games and other peers refer to instances by ID, so an ID must never change or be reused.
// Instances are therefore only ever added at the end of a batch, erasing one leaves a transform of
// zeros behind, and batches are never removed. There is one batch per type and area, so that
// areas can be stored or loaded separately without changing any ID.
class InstanceMapData : public Resource {
	GDCLASS(InstanceMapData, Resource);

public:
	// Batches chosen by code normally count up from 0, so these stay out of their way.
	static constexpr int64_t FIRST_BATCH = int64_t(1) << 31;
	static constexpr real_t AREA_SIZE = 256.0;

private:
	struct Batch {
		int64_t id = 0;
		int type = 0;
		Vector2i area;
		PackedFloat32Array transforms;
	};

	LocalVector<Batch> batches;
	HashMap<int64_t, uint32_t> batch_slots;
	HashMap<Vector3i, uint32_t> open_batches; // The batch that new instances go to, by type and area.
	int64_t next_batch = FIRST_BATCH;
	int64_t instance_count = 0;

	static int64_t _count_instances(const PackedFloat32Array &p_transforms);
	void _add_batch(const Batch &p_batch);
	const Batch *_find_batch(int64_t p_batch) const;
	const float *_find_instance(int64_t p_instance) const;
	void _instances_changed(const PackedInt64Array &p_instances);

	void _set_batches(const Array &p_batches);
	Array _get_batches() const;

protected:
	static void _bind_methods();

public:
	PackedInt64Array add_instances(int p_type, const PackedFloat32Array &p_transforms);
	Error set_instances(const PackedInt64Array &p_instances, const PackedFloat32Array &p_transforms);
	PackedFloat32Array get_instances(const PackedInt64Array &p_instances) const;
	Error erase_instances(const PackedInt64Array &p_instances);
	bool has_instance(int64_t p_instance) const;
	int64_t get_instance_count() const { return instance_count; }

	PackedInt64Array get_batches() const;
	int get_batch_type(int64_t p_batch) const;
	PackedFloat32Array get_batch_transforms(int64_t p_batch) const;

	virtual void reset_state() override;
};
