/**************************************************************************/
/*  world_streamer_editor_plugin.h                                        */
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

#include "editor/plugins/editor_plugin.h"

class Button;
class HBoxContainer;
class PackedScene;

// Moves nodes from the edited scene into the cell files of a WorldStreamer3D, and opens those files.
class WorldStreamerEditorPlugin : public EditorPlugin {
	GDCLASS(WorldStreamerEditorPlugin, EditorPlugin);

	HBoxContainer *toolbar = nullptr;
	Button *move_button = nullptr;
	Button *open_button = nullptr;
	Button *bake_button = nullptr;

	ObjectID streamer_id;
	Vector2i camera_cell;

	static Camera3D *_get_editor_camera();

	WorldStreamer3D *_get_streamer() const;
	void _move_children();
	void _open_cell();
	void _bake_far_view();
	void _update_toolbar();

	// Does nothing if the file isn't as expected, so that undoing never loses later changes.
	void _replace_file(ObjectID p_streamer, const Vector2i &p_cell, const String &p_path, const PackedByteArray &p_expected, const PackedByteArray &p_content);

protected:
	static void _bind_methods();
	void _notification(int p_what);

public:
	// Returns a copy of the cell's scene, or a new scene, with these children of the streamer added to it.
	// The children themselves end up as they were.
	static Ref<PackedScene> pack_cell(WorldStreamer3D *p_streamer, const Vector2i &p_cell, const Ref<PackedScene> &p_scene, const LocalVector<Node3D *> &p_children);

	virtual String get_plugin_name() const override { return "WorldStreamer"; }
	virtual void edit(Object *p_object) override;
	virtual bool handles(Object *p_object) const override;
	virtual void make_visible(bool p_visible) override;

	WorldStreamerEditorPlugin();
	~WorldStreamerEditorPlugin();
};
