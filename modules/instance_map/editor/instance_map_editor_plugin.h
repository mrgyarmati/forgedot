/**************************************************************************/
/*  instance_map_editor_plugin.h                                          */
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

#include "core/math/random_pcg.h"
#include "editor/plugins/editor_plugin.h"

class Button;
class CheckBox;
class HBoxContainer;
class OptionButton;
class SpinBox;
class StandardMaterial3D;

// A brush that paints and erases instances of the selected InstanceMap3D in the 3D editor.
class InstanceMapEditorPlugin : public EditorPlugin {
	GDCLASS(InstanceMapEditorPlugin, EditorPlugin);

	static constexpr int MAX_ATTEMPTS = 1000; // Per dab, to keep large brushes responsive.
	static constexpr uint64_t MAX_DAB_TIME = 50; // In milliseconds, for the same reason.

	enum Tool {
		TOOL_NONE,
		TOOL_PAINT,
		TOOL_ERASE,
	};

	HBoxContainer *toolbar = nullptr;
	Button *paint_button = nullptr;
	Button *erase_button = nullptr;
	OptionButton *type_list = nullptr;
	CheckBox *all_types = nullptr;
	SpinBox *radius = nullptr;
	SpinBox *spacing = nullptr;
	SpinBox *scale_variation = nullptr;
	CheckBox *random_rotation = nullptr;

	ObjectID map_id;
	Tool tool = TOOL_NONE;
	RandomPCG rng;

	RID ring_mesh;
	RID ring_instance;
	Ref<StandardMaterial3D> ring_material;

	// Terrain nodes in the edited scene, see InstanceMapGround.
	LocalVector<ObjectID> ground_nodes;
	uint64_t ground_nodes_expire = 0;

	// The stroke in progress. It becomes one undoable action when the mouse button is released.
	bool stroking = false;
	Vector3 last_dab;
	Ref<InstanceMapData> stroke_data;
	PackedInt64Array stroke_ids;
	PackedFloat32Array stroke_transforms;

	static Camera3D *_get_editor_camera();

	InstanceMap3D *_get_map() const;
	void _set_tool(Tool p_tool);
	void _tool_toggled(bool p_pressed, int p_tool);
	void _all_types_toggled(bool p_pressed);
	void _update_type_list();
	void _update_toolbar();

	void _update_ground_nodes();
	bool _raycast(const Vector3 &p_from, const Vector3 &p_to, Vector3 &r_position) const;
	bool _find_ground(Camera3D *p_camera, const Point2 &p_point, Vector3 &r_position, bool &r_on_plane);
	void _show_ring(const Vector3 &p_position);
	void _hide_ring();

	bool _begin_stroke();
	void _dab(const Vector3 &p_center, bool p_on_plane);
	void _paint(InstanceMap3D *p_map, const Vector3 &p_center, bool p_on_plane);
	void _erase(InstanceMap3D *p_map, const Vector3 &p_center);
	void _end_stroke();

protected:
	void _notification(int p_what);

public:
	virtual AfterGUIInput forward_3d_gui_input(Camera3D *p_camera, const Ref<InputEvent> &p_event) override;
	virtual String get_plugin_name() const override { return "InstanceMap"; }
	virtual void edit(Object *p_object) override;
	virtual bool handles(Object *p_object) const override;
	virtual void make_visible(bool p_visible) override;

	InstanceMapEditorPlugin();
	~InstanceMapEditorPlugin();
};
