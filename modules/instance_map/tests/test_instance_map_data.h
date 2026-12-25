/**************************************************************************/
/*  test_instance_map_data.h                                              */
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

#include "../instance_map_3d.h"

#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/resources/3d/primitive_meshes.h"
#include "tests/signal_watcher.h"
#include "tests/test_macros.h"
#include "tests/test_utils.h"

namespace TestInstanceMapData {

static PackedFloat32Array make_row(const Vector3 &p_start, int p_count) {
	TypedArray<Transform3D> transforms;
	for (int i = 0; i < p_count; i++) {
		transforms.push_back(Transform3D(Basis(), p_start + Vector3(i * 2, 0, 0)));
	}
	return InstanceMap3D::pack_transforms(transforms);
}

static TypedArray<InstanceMapType> make_types(int p_count) {
	TypedArray<InstanceMapType> types;
	for (int i = 0; i < p_count; i++) {
		Ref<BoxMesh> mesh;
		mesh.instantiate();
		Ref<InstanceMapType> type;
		type.instantiate();
		type->set_mesh(mesh);
		types.push_back(type);
	}
	return types;
}

TEST_CASE("[InstanceMapData] IDs never change and are never reused") {
	Ref<InstanceMapData> data;
	data.instantiate();
	const PackedInt64Array first = data->add_instances(0, make_row(Vector3(0, 0, 10), 5));
	REQUIRE(first.size() == 5);
	CHECK(InstanceMap3D::get_instance_batch(first[0]) == InstanceMapData::FIRST_BATCH);
	CHECK(data->get_instance_count() == 5);

	const PackedInt64Array middle = { first[2], first[4] };
	const PackedFloat32Array before = data->get_instances(middle);
	CHECK(data->erase_instances(middle) == OK);
	CHECK(data->get_instance_count() == 3);
	CHECK_FALSE(data->has_instance(first[2]));
	CHECK(data->has_instance(first[3]));

	const PackedInt64Array second = data->add_instances(0, make_row(Vector3(0, 0, 20), 2));
	for (const int64_t id : second) {
		CHECK_MESSAGE(!first.has(id), "The ID of an erased instance shouldn't be used again, even if it was the last one.");
	}

	CHECK_MESSAGE(data->set_instances(middle, before) == OK, "Erasing can be undone.");
	CHECK(data->get_instances(middle) == before);
	CHECK(data->get_instance_count() == 7);
}

TEST_CASE("[InstanceMapData] Batches by type and area") {
	Ref<InstanceMapData> data;
	data.instantiate();
	PackedFloat32Array transforms = make_row(Vector3(10, 0, 10), 1);
	transforms.append_array(make_row(Vector3(-10, 0, 10), 1));
	transforms.append_array(make_row(Vector3(20, 0, 20), 1));
	const PackedInt64Array ids = data->add_instances(0, transforms);
	REQUIRE(ids.size() == 3);
	CHECK(InstanceMap3D::get_instance_batch(ids[0]) == InstanceMap3D::get_instance_batch(ids[2]));
	CHECK(InstanceMap3D::get_instance_batch(ids[0]) != InstanceMap3D::get_instance_batch(ids[1]));
	CHECK(data->get_instances(ids) == transforms);

	const PackedInt64Array other = data->add_instances(1, make_row(Vector3(10, 0, 10), 1));
	CHECK(data->get_batches().size() == 3);
	CHECK(data->get_batch_type(InstanceMap3D::get_instance_batch(other[0])) == 1);
	CHECK(data->get_batch_transforms(InstanceMap3D::get_instance_batch(ids[0])).size() == 2 * InstanceMap3D::STRIDE);
}

TEST_CASE("[InstanceMapData] Invalid changes are rejected without changing anything") {
	Ref<InstanceMapData> data;
	data.instantiate();
	const PackedInt64Array ids = data->add_instances(0, make_row(Vector3(), 2));
	const PackedFloat32Array before = data->get_instances(ids);
	PackedFloat32Array hole;
	hole.resize_initialized(InstanceMap3D::STRIDE);
	PackedFloat32Array not_a_number = make_row(Vector3(), 2);
	not_a_number.write[13] = NAN;

	ERR_PRINT_OFF;
	CHECK(data->add_instances(-1, make_row(Vector3(), 1)).is_empty());
	CHECK(data->add_instances(0, hole).is_empty());
	CHECK(data->add_instances(0, not_a_number).is_empty());
	CHECK(data->set_instances(ids, not_a_number) == ERR_INVALID_DATA);
	CHECK(data->set_instances(ids, make_row(Vector3(), 1)) == ERR_INVALID_PARAMETER);
	CHECK(data->erase_instances({ ids[0], ids[1] + 1 }) == ERR_DOES_NOT_EXIST);
	CHECK(data->erase_instances({ -1 }) == ERR_DOES_NOT_EXIST);
	ERR_PRINT_ON;
	CHECK(data->get_instances(ids) == before);
	CHECK(data->get_instance_count() == 2);
}

TEST_CASE("[InstanceMapData] Saving and loading") {
	for (const String extension : { "tres", "res" }) {
		Ref<InstanceMapData> data;
		data.instantiate();
		const PackedInt64Array ids = data->add_instances(0, make_row(Vector3(0.1, 0.2, 0.3), 4));
		const PackedInt64Array others = data->add_instances(3, make_row(Vector3(-1000, 0, 0), 2));
		data->erase_instances({ ids[1], ids[3], others[0], others[1] });

		const String path = TestUtils::get_temp_path("instance_map_data." + extension);
		REQUIRE(ResourceSaver::save(data, path) == OK);
		const Ref<InstanceMapData> loaded = ResourceLoader::load(path, "", ResourceFormatLoader::CACHE_MODE_IGNORE);
		REQUIRE(loaded.is_valid());
		CHECK(loaded->get_instance_count() == 2);
		CHECK(loaded->get_batches() == data->get_batches());
		CHECK(loaded->get_instances(ids) == data->get_instances(ids));
		CHECK_FALSE(loaded->has_instance(ids[3]));

		// Erased instances still use up their IDs after loading, even in a batch without any instances left.
		CHECK(loaded->add_instances(0, make_row(Vector3(), 1))[0] == ids[3] + 1);
		CHECK(loaded->add_instances(3, make_row(Vector3(-1000, 0, 0), 1))[0] == others[1] + 1);
		CHECK(loaded->add_instances(7, make_row(Vector3(), 1))[0] > others[1] + 1);
	}
}

TEST_CASE("[InstanceMapData] Damaged batches are skipped") {
	Ref<InstanceMapData> data;
	data.instantiate();
	const PackedInt64Array ids = data->add_instances(0, make_row(Vector3(), 2));
	data->add_instances(1, make_row(Vector3(), 2));
	Array saved = data->get("_batches");
	Dictionary duplicate = Dictionary(saved[0]).duplicate();
	Dictionary damaged = saved[1];
	damaged["transforms"] = PackedFloat32Array({ 1, 2, 3 });
	saved.push_back(duplicate);
	saved.push_back("not a batch");

	Ref<InstanceMapData> loaded;
	loaded.instantiate();
	ERR_PRINT_OFF;
	loaded->set("_batches", saved);
	ERR_PRINT_ON;
	CHECK(loaded->get_batches().size() == 1);
	CHECK(loaded->get_instances(ids) == data->get_instances(ids));
}

TEST_CASE("[SceneTree][InstanceMapData] A map follows its data") {
	Ref<InstanceMapData> data;
	data.instantiate();
	const PackedInt64Array ids = data->add_instances(0, make_row(Vector3(0, 0, 10), 5));
	const PackedInt64Array others = data->add_instances(1, make_row(Vector3(0, 0, 10), 3));

	InstanceMap3D *map = memnew(InstanceMap3D);
	SceneTree::get_singleton()->get_root()->add_child(map);

	SUBCASE("The order of the properties doesn't matter") {
		map->set_data(data);
		CHECK(map->get_instance_count() == 0);
		map->set_types(make_types(1));
		CHECK_MESSAGE(map->get_instance_count() == 5, "Instances of a missing type should wait for it.");
		map->set_types(make_types(2));
		CHECK(map->get_instance_count() == 8);
	}

	SUBCASE("Edits show up under the same IDs") {
		map->set_types(make_types(2));
		map->set_data(data);
		CHECK(map->find_instances(Vector3(0, 0, 10), 100, 0) == ids);

		data->erase_instances({ ids[1], ids[1] });
		CHECK(map->get_instance_count() == 7);
		CHECK_FALSE(map->has_instance(ids[1]));
		CHECK(map->find_nearest_instance(Vector3(2, 0, 10), 0.5, 0) == -1);
		CHECK(map->get_instance_transform(ids[2]).origin.is_equal_approx(Vector3(4, 0, 10)));

		// Into another cell of the grid.
		data->set_instances({ ids[1], ids[2] }, make_row(Vector3(500, 0, 500), 2));
		CHECK(map->get_instance_count() == 8);
		CHECK(map->find_nearest_instance(Vector3(500, 0, 500), 1) == ids[1]);
		CHECK(map->find_nearest_instance(Vector3(4, 0, 10), 0.5, 0) == -1);

		const PackedInt64Array added = data->add_instances(0, make_row(Vector3(-300, 0, 0), 2));
		CHECK(map->find_instances(Vector3(-300, 0, 0), 10) == added);

		map->set_data(Ref<InstanceMapData>());
		CHECK(map->get_instance_count() == 0);
		data->erase_instances(ids);
		CHECK(map->get_instance_count() == 0);
	}

	SUBCASE("Removed instances stay removed") {
		map->set_types(make_types(2));
		map->remove_instance(ids[3]);
		map->set_data(data);
		CHECK(map->is_instance_removed(ids[3]));
		CHECK_FALSE(map->find_instances(Vector3(0, 0, 10), 100, 0).has(ids[3]));
		data->set_instances({ ids[3] }, make_row(Vector3(50, 0, 50), 1));
		CHECK(map->find_nearest_instance(Vector3(50, 0, 50), 1) == -1);
		CHECK(map->restore_instance(ids[3]));
		CHECK(map->find_nearest_instance(Vector3(50, 0, 50), 1) == ids[3]);
	}

	SUBCASE("Batches added by code are independent") {
		map->set_types(make_types(2));
		map->add_batch(0, 0, make_row(Vector3(), 4));
		map->set_data(data);
		CHECK(map->get_instance_count() == 12);
		map->remove_batch(InstanceMap3D::get_instance_batch(ids[0]));
		CHECK(map->get_instance_count() == 7);
		data->add_instances(0, make_row(Vector3(0, 0, 10), 1));
		CHECK_MESSAGE(map->get_instance_count() == 7, "A batch that was removed by code should stay away.");
		map->set_data(Ref<InstanceMapData>());
		CHECK(map->get_instance_count() == 4);
		CHECK_MESSAGE(others.size() == 3, "The data itself is untouched.");
		CHECK(data->get_instance_count() == 9);
	}

	SUBCASE("Reloaded data replaces everything") {
		map->set_types(make_types(2));
		map->set_data(data);
		Ref<InstanceMapData> newer;
		newer.instantiate();
		newer->add_instances(1, make_row(Vector3(), 1));
		data->set("_batches", newer->get("_batches"));
		CHECK(map->get_instance_count() == 1);
		CHECK(map->find_nearest_instance(Vector3(), 1, 1) >= 0);
	}

	memdelete(map);
}

} // namespace TestInstanceMapData
