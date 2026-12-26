/**************************************************************************/
/*  test_world_streamer_3d.h                                              */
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

#include "../world_streamer_3d.h"

#include "core/io/dir_access.h"
#include "core/io/resource_saver.h"
#include "core/os/os.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/resources/packed_scene.h"
#include "tests/signal_watcher.h"
#include "tests/test_macros.h"
#include "tests/test_utils.h"

#ifdef TOOLS_ENABLED
#include "../editor/world_streamer_editor_plugin.h"
#endif // TOOLS_ENABLED

namespace TestWorldStreamer3D {

static Node3D *add_node(Node *p_parent, Node *p_owner, const String &p_name, const Vector3 &p_position = Vector3()) {
	Node3D *node = memnew(Node3D);
	node->set_name(p_name);
	node->set_position(p_position);
	p_parent->add_child(node);
	node->set_owner(p_owner);
	return node;
}

// Writes cells with this structure, and returns their directory:
//   Root
//     Group
//       A
//       B (unique name)
//     C
static String make_cells(const String &p_name, const Vector<Vector2i> &p_cells) {
	const String directory = TestUtils::get_temp_path(p_name);
	DirAccess::make_dir_recursive_absolute(directory);
	for (const Vector2i &cell : p_cells) {
		Node3D *root = memnew(Node3D);
		Node3D *group = add_node(root, root, "Group");
		add_node(group, root, "A", Vector3(1, 2, 3));
		add_node(group, root, "B")->set_unique_name_in_owner(true);
		add_node(root, root, "C");
		Ref<PackedScene> scene;
		scene.instantiate();
		REQUIRE(scene->pack(root) == OK);
		REQUIRE(ResourceSaver::save(scene, directory.path_join(WorldStreamer3D::get_cell_name(cell) + ".tscn")) == OK);
		memdelete(root);
	}
	return directory;
}

static WorldStreamer3D *make_streamer(const String &p_directory) {
	WorldStreamer3D *streamer = memnew(WorldStreamer3D);
	streamer->set_cells_directory(p_directory);
	streamer->set_cell_size(100);
	streamer->set_load_distance(50);
	streamer->set_unload_margin(20);
	SceneTree::get_singleton()->get_root()->add_child(streamer);
	return streamer;
}

static Node3D *make_target(WorldStreamer3D *p_streamer, const Vector3 &p_position) {
	Node3D *target = memnew(Node3D);
	SceneTree::get_singleton()->get_root()->add_child(target);
	target->set_position(p_position);
	p_streamer->add_target(target);
	return target;
}

// Processes frames until nothing has changed for a while.
static void settle(WorldStreamer3D *p_streamer) {
	int quiet = 0;
	int previous = -1;
	for (int i = 0; i < 5000 && quiet < 30; i++) {
		SceneTree::get_singleton()->process(0.01);
		OS::get_singleton()->delay_usec(500);
		const int state = p_streamer->get_child_count() * 1000 + p_streamer->get_loaded_cells().size();
		quiet = state == previous ? quiet + 1 : 0;
		previous = state;
	}
}

// Records signals in order, along with what the root looked like at that moment.
class Recorder : public Object {
	GDSOFTCLASS(Recorder, Object);

public:
	WorldStreamer3D *streamer = nullptr;
	PackedStringArray log;

	void prepared(const Vector2i &p_cell, Node3D *p_root) {
		log.push_back(vformat("prepared %s inside=%s nodes=%d", p_cell, p_root->is_inside_tree(), p_root->find_children("*").size()));
		const Variant state = streamer->get_cell_state(p_cell);
		if (state.get_type() == Variant::STRING) {
			p_root->find_child("A")->set_name(state);
		}
	}
	void loaded(const Vector2i &p_cell, Node3D *p_root) {
		log.push_back(vformat("loaded %s inside=%s nodes=%d", p_cell, p_root->is_inside_tree(), p_root->find_children("*").size()));
	}
	void saving(const Vector2i &p_cell, Node3D *p_root) {
		log.push_back(vformat("saving %s", p_cell));
		streamer->set_cell_state(p_cell, "Saved");
	}
	void unloading(const Vector2i &p_cell, Node3D *p_root) {
		log.push_back(vformat("unloading %s nodes=%d", p_cell, p_root->find_children("*").size()));
	}

	Recorder(WorldStreamer3D *p_streamer) {
		streamer = p_streamer;
		streamer->connect("cell_prepared", callable_mp(this, &Recorder::prepared));
		streamer->connect("cell_loaded", callable_mp(this, &Recorder::loaded));
		streamer->connect("cell_saving", callable_mp(this, &Recorder::saving));
		streamer->connect("cell_unloading", callable_mp(this, &Recorder::unloading));
	}
};

TEST_CASE("[SceneTree][WorldStreamer3D] Cell names and positions") {
	Vector2i cell;
	CHECK(WorldStreamer3D::get_cell_name(Vector2i(3, -12)) == "cell_3_-12");
	CHECK(WorldStreamer3D::parse_cell_name("cell_3_-12", cell));
	CHECK(cell == Vector2i(3, -12));
	for (const String name : { "", "cell_", "cell_1", "cell_1_2_3", "cell_a_2", "cell_01_2", "cell_+1_2", "1_2", "Cell_1_2" }) {
		CHECK_FALSE_MESSAGE(WorldStreamer3D::parse_cell_name(name, cell), name);
	}

	WorldStreamer3D *streamer = make_streamer("");
	CHECK(streamer->get_cell_at(Vector3(0, 0, 0)) == Vector2i(0, 0));
	CHECK(streamer->get_cell_at(Vector3(99, 5000, -1)) == Vector2i(0, -1));
	CHECK(streamer->get_cell_position(Vector2i(0, -1)).is_equal_approx(Vector3(50, 0, -50)));
	streamer->set_position(Vector3(1000, 10, 0));
	CHECK(streamer->get_cell_at(Vector3(999, 0, 0)) == Vector2i(-1, 0));
	CHECK(streamer->get_cell_position(Vector2i(0, 0)).is_equal_approx(Vector3(1050, 10, 50)));
	memdelete(streamer);
}

TEST_CASE("[SceneTree][WorldStreamer3D] Cells follow their targets") {
	WorldStreamer3D *streamer = make_streamer(make_cells("world_streamer_follow", { Vector2i(0, 0), Vector2i(1, 0), Vector2i(10, 0) }));
	settle(streamer);
	CHECK_MESSAGE(streamer->get_loaded_cells().is_empty(), "Without targets, nothing should be loaded.");

	// 30 m from the cell in the north, 20 m from the one in the west.
	Node3D *target = make_target(streamer, Vector3(20, 0, 30));
	settle(streamer);
	CHECK(streamer->get_loaded_cells().size() == 4);
	CHECK(streamer->is_area_loaded(Vector3(20, 0, 30), 50));
	CHECK_FALSE(streamer->is_area_loaded(Vector3(20, 0, 30), 90));

	const Node3D *root = streamer->get_cell_root(Vector2i(0, 0));
	REQUIRE(root);
	CHECK(root->get_parent() == streamer);
	CHECK(root->get_name() == StringName("cell_0_0"));
	CHECK(root->get_global_position().is_equal_approx(Vector3(50, 0, 50)));
	CHECK(root->get_child(0)->get_name() == StringName("Group"));
	CHECK(root->get_child(1)->get_name() == StringName("C"));
	CHECK(root->get_child(0)->get_child(0)->get_name() == StringName("A"));
	CHECK(root->get_child(0)->get_child(0)->get_owner() == root);
	CHECK(root->has_node(NodePath("%B")));

	const Node3D *empty = streamer->get_cell_root(Vector2i(-1, 0));
	REQUIRE_MESSAGE(empty, "Cells without a file should have an empty node.");
	CHECK(empty->get_child_count() == 0);

	SUBCASE("Loaded cells stay until the margin is passed") {
		target->set_position(Vector3(60, 0, 50)); // 60 m from the western cell, 40 m from the eastern one.
		settle(streamer);
		CHECK(streamer->is_cell_loaded(Vector2i(-1, 0)));
		CHECK(streamer->is_cell_loaded(Vector2i(1, 0)));
		target->set_position(Vector3(80, 0, 50));
		settle(streamer);
		CHECK_FALSE(streamer->is_cell_loaded(Vector2i(-1, 0)));
		CHECK(streamer->get_cell_root(Vector2i(-1, 0)) == nullptr);
		CHECK(streamer->is_cell_loaded(Vector2i(0, 0)));
	}

	SUBCASE("Every target has its own area") {
		Node3D *second = make_target(streamer, Vector3(1050, 0, 50));
		settle(streamer);
		CHECK(streamer->is_cell_loaded(Vector2i(0, 0)));
		CHECK(streamer->is_cell_loaded(Vector2i(10, 0)));
		CHECK_FALSE(streamer->is_cell_loaded(Vector2i(5, 0)));
		memdelete(second);
		settle(streamer);
		CHECK_FALSE(streamer->is_cell_loaded(Vector2i(10, 0)));
		streamer->remove_target(target);
		settle(streamer);
		CHECK(streamer->get_loaded_cells().is_empty());
		CHECK(streamer->get_child_count() == 0);
	}

	SUBCASE("Settings that move cells start over") {
		streamer->set_cell_size(200);
		CHECK(streamer->get_child_count() == 0);
		settle(streamer);
		CHECK(streamer->get_cell_root(Vector2i(0, 0))->get_position().is_equal_approx(Vector3(100, 0, 100)));
	}

	SUBCASE("Nodes that scripts freed are not a problem") {
		memdelete(streamer->get_cell_root(Vector2i(0, 0))->get_child(0));
		memdelete(streamer->get_cell_root(Vector2i(-1, 0)));
		target->set_position(Vector3(5000, 0, 0));
		settle(streamer);
		CHECK_FALSE(streamer->is_cell_loaded(Vector2i(0, 0)));
		CHECK_FALSE(streamer->is_cell_loaded(Vector2i(-1, 0)));
	}

	SUBCASE("A node that a script adds too early keeps its name") {
		const ObjectID old_root = root->get_instance_id();
		streamer->set_time_limit(0);
		streamer->reload_cell(Vector2i(0, 0));
		Node3D *early = nullptr;
		for (int i = 0; i < 5000 && !early; i++) {
			SceneTree::get_singleton()->process(0.01);
			OS::get_singleton()->delay_usec(200);
			Node3D *new_root = streamer->get_cell_root(Vector2i(0, 0));
			if (new_root && new_root->get_instance_id() != old_root && new_root->is_inside_tree() && new_root->get_child_count() == 0) {
				early = add_node(new_root, nullptr, "C");
			}
		}
		REQUIRE(early);
		settle(streamer);
		const Node3D *new_root = streamer->get_cell_root(Vector2i(0, 0));
		CHECK(early->get_name() == StringName("C"));
		REQUIRE(new_root->get_child_count() == 3);
		CHECK(new_root->get_child(2)->get_owner() == new_root);
	}

	memdelete(streamer);
	memdelete(target);
}

TEST_CASE("[SceneTree][WorldStreamer3D] Signals and state") {
	WorldStreamer3D *streamer = make_streamer(make_cells("world_streamer_state", { Vector2i(0, 0) }));
	streamer->set_load_distance(10);
	Recorder *recorder = memnew(Recorder(streamer));
	Node3D *target = make_target(streamer, Vector3(50, 0, 50));
	settle(streamer);
	CHECK(recorder->log == PackedStringArray({ "prepared (0, 0) inside=false nodes=4", "loaded (0, 0) inside=true nodes=4" }));
	recorder->log.clear();

	SUBCASE("State survives unloading") {
		target->set_position(Vector3(5000, 0, 50));
		settle(streamer);
		CHECK(recorder->log.has("saving (0, 0)"));
		CHECK(recorder->log.has("unloading (0, 0) nodes=4"));
		target->set_position(Vector3(50, 0, 50));
		settle(streamer);
		CHECK_MESSAGE(streamer->get_cell_root(Vector2i(0, 0))->find_child("Saved"), "The state should be there when the cell is prepared.");
	}

	SUBCASE("Saving includes loaded cells") {
		streamer->set_cell_state(Vector2i(7, 7), 1);
		const Dictionary state = streamer->get_state();
		CHECK(recorder->log == PackedStringArray({ "saving (0, 0)" }));
		CHECK(state.size() == 2);
		CHECK(state[Vector2i(0, 0)] == Variant("Saved"));
		streamer->set_cell_state(Vector2i(7, 7), Variant());
		CHECK(streamer->get_state().size() == 1);
	}

	SUBCASE("Setting the state reloads cells without saving them") {
		Dictionary state;
		state[Vector2i(0, 0)] = "Restored";
		CHECK(streamer->set_state(state) == OK);
		settle(streamer);
		CHECK_FALSE(recorder->log.has("saving (0, 0)"));
		CHECK(streamer->get_cell_root(Vector2i(0, 0))->find_child("Restored"));

		Dictionary damaged;
		damaged["0,0"] = 1;
		ERR_PRINT_OFF;
		CHECK(streamer->set_state(damaged) == ERR_INVALID_DATA);
		ERR_PRINT_ON;
		CHECK(streamer->get_cell_state(Vector2i(0, 0)) == Variant("Restored"));
	}

	memdelete(streamer);
	memdelete(recorder);
	memdelete(target);
}

TEST_CASE("[SceneTree][WorldStreamer3D] A tiny time limit still loads everything, one node per frame") {
	WorldStreamer3D *streamer = make_streamer(make_cells("world_streamer_budget", { Vector2i(0, 0) }));
	streamer->set_load_distance(10);
	streamer->set_time_limit(0);
	Node3D *target = make_target(streamer, Vector3(50, 0, 50));
	int most = 0;
	int previous = 0;
	for (int i = 0; i < 5000 && !streamer->is_cell_loaded(Vector2i(0, 0)); i++) {
		SceneTree::get_singleton()->process(0.01);
		OS::get_singleton()->delay_usec(200);
		const Node *root = streamer->get_cell_root(Vector2i(0, 0));
		const int count = root && root->is_inside_tree() ? root->find_children("*").size() + 1 : 0;
		most = MAX(most, count - previous);
		previous = count;
	}
	CHECK(streamer->is_cell_loaded(Vector2i(0, 0)));
	CHECK(previous == 5);
	CHECK(most == 1);
	memdelete(streamer);
	memdelete(target);
}

TEST_CASE("[SceneTree][WorldStreamer3D] Deleting the streamer at any moment") {
	const String directory = make_cells("world_streamer_delete", { Vector2i(0, 0), Vector2i(1, 0), Vector2i(0, 1), Vector2i(1, 1) });
	for (int frames = 0; frames < 40; frames++) {
		WorldStreamer3D *streamer = make_streamer(directory);
		streamer->set_time_limit(0);
		Node3D *target = make_target(streamer, Vector3(100, 0, 100));
		for (int i = 0; i < frames; i++) {
			SceneTree::get_singleton()->process(0.01);
			OS::get_singleton()->delay_usec(100);
		}
		memdelete(streamer);
		memdelete(target);
	}
}

TEST_CASE("[SceneTree][WorldStreamer3D] Damaged files become empty cells") {
	const String directory = make_cells("world_streamer_damaged", {});
	const Ref<FileAccess> file = FileAccess::open(directory.path_join("cell_0_0.tscn"), FileAccess::WRITE);
	file->store_string("[gd_scene");
	file->close();
	WorldStreamer3D *streamer = make_streamer(directory);
	streamer->set_load_distance(10);
	Node3D *target = make_target(streamer, Vector3(50, 0, 50));
	ERR_PRINT_OFF;
	settle(streamer);
	ERR_PRINT_ON;
	CHECK(streamer->is_cell_loaded(Vector2i(0, 0)));
	CHECK(streamer->get_cell_root(Vector2i(0, 0))->get_child_count() == 0);
	memdelete(streamer);
	memdelete(target);
}

#ifdef TOOLS_ENABLED
TEST_CASE("[SceneTree][WorldStreamer3D] Moving nodes into a cell") {
	Node3D *scene = memnew(Node3D);
	SceneTree::get_singleton()->get_root()->add_child(scene);
	WorldStreamer3D *streamer = memnew(WorldStreamer3D);
	streamer->set_cell_size(100);
	streamer->set_position(Vector3(7, 0, 0));
	scene->add_child(streamer);
	streamer->set_owner(scene);
	Node3D *first = add_node(streamer, scene, "First", Vector3(110, 5, 20));
	Node3D *inner = add_node(first, scene, "Inner", Vector3(1, 0, 0));
	add_node(streamer, scene, "Other");
	Node3D *last = add_node(streamer, scene, "Last", Vector3(190, 0, 90));

	const Ref<PackedScene> packed = WorldStreamerEditorPlugin::pack_cell(streamer, Vector2i(1, 0), Ref<PackedScene>(), { first, last });
	REQUIRE(packed.is_valid());

	// The scene is as it was.
	CHECK(first->get_index() == 0);
	CHECK(last->get_index() == 2);
	CHECK(first->get_position() == Vector3(110, 5, 20));
	CHECK(first->get_owner() == scene);
	CHECK(inner->get_owner() == scene);

	Node *cell = packed->instantiate();
	CHECK(cell->get_name() == StringName("cell_1_0"));
	REQUIRE(cell->get_child_count() == 2);
	CHECK(Object::cast_to<Node3D>(cell->get_child(0))->get_position().is_equal_approx(Vector3(-40, 5, -30)));
	CHECK(cell->has_node(NodePath("First/Inner")));
	memdelete(cell);

	// Adding to a cell keeps what is there.
	const Ref<PackedScene> extended = WorldStreamerEditorPlugin::pack_cell(streamer, Vector2i(1, 0), packed, { first });
	REQUIRE(extended.is_valid());
	cell = extended->instantiate();
	CHECK(cell->get_child_count() == 3);
	CHECK(cell->has_node(NodePath("Last")));
	CHECK(cell->has_node(NodePath("First2/Inner")));
	CHECK(first->get_name() == StringName("First"));
	memdelete(cell);

	memdelete(scene);
}
#endif // TOOLS_ENABLED

} // namespace TestWorldStreamer3D
