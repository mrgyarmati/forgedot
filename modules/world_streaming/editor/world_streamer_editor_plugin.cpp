/**************************************************************************/
/*  world_streamer_editor_plugin.cpp                                      */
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

#include "world_streamer_editor_plugin.h"

#include "../world_far_view_baker.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "editor/editor_node.h"
#include "editor/editor_string_names.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/file_system/editor_paths.h"
#include "editor/gui/editor_toaster.h"
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "editor/scene/3d/node_3d_editor_viewport.h"
#include "scene/3d/camera_3d.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/resources/packed_scene.h"

Camera3D *WorldStreamerEditorPlugin::_get_editor_camera() {
	Node3DEditor *editor = Node3DEditor::get_singleton();
	return editor ? editor->get_last_used_viewport()->get_camera_3d() : nullptr;
}

WorldStreamer3D *WorldStreamerEditorPlugin::_get_streamer() const {
	WorldStreamer3D *streamer = ObjectDB::get_instance<WorldStreamer3D>(streamer_id);
	return streamer && streamer->is_inside_tree() ? streamer : nullptr;
}

static void get_owned_nodes(Node *p_node, const Node *p_owner, LocalVector<Node *> &r_nodes) {
	if (p_node->get_owner() == p_owner) {
		r_nodes.push_back(p_node);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		get_owned_nodes(p_node->get_child(i), p_owner, r_nodes);
	}
}

Ref<PackedScene> WorldStreamerEditorPlugin::pack_cell(WorldStreamer3D *p_streamer, const Vector2i &p_cell, const Ref<PackedScene> &p_scene, const LocalVector<Node3D *> &p_children) {
	Node *root = nullptr;
	if (p_scene.is_valid()) {
		root = p_scene->instantiate(PackedScene::GEN_EDIT_STATE_MAIN);
		ERR_FAIL_NULL_V(root, Ref<PackedScene>());
		// Otherwise, the scene would be saved as an instance of itself.
		root->set_scene_instance_state(Ref<SceneState>());
	} else {
		root = memnew(Node3D);
		root->set_name(WorldStreamer3D::get_cell_name(p_cell));
	}

	const Transform3D to_streamer = p_streamer->is_inside_tree() ? p_streamer->get_global_transform().affine_inverse() : p_streamer->get_transform().affine_inverse();
	const Vector3 center = to_streamer.xform(p_streamer->get_cell_position(p_cell));

	// Pack the nodes themselves. Copies would lose changes inside of instanced scenes.
	struct Moved {
		Node3D *node = nullptr;
		Node *owner = nullptr;
		StringName name;
		Transform3D transform;
		int index = 0;
		LocalVector<Node *> owned;
	};
	LocalVector<Moved> moved;
	for (Node3D *child : p_children) {
		Moved entry;
		entry.node = child;
		entry.owner = child->get_owner();
		entry.name = child->get_name();
		entry.transform = child->get_transform();
		entry.index = child->get_index();
		get_owned_nodes(child, entry.owner, entry.owned);
		moved.push_back(entry);
	}
	for (Moved &entry : moved) {
		for (Node *node : entry.owned) {
			node->set_owner(nullptr);
		}
		p_streamer->remove_child(entry.node);
		entry.node->set_transform(entry.transform.translated(-center));
		root->add_child(entry.node, true);
		for (Node *node : entry.owned) {
			node->set_owner(root);
		}
	}

	Ref<PackedScene> packed;
	packed.instantiate();
	const Error error = packed->pack(root);

	for (Moved &entry : moved) {
		for (Node *node : entry.owned) {
			node->set_owner(nullptr);
		}
		root->remove_child(entry.node);
		entry.node->set_name(entry.name);
		entry.node->set_transform(entry.transform);
		p_streamer->add_child(entry.node, true);
	}
	// In ascending order, so that each index is valid when it is used.
	for (Moved &entry : moved) {
		p_streamer->move_child(entry.node, entry.index);
		for (Node *node : entry.owned) {
			node->set_owner(entry.owner);
		}
	}
	memdelete(root);
	return error == OK ? packed : Ref<PackedScene>();
}

void WorldStreamerEditorPlugin::_replace_file(ObjectID p_streamer, const Vector2i &p_cell, const String &p_path, const PackedByteArray &p_expected, const PackedByteArray &p_content) {
	const PackedByteArray current = FileAccess::exists(p_path) ? FileAccess::get_file_as_bytes(p_path) : PackedByteArray();
	if (current != p_expected) {
		EditorToaster::get_singleton()->popup_str(vformat(TTR("\"%s\" has been changed since, so it was left as it is. Check it for nodes that are now missing or there twice."), p_path), EditorToaster::SEVERITY_WARNING);
		return;
	}
	if (p_content.is_empty()) {
		DirAccess::remove_absolute(p_path);
	} else {
		const Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::WRITE);
		if (file.is_null() || !file->store_buffer(p_content)) {
			EditorToaster::get_singleton()->popup_str(vformat(TTR("Can't write \"%s\"."), p_path), EditorToaster::SEVERITY_ERROR);
			return;
		}
	}
	EditorFileSystem::get_singleton()->update_file(p_path);
	WorldStreamer3D *streamer = ObjectDB::get_instance<WorldStreamer3D>(p_streamer);
	if (streamer) {
		streamer->reload_cell(p_cell);
	}
}

void WorldStreamerEditorPlugin::_move_children() {
	WorldStreamer3D *streamer = _get_streamer();
	const Node *scene_root = EditorNode::get_singleton()->get_edited_scene();
	if (!streamer || !scene_root) {
		return;
	}
	EditorToaster *toaster = EditorToaster::get_singleton();
	const String directory = streamer->get_cells_directory();
	if (directory.is_empty() || !DirAccess::dir_exists_absolute(directory)) {
		toaster->popup_str(TTR("Set the Cells Directory property of the WorldStreamer3D to an existing folder first."), EditorToaster::SEVERITY_WARNING);
		return;
	}

	HashMap<Vector2i, LocalVector<Node3D *>> children;
	int count = 0;
	for (int i = 0; i < streamer->get_child_count(false); i++) {
		Node3D *child = Object::cast_to<Node3D>(streamer->get_child(i, false));
		if (child && (child->get_owner() == scene_root)) {
			children[streamer->get_cell_at(child->get_global_position())].push_back(child);
			count++;
		}
	}
	if (count == 0) {
		toaster->popup_str(TTR("Add 3D nodes as children of the WorldStreamer3D first. They are then moved into the cells at their positions."), EditorToaster::SEVERITY_WARNING);
		return;
	}

	// Prepare every file before changing anything.
	struct Change {
		Vector2i cell;
		String path;
		PackedByteArray before;
		PackedByteArray after;
	};
	LocalVector<Change> changes;
	const String temporary = EditorPaths::get_singleton()->get_temp_dir().path_join("world_streamer_cell.tscn");
	const String temporary_binary = temporary.get_basename() + ".scn";
	for (const KeyValue<Vector2i, LocalVector<Node3D *>> &E : children) {
		Change change;
		change.cell = E.key;
		change.path = streamer->get_cell_path(E.key);
		Ref<PackedScene> scene;
		if (change.path.is_empty()) {
			change.path = directory.path_join(WorldStreamer3D::get_cell_name(E.key) + ".tscn");
		}
		if (FileAccess::exists(change.path)) {
			if (EditorNode::get_singleton()->is_scene_open(change.path)) {
				toaster->popup_str(vformat(TTR("Close the scene \"%s\" first, because nodes would be added to it."), change.path), EditorToaster::SEVERITY_WARNING);
				return;
			}
			change.before = FileAccess::get_file_as_bytes(change.path);
			scene = ResourceLoader::load(change.path, PackedScene::get_class_static(), ResourceLoader::CACHE_MODE_IGNORE);
			if (scene.is_null() || change.before.is_empty()) {
				toaster->popup_str(vformat(TTR("Can't load \"%s\"."), change.path), EditorToaster::SEVERITY_ERROR);
				return;
			}
		}
		const Ref<PackedScene> packed = pack_cell(streamer, E.key, scene, E.value);
		const String &target = change.path.has_extension("scn") ? temporary_binary : temporary;
		if (packed.is_valid() && ResourceSaver::save(packed, target) == OK) {
			change.after = FileAccess::get_file_as_bytes(target);
			DirAccess::remove_absolute(target);
		}
		if (change.after.is_empty()) {
			toaster->popup_str(vformat(TTR("Can't save the nodes for \"%s\"."), change.path), EditorToaster::SEVERITY_ERROR);
			return;
		}
		changes.push_back(change);
	}

	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action(TTR("Move Nodes into World Cells"), UndoRedo::MERGE_DISABLE, streamer);
	undo_redo->force_fixed_history();
	for (const Change &change : changes) {
		undo_redo->add_do_method(this, "_replace_file", streamer->get_instance_id(), change.cell, change.path, change.before, change.after);
		undo_redo->add_undo_method(this, "_replace_file", streamer->get_instance_id(), change.cell, change.path, change.after, change.before);
	}
	for (int i = 0; i < streamer->get_child_count(false); i++) {
		Node3D *child = Object::cast_to<Node3D>(streamer->get_child(i, false));
		if (!child || child->get_owner() != scene_root) {
			continue;
		}
		undo_redo->add_do_method(streamer, "remove_child", child);
		undo_redo->add_undo_method(streamer, "add_child", child, true);
		undo_redo->add_undo_method(streamer, "move_child", child, i);
		LocalVector<Node *> owned;
		get_owned_nodes(child, scene_root, owned);
		for (Node *node : owned) {
			undo_redo->add_undo_method(node, "set_owner", scene_root);
		}
		undo_redo->add_undo_reference(child);
	}
	undo_redo->commit_action();
	toaster->popup_str(vformat(TTR("Moved %d nodes into %d cells."), count, changes.size()));
}

void WorldStreamerEditorPlugin::_open_cell() {
	const WorldStreamer3D *streamer = _get_streamer();
	if (!streamer) {
		return;
	}
	const String path = streamer->get_cell_path(camera_cell);
	if (path.is_empty()) {
		EditorToaster::get_singleton()->popup_str(vformat(TTR("Cell %s has no file yet. Add nodes to the WorldStreamer3D there, and move them into cells."), camera_cell), EditorToaster::SEVERITY_WARNING);
		return;
	}
	EditorNode::get_singleton()->open_scene(path);
}

void WorldStreamerEditorPlugin::_bake_far_view() {
	WorldStreamer3D *streamer = _get_streamer();
	if (!streamer) {
		return;
	}
	EditorToaster *toaster = EditorToaster::get_singleton();
	const String directory = streamer->get_cells_directory();
	if (directory.is_empty() || !DirAccess::dir_exists_absolute(directory)) {
		toaster->popup_str(TTR("Set the Cells Directory property of the WorldStreamer3D to an existing folder first."), EditorToaster::SEVERITY_WARNING);
		return;
	}
	WorldFarViewBaker baker;
	Error error = streamer->start_far_view_baker(baker, false);
	bool canceled = false;
	if (error == OK) {
		EditorProgress progress("bake_far_view", TTR("Baking Far View"), baker.get_steps_total(), true);
		while (!canceled && baker.step()) {
			canceled = progress.step(vformat(TTR("%d of %d tiles"), baker.get_steps_done(), baker.get_steps_total()), baker.get_steps_done());
		}
		error = baker.get_error();
	}
	streamer->reload_far_view();
	EditorFileSystem::get_singleton()->scan_changes();
	if (error != OK) {
		toaster->popup_str(TTR("Can't bake the far view. See the Output panel for the reason."), EditorToaster::SEVERITY_ERROR);
	} else if (canceled) {
		toaster->popup_str(TTR("The far view isn't complete. Bake it again to continue."), EditorToaster::SEVERITY_WARNING);
	} else {
		toaster->popup_str(vformat(TTR("The far view is up to date. Baked %d tiles that had changed."), baker.get_baked_count()));
	}
}

void WorldStreamerEditorPlugin::_update_toolbar() {
	const WorldStreamer3D *streamer = _get_streamer();
	const Camera3D *camera = _get_editor_camera();
	if (!streamer || !camera) {
		return;
	}
	const Vector2i cell = streamer->get_cell_at(camera->get_global_position());
	if (cell != camera_cell || open_button->get_text().is_empty()) {
		camera_cell = cell;
		open_button->set_text(vformat(TTR("Open Cell %s"), cell));
	}
}

void WorldStreamerEditorPlugin::edit(Object *p_object) {
	const WorldStreamer3D *streamer = Object::cast_to<WorldStreamer3D>(p_object);
	streamer_id = streamer ? streamer->get_instance_id() : ObjectID();
	_update_toolbar();
}

bool WorldStreamerEditorPlugin::handles(Object *p_object) const {
	return Object::cast_to<WorldStreamer3D>(p_object) != nullptr;
}

void WorldStreamerEditorPlugin::make_visible(bool p_visible) {
	toolbar->set_visible(p_visible);
	set_process(p_visible);
}

void WorldStreamerEditorPlugin::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			const Ref<Theme> theme = EditorNode::get_singleton()->get_editor_theme();
			move_button->set_button_icon(theme->get_icon(SNAME("Save"), EditorStringName(EditorIcons)));
			open_button->set_button_icon(theme->get_icon(SNAME("PackedScene"), EditorStringName(EditorIcons)));
			bake_button->set_button_icon(theme->get_icon(SNAME("Bake"), EditorStringName(EditorIcons)));
			set_process(toolbar->is_visible());
		} break;

		case NOTIFICATION_PROCESS: {
			_update_toolbar();
		} break;
	}
}

void WorldStreamerEditorPlugin::_bind_methods() {
	// For undo and redo.
	ClassDB::bind_method(D_METHOD("_replace_file", "streamer", "cell", "path", "expected", "content"), &WorldStreamerEditorPlugin::_replace_file);
}

WorldStreamerEditorPlugin::WorldStreamerEditorPlugin() {
	WorldStreamer3D::get_editor_camera_func = _get_editor_camera;

	toolbar = memnew(HBoxContainer);
	toolbar->hide();

	move_button = memnew(Button);
	move_button->set_theme_type_variation(SceneStringName(FlatButton));
	move_button->set_text(TTRC("Move Children into Cells"));
	move_button->set_tooltip_text(TTRC("Move the 3D nodes below the WorldStreamer3D out of this scene, into the files of the cells at their positions."));
	move_button->connect(SceneStringName(pressed), callable_mp(this, &WorldStreamerEditorPlugin::_move_children));
	toolbar->add_child(move_button);

	open_button = memnew(Button);
	open_button->set_theme_type_variation(SceneStringName(FlatButton));
	open_button->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
	open_button->set_tooltip_text(TTR("Open the scene of the cell that the 3D view's camera is in."));
	open_button->connect(SceneStringName(pressed), callable_mp(this, &WorldStreamerEditorPlugin::_open_cell));
	toolbar->add_child(open_button);

	bake_button = memnew(Button);
	bake_button->set_theme_type_variation(SceneStringName(FlatButton));
	bake_button->set_text(TTRC("Bake Far View"));
	bake_button->set_tooltip_text(TTRC("Create the simplified versions of the cells that are shown beyond the load distance. Only cells that have changed since the last time are baked."));
	bake_button->connect(SceneStringName(pressed), callable_mp(this, &WorldStreamerEditorPlugin::_bake_far_view));
	toolbar->add_child(bake_button);

	add_control_to_container(CONTAINER_SPATIAL_EDITOR_MENU, toolbar);
}

WorldStreamerEditorPlugin::~WorldStreamerEditorPlugin() {
	WorldStreamer3D::get_editor_camera_func = nullptr;
}
