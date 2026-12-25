/**************************************************************************/
/*  test_instance_map_3d.h                                                */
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

#include "core/io/marshalls.h"
#include "scene/3d/camera_3d.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/resources/3d/primitive_meshes.h"
#include "tests/signal_watcher.h"
#include "tests/test_macros.h"

#ifndef PHYSICS_3D_DISABLED
#include "scene/3d/physics/physics_body_3d.h"
#include "scene/resources/3d/box_shape_3d.h"
#include "scene/resources/3d/world_3d.h"
#include "servers/physics_3d/physics_server_3d.h"
#endif // PHYSICS_3D_DISABLED

namespace TestInstanceMap3D {

// A square of p_side x p_side instances, p_spacing meters apart, with its first corner at p_corner.
static PackedFloat32Array make_square(const Vector3 &p_corner, int p_side, real_t p_spacing) {
	TypedArray<Transform3D> transforms;
	for (int z = 0; z < p_side; z++) {
		for (int x = 0; x < p_side; x++) {
			transforms.push_back(Transform3D(Basis(), p_corner + Vector3(x, 0, z) * p_spacing));
		}
	}
	return InstanceMap3D::pack_transforms(transforms);
}

static Ref<InstanceMapType> make_type() {
	Ref<BoxMesh> mesh;
	mesh.instantiate();
	Ref<InstanceMapType> type;
	type.instantiate();
	type->set_mesh(mesh);
	return type;
}

static InstanceMap3D *make_map(const Ref<InstanceMapType> &p_type) {
	InstanceMap3D *map = memnew(InstanceMap3D);
	TypedArray<InstanceMapType> types;
	types.push_back(p_type);
	map->set_types(types);
	SceneTree::get_singleton()->get_root()->add_child(map);
	return map;
}

TEST_CASE("[SceneTree][InstanceMap3D] Instance IDs") {
	const int64_t largest = InstanceMap3D::make_instance_id(InstanceMap3D::MAX_BATCHES - 1, InstanceMap3D::MAX_BATCH_SIZE - 1);
	CHECK(InstanceMap3D::get_instance_batch(largest) == InstanceMap3D::MAX_BATCHES - 1);
	CHECK(InstanceMap3D::get_instance_index(largest) == InstanceMap3D::MAX_BATCH_SIZE - 1);
	CHECK_MESSAGE((int64_t)(double)largest == largest, "IDs should survive being stored as a double.");

	ERR_PRINT_OFF;
	CHECK(InstanceMap3D::make_instance_id(-1, 0) == -1);
	CHECK(InstanceMap3D::make_instance_id(InstanceMap3D::MAX_BATCHES, 0) == -1);
	CHECK(InstanceMap3D::make_instance_id(0, InstanceMap3D::MAX_BATCH_SIZE) == -1);
	ERR_PRINT_ON;
}

TEST_CASE("[SceneTree][InstanceMap3D] Adding and removing batches") {
	InstanceMap3D *map = make_map(make_type());

	CHECK(map->add_batch(7, 0, make_square(Vector3(-100, 5, -100), 20, 10)) == OK);
	CHECK(map->add_batch(8, 0, make_square(Vector3(-100, 5, -100), 10, 10)) == OK);
	CHECK(map->get_instance_count() == 500);

	const int64_t id = InstanceMap3D::make_instance_id(7, 21);
	CHECK(map->has_instance(id));
	CHECK(map->get_instance_type(id) == 0);
	CHECK(map->get_instance_transform(id).origin.is_equal_approx(Vector3(-90, 5, -90)));
	CHECK_FALSE(map->has_instance(InstanceMap3D::make_instance_id(7, 400)));
	CHECK_FALSE(map->has_instance(InstanceMap3D::make_instance_id(9, 0)));

	SUBCASE("Invalid batches are rejected without changing anything") {
		PackedFloat32Array not_a_number = make_square(Vector3(), 1, 1);
		not_a_number.write[3] = NAN;
		PackedFloat32Array incomplete = make_square(Vector3(), 1, 1);
		incomplete.resize(11);
		PackedFloat32Array flat = make_square(Vector3(), 1, 1);
		flat.write[5] = 0.0;
		ERR_PRINT_OFF;
		CHECK(map->add_batch(7, 0, make_square(Vector3(), 1, 1)) == ERR_ALREADY_EXISTS);
		CHECK(map->add_batch(9, 1, make_square(Vector3(), 1, 1)) == ERR_INVALID_PARAMETER);
		CHECK(map->add_batch(-1, 0, make_square(Vector3(), 1, 1)) == ERR_INVALID_PARAMETER);
		CHECK(map->add_batch(9, 0, not_a_number) == ERR_INVALID_DATA);
		CHECK(map->add_batch(9, 0, incomplete) == ERR_INVALID_DATA);
		CHECK(map->add_batch(9, 0, flat) == ERR_INVALID_DATA);
		ERR_PRINT_ON;
		CHECK(map->get_instance_count() == 500);
		CHECK_FALSE(map->has_batch(9));
	}

	SUBCASE("Removing a batch leaves the others") {
		map->remove_batch(7);
		CHECK_FALSE(map->has_batch(7));
		CHECK_FALSE(map->has_instance(id));
		CHECK(map->get_instance_count() == 100);
		CHECK(map->find_instances(Vector3(0, 5, 0), 1000).size() == 100);
	}

	SUBCASE("Zero transforms keep the IDs of later instances") {
		PackedFloat32Array transforms = make_square(Vector3(500, 0, 500), 2, 10);
		for (int i = 0; i < 12; i++) {
			transforms.write[12 + i] = 0.0;
		}
		CHECK(map->add_batch(9, 0, transforms) == OK);
		CHECK(map->get_instance_count() == 503);
		CHECK_FALSE(map->has_instance(InstanceMap3D::make_instance_id(9, 1)));
		CHECK_FALSE(map->remove_instance(InstanceMap3D::make_instance_id(9, 1)));
		CHECK(map->get_instance_transform(InstanceMap3D::make_instance_id(9, 2)).origin.is_equal_approx(Vector3(500, 0, 510)));
	}

	memdelete(map);
}

TEST_CASE("[SceneTree][InstanceMap3D] Finding instances") {
	InstanceMap3D *map = make_map(make_type());
	map->set_position(Vector3(1000, 0, 0));
	map->add_batch(0, 0, make_square(Vector3(-100, 0, -100), 21, 10));

	const int64_t center = InstanceMap3D::make_instance_id(0, 220);
	CHECK(map->find_nearest_instance(Vector3(1001, 0, 2), 5) == center);
	CHECK(map->find_nearest_instance(Vector3(1005, 0, 5), 5) == -1);
	CHECK_MESSAGE(map->find_nearest_instance(Vector3(1005, 0, 5), 8) == center, "Ties should go to the lowest ID.");
	CHECK_MESSAGE(map->find_nearest_instance(Vector3(1000, 50, 0), 10) == -1, "Height should count.");
	CHECK(map->find_nearest_instance(Vector3(1000, 0, 0), 5, 1) == -1);
	CHECK(map->find_instances(Vector3(1000, 0, 0), 10).size() == 5);

	map->remove_instance(center);
	CHECK(map->find_nearest_instance(Vector3(1001, 0, 2), 5) == -1);
	CHECK(map->find_instances(Vector3(1000, 0, 0), 10).size() == 4);

	memdelete(map);
}

TEST_CASE("[SceneTree][InstanceMap3D] Removing and restoring instances") {
	InstanceMap3D *map = make_map(make_type());
	map->add_batch(0, 0, make_square(Vector3(), 10, 5));
	const int64_t id = InstanceMap3D::make_instance_id(0, 42);

	SIGNAL_WATCH(map, "instance_removed");
	SIGNAL_WATCH(map, "instance_restored");
	const Array expected = { { id } };

	CHECK(map->remove_instance(id));
	SIGNAL_CHECK("instance_removed", expected);
	CHECK_FALSE_MESSAGE(map->remove_instance(id), "An instance can only be removed once.");
	SIGNAL_CHECK_FALSE("instance_removed");
	CHECK(map->is_instance_removed(id));
	CHECK_MESSAGE(map->has_instance(id), "A removed instance should still have a type and a transform.");
	CHECK(map->find_instances(Vector3(), 1000).size() == 99);

	CHECK(map->restore_instance(id));
	SIGNAL_CHECK("instance_restored", expected);
	CHECK_FALSE(map->restore_instance(id));
	SIGNAL_CHECK_FALSE("instance_restored");
	CHECK(map->find_instances(Vector3(), 1000).size() == 100);

	SIGNAL_UNWATCH(map, "instance_removed");
	SIGNAL_UNWATCH(map, "instance_restored");
	memdelete(map);
}

TEST_CASE("[SceneTree][InstanceMap3D] Saving and restoring the state") {
	InstanceMap3D *map = make_map(make_type());
	const PackedFloat32Array transforms = make_square(Vector3(), 10, 5);
	map->add_batch(3, 0, transforms);
	const int64_t first = InstanceMap3D::make_instance_id(3, 5);
	const int64_t second = InstanceMap3D::make_instance_id(3, 6);
	const int64_t not_loaded = InstanceMap3D::make_instance_id(4, 1);
	map->remove_instance(second);
	map->remove_instance(first);
	CHECK_MESSAGE(map->remove_instance(not_loaded), "Peers can report instances that aren't loaded here.");
	const PackedByteArray state = map->get_state();

	SUBCASE("A new map continues from the state") {
		InstanceMap3D *loaded = make_map(make_type());
		CHECK(loaded->set_state(state) == OK);
		// The state applies to batches that are added later too.
		loaded->add_batch(3, 0, transforms);
		loaded->add_batch(4, 0, transforms);
		CHECK(loaded->get_removed_count() == 3);
		CHECK(loaded->find_instances(Vector3(), 1000).size() == 197);
		CHECK(loaded->get_state() == state);
		CHECK(loaded->is_instance_removed(first));
		CHECK(loaded->is_instance_removed(second));
		CHECK(loaded->is_instance_removed(not_loaded));
		memdelete(loaded);
	}

	SUBCASE("The state replaces the current one") {
		const int64_t other = InstanceMap3D::make_instance_id(3, 7);
		map->remove_instance(other);
		CHECK(map->set_state(state) == OK);
		CHECK_FALSE(map->is_instance_removed(other));
		CHECK(map->get_state() == state);
	}

	SUBCASE("The state outlives its batch") {
		map->remove_batch(3);
		map->add_batch(3, 0, transforms);
		CHECK(map->is_instance_removed(first));
		CHECK(map->find_instances(Vector3(), 1000).size() == 98);
	}

	SUBCASE("Damaged data is rejected without changing anything") {
		PackedByteArray truncated = state;
		truncated.resize(state.size() - 1);
		PackedByteArray wrong_magic = state;
		wrong_magic.write[0] = 'X';
		PackedByteArray huge_count = state;
		encode_uint32(0xffffffff, huge_count.ptrw() + 8);
		PackedByteArray duplicate = state;
		memcpy(duplicate.ptrw() + 20, duplicate.ptr() + 12, 8);
		ERR_PRINT_OFF;
		CHECK(map->set_state(PackedByteArray()) != OK);
		CHECK(map->set_state(truncated) != OK);
		CHECK(map->set_state(wrong_magic) != OK);
		CHECK(map->set_state(huge_count) != OK);
		CHECK(map->set_state(duplicate) != OK);
		ERR_PRINT_ON;
		CHECK(map->get_state() == state);
	}

	memdelete(map);
}

TEST_CASE("[SceneTree][InstanceMap3D] Drawing follows the camera") {
	Ref<InstanceMapType> type = make_type();
	InstanceMap3D *map = make_map(type);
	Camera3D *camera = memnew(Camera3D);
	SceneTree::get_singleton()->get_root()->add_child(camera);
	camera->make_current();
	camera->set_position(Vector3(32, 0, 32));

	// One instance in the middle of each 64 m cell, over 1024 x 1024 m.
	map->add_batch(0, 0, make_square(Vector3(32, 0, 32), 16, 64));
	SceneTree::get_singleton()->process(0.1);
	const int near_count = map->get_drawn_multimesh_count();
	CHECK_MESSAGE(near_count > 16, "Cells near the camera should be drawn on their own.");
	CHECK_MESSAGE(near_count < 256, "Cells far from the camera should be drawn together.");

	camera->set_position(Vector3(-4000, 0, 0));
	SceneTree::get_singleton()->process(0.1);
	CHECK(map->get_drawn_multimesh_count() == 1);

	// Stumps need a second MultiMesh.
	Ref<BoxMesh> stump;
	stump.instantiate();
	type->set_removed_mesh(stump);
	camera->set_position(Vector3(32, 0, 32));
	SceneTree::get_singleton()->process(0.1);
	CHECK(map->get_drawn_multimesh_count() == near_count);
	const int64_t first = InstanceMap3D::make_instance_id(0, 0);
	map->add_batch(1, 0, make_square(Vector3(40, 0, 40), 1, 1));
	map->remove_instance(first);
	SceneTree::get_singleton()->process(0.1);
	CHECK(map->get_drawn_multimesh_count() == near_count + 1);
	map->restore_instance(first);
	SceneTree::get_singleton()->process(0.1);
	CHECK(map->get_drawn_multimesh_count() == near_count);

	type->set_visible_distance(20);
	SceneTree::get_singleton()->process(0.1);
	CHECK(map->get_drawn_multimesh_count() == 1);

	map->hide();
	CHECK(map->get_drawn_multimesh_count() == 0);
	map->show();
	SceneTree::get_singleton()->process(0.1);
	CHECK(map->get_drawn_multimesh_count() == 1);

	map->clear();
	CHECK(map->get_drawn_multimesh_count() == 0);
	CHECK(map->get_instance_count() == 0);

	memdelete(camera);
	memdelete(map);
}

#ifndef PHYSICS_3D_DISABLED
TEST_CASE("[SceneTree][InstanceMap3D] Colliders exist only near targets") {
	Ref<BoxShape3D> box;
	box.instantiate();
	box->set_size(Vector3(1, 4, 1));
	Ref<InstanceMapType> type = make_type();
	type->set_shape(box);
	type->set_shape_transform(Transform3D(Basis(), Vector3(0, 2, 0)));

	InstanceMap3D *map = make_map(type);
	map->set_collision_distance(16);
	map->add_batch(0, 0, make_square(Vector3(-500, 0, -500), 101, 10));
	SceneTree::get_singleton()->physics_process(0.1);
	CHECK_MESSAGE(map->get_collider_count() == 0, "Without targets, there should be no colliders.");

	Node3D *first = memnew(Node3D);
	Node3D *second = memnew(Node3D);
	SceneTree::get_singleton()->get_root()->add_child(first);
	SceneTree::get_singleton()->get_root()->add_child(second);
	second->set_position(Vector3(300, 0, 300));
	map->add_collision_target(first);
	SceneTree::get_singleton()->physics_process(0.1);
	const int count = map->get_collider_count();
	CHECK(count > 5);
	CHECK(count < 20);
	map->add_collision_target(second);
	map->add_collision_target(second);
	SceneTree::get_singleton()->physics_process(0.1);
	CHECK(map->get_collider_count() == count * 2);

	// Physics queries lead back to the instance.
	const int64_t id = InstanceMap3D::make_instance_id(0, 50 * 101 + 50);
	PhysicsDirectSpaceState3D *space = PhysicsServer3D::get_singleton()->space_get_direct_state(map->get_world_3d()->get_space());
	PS3DT::RayParameters ray;
	ray.from = Vector3(0, 10, 0);
	ray.to = Vector3(0, -10, 0);
	PS3DT::RayResult hit;
	REQUIRE(space->intersect_ray(ray, hit));
	CHECK(hit.position.is_equal_approx(Vector3(0, 4, 0)));
	CHECK(hit.collider_id == map->get_instance_id());
	CHECK(map->get_instance_from_body(hit.rid) == id);

	CHECK(map->remove_instance(id));
	CHECK_FALSE_MESSAGE(space->intersect_ray(ray, hit), "The collider should go away at once.");
	CHECK(map->get_instance_from_body(hit.rid) == -1);
	map->restore_instance(id);
	SceneTree::get_singleton()->physics_process(0.1);
	CHECK(space->intersect_ray(ray, hit));

	second->set_position(Vector3(1000, 0, 1000));
	SceneTree::get_singleton()->physics_process(0.1);
	CHECK(map->get_collider_count() == count);
	memdelete(first);
	SceneTree::get_singleton()->physics_process(0.1);
	CHECK(map->get_collider_count() == 0);

	memdelete(second);
	memdelete(map);
}
#endif // PHYSICS_3D_DISABLED

} // namespace TestInstanceMap3D
