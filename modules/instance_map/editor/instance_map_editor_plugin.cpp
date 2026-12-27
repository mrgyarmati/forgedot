/**************************************************************************/
/*  instance_map_editor_plugin.cpp                                        */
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

#include "instance_map_editor_plugin.h"

#include "instance_map_ground.h"

#include "core/input/input.h"
#include "core/math/triangle_mesh.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/os/os.h"
#include "editor/editor_node.h"
#include "editor/editor_string_names.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/gui/editor_toaster.h"
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "editor/scene/3d/node_3d_editor_viewport.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/check_box.h"
#include "scene/gui/label.h"
#include "scene/gui/option_button.h"
#include "scene/gui/spin_box.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/material.h"
#include "servers/rendering/rendering_server.h"

#ifndef PHYSICS_3D_DISABLED
#include "servers/physics_3d/physics_server_3d.h"
#endif // PHYSICS_3D_DISABLED

Camera3D *InstanceMapEditorPlugin::_get_editor_camera() {
	Node3DEditor *editor = Node3DEditor::get_singleton();
	return editor ? editor->get_last_used_viewport()->get_camera_3d() : nullptr;
}

InstanceMap3D *InstanceMapEditorPlugin::_get_map() const {
	InstanceMap3D *map = ObjectDB::get_instance<InstanceMap3D>(map_id);
	return map && map->is_inside_tree() ? map : nullptr;
}

// Toolbar.

void InstanceMapEditorPlugin::_set_tool(Tool p_tool) {
	_end_stroke();
	if ((tool == TOOL_NONE) != (p_tool == TOOL_NONE)) {
		// The handles for moving the node would be in the way of the brush.
		Dictionary state;
		state["transform_gizmo"] = p_tool == TOOL_NONE;
		for (uint32_t i = 0; i < Node3DEditor::VIEWPORTS_COUNT; i++) {
			Node3DEditor::get_singleton()->get_editor_viewport(i)->set_state(state);
		}
	}
	tool = p_tool;
	_hide_ring();
	_update_toolbar();
}

void InstanceMapEditorPlugin::_tool_toggled(bool p_pressed, int p_tool) {
	_set_tool(p_pressed ? (Tool)p_tool : TOOL_NONE);
}

void InstanceMapEditorPlugin::_all_types_toggled(bool p_pressed) {
	_update_toolbar();
}

void InstanceMapEditorPlugin::_update_type_list() {
	const InstanceMap3D *map = _get_map();
	PackedStringArray names;
	if (map) {
		const TypedArray<InstanceMapType> types = map->get_types();
		for (int i = 0; i < types.size(); i++) {
			const Ref<InstanceMapType> type = types[i];
			String name;
			if (type.is_valid()) {
				name = type->get_name();
				if (name.is_empty() && !type->is_built_in()) {
					name = type->get_path().get_file().get_basename();
				}
			}
			names.push_back(name.is_empty() ? vformat(TTR("Type %d"), i) : name);
		}
	}

	bool same = names.size() == type_list->get_item_count();
	for (int i = 0; same && i < names.size(); i++) {
		same = names[i] == type_list->get_item_text(i);
	}
	if (same) {
		return;
	}
	const int selected = type_list->get_selected();
	type_list->clear();
	for (const String &name : names) {
		type_list->add_item(name);
	}
	if (!names.is_empty()) {
		type_list->select(CLAMP(selected, 0, names.size() - 1));
	}
	_update_toolbar();
}

void InstanceMapEditorPlugin::_update_toolbar() {
	paint_button->set_pressed_no_signal(tool == TOOL_PAINT);
	erase_button->set_pressed_no_signal(tool == TOOL_ERASE);
	type_list->set_disabled(type_list->get_item_count() == 0 || (tool == TOOL_ERASE && all_types->is_pressed()));
	all_types->set_visible(tool == TOOL_ERASE);
	radius->get_parent_control()->set_visible(tool != TOOL_NONE);
	spacing->get_parent_control()->set_visible(tool == TOOL_PAINT);
	scale_variation->get_parent_control()->set_visible(tool == TOOL_PAINT);
	random_rotation->set_visible(tool == TOOL_PAINT);
}

// Finding the ground.

void InstanceMapEditorPlugin::_update_ground_nodes() {
	// Looking through a large scene for every movement of the mouse would be slow.
	const uint64_t now = OS::get_singleton()->get_ticks_msec();
	if (now < ground_nodes_expire) {
		return;
	}
	ground_nodes_expire = now + 1000;
	ground_nodes.clear();
	if (Node *scene = EditorNode::get_singleton()->get_edited_scene()) {
		InstanceMapGround::find_nodes(scene, ground_nodes);
	}
}

// Finds what the segment hits first: a collision shape, a visible mesh or the ground of a terrain node. The last
// two make it possible to paint on ground that has no collision. Instances of the map are none of these, so they
// don't stack.
bool InstanceMapEditorPlugin::_raycast(const Vector3 &p_from, const Vector3 &p_to, Vector3 &r_position) const {
	const Ref<World3D> world = _get_map()->get_world_3d();
	real_t nearest = Math::INF;

#ifndef PHYSICS_3D_DISABLED
	PS3DT::RayParameters parameters;
	parameters.from = p_from;
	parameters.to = p_to;
	PS3DT::RayResult result;
	if (world->get_direct_space_state()->intersect_ray(parameters, result)) {
		r_position = result.position;
		nearest = p_from.distance_squared_to(result.position);
	}
#endif // PHYSICS_3D_DISABLED

	for (const ObjectID &id : RS::get_singleton()->instances_cull_ray(p_from, p_to, world->get_scenario())) {
		const MeshInstance3D *mesh_instance = ObjectDB::get_instance<MeshInstance3D>(id);
		if (!mesh_instance || mesh_instance->get_mesh().is_null() || !mesh_instance->is_visible_in_tree()) {
			continue;
		}
		const Ref<TriangleMesh> triangles = mesh_instance->get_mesh()->generate_triangle_mesh();
		if (triangles.is_null()) {
			continue;
		}
		const Transform3D transform = mesh_instance->get_global_transform();
		const Transform3D to_local = transform.affine_inverse();
		Vector3 position;
		Vector3 normal;
		if (!triangles->intersect_segment(to_local.xform(p_from), to_local.xform(p_to), position, normal)) {
			continue;
		}
		position = transform.xform(position);
		const real_t distance = p_from.distance_squared_to(position);
		if (distance < nearest) {
			nearest = distance;
			r_position = position;
		}
	}

	for (const ObjectID &id : ground_nodes) {
		Node3D *node = ObjectDB::get_instance<Node3D>(id);
		if (!node || !node->is_inside_tree() || !node->is_visible_in_tree() || node->get_world_3d() != world) {
			continue;
		}
		Vector3 position;
		if (!InstanceMapGround::intersect_segment(node, p_from, p_to, position)) {
			continue;
		}
		const real_t distance = p_from.distance_squared_to(position);
		if (distance < nearest) {
			nearest = distance;
			r_position = position;
		}
	}
	return nearest < Math::INF;
}

bool InstanceMapEditorPlugin::_find_ground(Camera3D *p_camera, const Point2 &p_point, Vector3 &r_position, bool &r_on_plane) {
	_update_ground_nodes();
	const Vector3 from = p_camera->project_ray_origin(p_point);
	const Vector3 direction = p_camera->project_ray_normal(p_point);
	r_on_plane = false;
	if (_raycast(from, from + direction * p_camera->get_far(), r_position)) {
		return true;
	}
	// Without any ground, use the height of the node.
	r_on_plane = true;
	return Plane(Vector3(0, 1, 0), _get_map()->get_global_position()).intersects_ray(from, direction, &r_position);
}

void InstanceMapEditorPlugin::_show_ring(const Vector3 &p_position) {
	RenderingServer *rs = RS::get_singleton();
	if (ring_instance.is_null()) {
		ring_instance = rs->instance_create2(ring_mesh, _get_map()->get_world_3d()->get_scenario());
		rs->instance_geometry_set_cast_shadows_setting(ring_instance, RSE::SHADOW_CASTING_SETTING_OFF);
	}
	ring_material->set_albedo(tool == TOOL_PAINT ? Color(0.4, 1.0, 0.4) : Color(1.0, 0.35, 0.3));
	const real_t size = radius->get_value();
	rs->instance_set_transform(ring_instance, Transform3D(Basis::from_scale(Vector3(size, size, size)), p_position));
}

void InstanceMapEditorPlugin::_hide_ring() {
	if (ring_instance.is_valid()) {
		RS::get_singleton()->free_rid(ring_instance);
		ring_instance = RID();
	}
}

// Painting.

bool InstanceMapEditorPlugin::_begin_stroke() {
	_update_type_list();
	const InstanceMap3D *map = _get_map();
	stroke_data = map->get_data();
	if (stroke_data.is_valid() && EditorNode::get_singleton()->is_resource_read_only(stroke_data)) {
		EditorToaster::get_singleton()->popup_str(TTR("The instances belong to another scene. Open that scene to edit them, or save them as a separate file."), EditorToaster::SEVERITY_WARNING);
		return false;
	}
	if (tool == TOOL_PAINT) {
		const TypedArray<InstanceMapType> types = map->get_types();
		if (types.is_empty()) {
			EditorToaster::get_singleton()->popup_str(TTR("Add an InstanceMapType to the Types property of the InstanceMap3D first."), EditorToaster::SEVERITY_WARNING);
			return false;
		}
		const Ref<InstanceMapType> type = types[type_list->get_selected()];
		if (type.is_null() || type->get_mesh().is_null()) {
			EditorToaster::get_singleton()->popup_str(TTR("The selected type has no mesh, so painting it wouldn't show anything."), EditorToaster::SEVERITY_WARNING);
			return false;
		}
	}
	stroking = true;
	return true;
}

void InstanceMapEditorPlugin::_dab(const Vector3 &p_center, bool p_on_plane) {
	InstanceMap3D *map = _get_map();
	last_dab = p_center;
	if (tool == TOOL_PAINT) {
		_paint(map, p_center, p_on_plane);
	} else {
		_erase(map, p_center);
	}
}

void InstanceMapEditorPlugin::_paint(InstanceMap3D *p_map, const Vector3 &p_center, bool p_on_plane) {
	const int type = type_list->get_selected();
	const real_t brush_radius = radius->get_value();
	const real_t distance = spacing->get_value();
	const real_t variation = scale_variation->get_value() / 100.0;
	const Transform3D to_local = p_map->get_global_transform().affine_inverse();

	// Try random points and keep those that are far enough from the others.
	const real_t ratio = brush_radius / distance;
	const int attempts = CLAMP(Math::ceil(Math::PI * ratio * ratio), 1, MAX_ATTEMPTS);
	LocalVector<Vector3> positions;
	TypedArray<Transform3D> transforms;
	const uint64_t start = OS::get_singleton()->get_ticks_msec();
	for (int i = 0; i < attempts; i++) {
		if (OS::get_singleton()->get_ticks_msec() - start > MAX_DAB_TIME) {
			break; // Some terrains take long to find out that there is no ground, such as beyond their edge.
		}
		// The square root spreads the points evenly over the disk.
		const real_t offset = brush_radius * Math::sqrt(rng.randf());
		const real_t angle = rng.randf() * Math::TAU;
		Vector3 position = p_center + Vector3(Math::cos(angle), 0, Math::sin(angle)) * offset;
		if (!p_on_plane) {
			// Follows slopes of up to 45 degrees, but doesn't reach a roof or a valley floor far away.
			const Vector3 reach(0, brush_radius + 1.0, 0);
			if (!_raycast(position + reach, position - reach, position)) {
				continue;
			}
		}
		if (p_map->find_nearest_instance(position, distance, type) >= 0) {
			continue;
		}
		bool free = true;
		for (const Vector3 &other : positions) {
			if (other.distance_squared_to(position) < distance * distance) {
				free = false;
				break;
			}
		}
		if (!free) {
			continue;
		}
		positions.push_back(position);

		Basis basis;
		if (random_rotation->is_pressed()) {
			basis.rotate(Vector3(0, 1, 0), rng.randf() * Math::TAU);
		}
		basis.scale(Vector3(1, 1, 1) * rng.random(1.0 - variation, 1.0 + variation));
		transforms.push_back(to_local * Transform3D(basis, position));
	}
	if (transforms.is_empty()) {
		return;
	}

	if (stroke_data.is_null()) {
		stroke_data.instantiate();
		p_map->set_data(stroke_data);
	}
	const PackedFloat32Array packed = InstanceMap3D::pack_transforms(transforms);
	stroke_ids.append_array(stroke_data->add_instances(type, packed));
	stroke_transforms.append_array(packed);
}

void InstanceMapEditorPlugin::_erase(InstanceMap3D *p_map, const Vector3 &p_center) {
	if (stroke_data.is_null()) {
		return;
	}
	PackedInt64Array ids;
	for (const int64_t id : p_map->find_instances(p_center, radius->get_value(), all_types->is_pressed() ? -1 : type_list->get_selected())) {
		// The rest were added by scripts, which place them again anyway.
		if (stroke_data->has_instance(id)) {
			ids.push_back(id);
		}
	}
	if (ids.is_empty()) {
		return;
	}
	stroke_ids.append_array(ids);
	stroke_transforms.append_array(stroke_data->get_instances(ids));
	stroke_data->erase_instances(ids);
}

void InstanceMapEditorPlugin::_end_stroke() {
	if (!stroking) {
		return;
	}
	stroking = false;
	InstanceMap3D *map = _get_map();
	if (map && !stroke_ids.is_empty()) {
		EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
		undo_redo->create_action(tool == TOOL_PAINT ? TTR("Paint Instances") : TTR("Erase Instances"), UndoRedo::MERGE_DISABLE, map);
		undo_redo->force_fixed_history(); // The data may be a separate file, but belongs to this edit.
		// Undoing never takes away the data itself. Starting over would give the same IDs to other instances.
		undo_redo->add_do_property(map, "data", stroke_data);
		if (tool == TOOL_PAINT) {
			undo_redo->add_do_method(stroke_data.ptr(), "set_instances", stroke_ids, stroke_transforms);
			undo_redo->add_undo_method(stroke_data.ptr(), "erase_instances", stroke_ids);
		} else {
			undo_redo->add_do_method(stroke_data.ptr(), "erase_instances", stroke_ids);
			undo_redo->add_undo_method(stroke_data.ptr(), "set_instances", stroke_ids, stroke_transforms);
		}
		undo_redo->add_do_reference(stroke_data.ptr());
		undo_redo->add_undo_reference(stroke_data.ptr());
		undo_redo->commit_action(false);
	}
	stroke_data.unref();
	stroke_ids.clear();
	stroke_transforms.clear();
}

// Plugin.

EditorPlugin::AfterGUIInput InstanceMapEditorPlugin::forward_3d_gui_input(Camera3D *p_camera, const Ref<InputEvent> &p_event) {
	if (tool == TOOL_NONE) {
		return AFTER_GUI_INPUT_PASS;
	}
	if (!_get_map()) {
		_end_stroke();
		return AFTER_GUI_INPUT_PASS;
	}

	const Ref<InputEventKey> key = p_event;
	if (key.is_valid() && key->is_pressed() && key->get_keycode() == Key::ESCAPE) {
		_set_tool(TOOL_NONE);
		return AFTER_GUI_INPUT_STOP;
	}

	const Ref<InputEventMouseButton> button = p_event;
	if (button.is_valid() && button->get_button_index() == MouseButton::LEFT) {
		if (!button->is_pressed()) {
			const bool was_stroking = stroking;
			_end_stroke();
			return was_stroking ? AFTER_GUI_INPUT_STOP : AFTER_GUI_INPUT_PASS;
		}
		if (button->is_alt_pressed()) {
			return AFTER_GUI_INPUT_PASS; // Moves the camera when a three-button mouse is emulated.
		}
		Vector3 position;
		bool on_plane;
		if (_begin_stroke() && _find_ground(p_camera, button->get_position(), position, on_plane)) {
			_show_ring(position);
			_dab(position, on_plane);
		}
		return AFTER_GUI_INPUT_STOP;
	}

	const Ref<InputEventMouseMotion> motion = p_event;
	if (motion.is_valid()) {
		if (Input::get_singleton()->get_mouse_mode() == Input::MouseMode::MOUSE_MODE_CAPTURED) {
			_hide_ring();
			return AFTER_GUI_INPUT_PASS;
		}
		if (stroking && !motion->get_button_mask().has_flag(MouseButtonMask::LEFT)) {
			_end_stroke(); // The button was released where it couldn't be noticed.
		}
		Vector3 position;
		bool on_plane;
		if (!_find_ground(p_camera, motion->get_position(), position, on_plane)) {
			_hide_ring();
			return stroking ? AFTER_GUI_INPUT_STOP : AFTER_GUI_INPUT_PASS;
		}
		_show_ring(position);
		if (stroking) {
			if (position.distance_to(last_dab) > radius->get_value() / 4.0) {
				_dab(position, on_plane);
			}
			return AFTER_GUI_INPUT_STOP;
		}
	}
	return AFTER_GUI_INPUT_PASS;
}

void InstanceMapEditorPlugin::edit(Object *p_object) {
	_end_stroke();
	_hide_ring();
	const InstanceMap3D *map = Object::cast_to<InstanceMap3D>(p_object);
	map_id = map ? map->get_instance_id() : ObjectID();
	ground_nodes_expire = 0;
	_update_type_list();
}

bool InstanceMapEditorPlugin::handles(Object *p_object) const {
	return Object::cast_to<InstanceMap3D>(p_object) != nullptr;
}

void InstanceMapEditorPlugin::make_visible(bool p_visible) {
	toolbar->set_visible(p_visible);
	set_process(p_visible);
	if (!p_visible) {
		_set_tool(TOOL_NONE);
	}
}

void InstanceMapEditorPlugin::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			const Ref<Theme> theme = EditorNode::get_singleton()->get_editor_theme();
			paint_button->set_button_icon(theme->get_icon(SNAME("Paint"), EditorStringName(EditorIcons)));
			erase_button->set_button_icon(theme->get_icon(SNAME("Eraser"), EditorStringName(EditorIcons)));
		} break;

		case NOTIFICATION_PROCESS: {
			// The types can change at any time in the inspector.
			_update_type_list();
		} break;

		case NOTIFICATION_EXIT_TREE: {
			_end_stroke();
			_hide_ring();
		} break;
	}
}

InstanceMapEditorPlugin::InstanceMapEditorPlugin() {
	InstanceMap3D::get_editor_camera_func = _get_editor_camera;
	rng.randomize();

	toolbar = memnew(HBoxContainer);
	toolbar->hide();

	const auto add_tool = [&](Tool p_tool, const String &p_tooltip) {
		Button *button = memnew(Button);
		button->set_theme_type_variation(SceneStringName(FlatButton));
		button->set_toggle_mode(true);
		button->set_tooltip_text(p_tooltip);
		button->set_accessibility_name(p_tooltip);
		button->connect(SceneStringName(toggled), callable_mp(this, &InstanceMapEditorPlugin::_tool_toggled).bind((int)p_tool));
		toolbar->add_child(button);
		return button;
	};
	paint_button = add_tool(TOOL_PAINT, TTRC("Paint Instances"));
	erase_button = add_tool(TOOL_ERASE, TTRC("Erase Instances"));

	type_list = memnew(OptionButton);
	type_list->set_auto_translate_mode(AUTO_TRANSLATE_MODE_DISABLED);
	type_list->set_theme_type_variation(SceneStringName(FlatButton));
	type_list->set_tooltip_text(TTRC("The type to paint or erase, from the Types property of the InstanceMap3D."));
	type_list->set_accessibility_name(TTRC("Instance Type"));
	toolbar->add_child(type_list);

	all_types = memnew(CheckBox);
	all_types->set_text(TTRC("All Types"));
	all_types->connect(SceneStringName(toggled), callable_mp(this, &InstanceMapEditorPlugin::_all_types_toggled));
	toolbar->add_child(all_types);

	const auto add_number = [&](const String &p_name, const String &p_suffix, const String &p_tooltip, double p_min, double p_max, double p_step, double p_value) {
		HBoxContainer *box = memnew(HBoxContainer);
		box->add_child(memnew(Label(p_name)));
		SpinBox *number = memnew(SpinBox);
		number->set_suffix(p_suffix);
		number->set_tooltip_text(p_tooltip);
		number->set_accessibility_name(p_name);
		number->set_min(p_min);
		number->set_max(p_max);
		number->set_step(p_step);
		number->set_value(p_value);
		box->add_child(number);
		toolbar->add_child(box);
		return number;
	};
	radius = add_number(TTRC("Radius"), "m", TTRC("The size of the brush."), 0.1, 200.0, 0.1, 10.0);
	spacing = add_number(TTRC("Spacing"), "m", TTRC("The smallest distance between instances of the same type."), 0.1, 200.0, 0.1, 4.0);
	scale_variation = add_number(TTRC("Scale Variation"), "%", TTRC("How much larger or smaller than the mesh an instance can be."), 0.0, 90.0, 1.0, 0.0);

	random_rotation = memnew(CheckBox);
	random_rotation->set_text(TTRC("Random Rotation"));
	random_rotation->set_tooltip_text(TTRC("Turn each instance around its vertical axis by a random angle."));
	random_rotation->set_pressed(true);
	toolbar->add_child(random_rotation);

	add_control_to_container(CONTAINER_SPATIAL_EDITOR_MENU, toolbar);

	// A circle with a radius of one meter, drawn over everything.
	constexpr int SEGMENTS = 64;
	PackedVector3Array points;
	for (int i = 0; i <= SEGMENTS; i++) {
		const real_t angle = Math::TAU * i / SEGMENTS;
		points.push_back(Vector3(Math::cos(angle), 0, Math::sin(angle)));
	}
	Array arrays;
	arrays.resize(RSE::ARRAY_MAX);
	arrays[RSE::ARRAY_VERTEX] = points;
	ring_material.instantiate();
	ring_material->set_shading_mode(StandardMaterial3D::SHADING_MODE_UNSHADED);
	ring_material->set_flag(StandardMaterial3D::FLAG_DISABLE_DEPTH_TEST, true);
	ring_material->set_flag(StandardMaterial3D::FLAG_DISABLE_FOG, true);
	ring_mesh = RS::get_singleton()->mesh_create();
	RS::get_singleton()->mesh_add_surface_from_arrays(ring_mesh, RSE::PRIMITIVE_LINE_STRIP, arrays);
	RS::get_singleton()->mesh_surface_set_material(ring_mesh, 0, ring_material->get_rid());

	_update_toolbar();
}

InstanceMapEditorPlugin::~InstanceMapEditorPlugin() {
	InstanceMap3D::get_editor_camera_func = nullptr;
	_hide_ring();
	RS::get_singleton()->free_rid(ring_mesh);
}
