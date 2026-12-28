/**************************************************************************/
/*  world_streamer_3d.h                                                   */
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

#include "world_far_view.h"

#include "core/object/worker_thread_pool.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/variant/typed_array.h"
#include "scene/3d/node_3d.h"

class Camera3D;
class PackedScene;
class WorldFarViewBaker;

// Loads the square cells of a large world around its targets and unloads them again.
//
// A worker thread loads the scene of a cell and builds its nodes. The main thread then adds them to the
// tree, and later frees them, one by one within a time limit per frame.
class WorldStreamer3D : public Node3D {
	GDCLASS(WorldStreamer3D, Node3D);

	static constexpr int MAX_LOADING = 4; // Cells that are loaded at the same time.
	static constexpr int MAX_CELLS_PER_SIDE = 65; // Around one target.
	static constexpr real_t MAX_COORDINATE = 1.0e9; // In cells. Keeps coordinates within 32 bits.
	// Targets can move by this part of a cell before the distances are measured again.
	static constexpr real_t TARGET_STEP = 1.0 / 32.0;

	enum Stage {
		STAGE_QUEUED,
		STAGE_LOADING, // ResourceLoader loads the file.
		STAGE_FILE_LOADED,
		STAGE_INSTANTIATING, // A worker thread uses `scene` and `root`.
		STAGE_READY, // Not in the tree yet.
		STAGE_ADDING,
		STAGE_LOADED,
		STAGE_REMOVING,
	};

	struct PendingNode {
		ObjectID parent;
		ObjectID node;
	};

	struct Cell {
		Vector2i coords;
		Stage stage = STAGE_QUEUED;
		bool wanted = false;
		bool outdated = false; // Has to be loaded again.
		real_t distance = 0.0; // To the nearest target.
		String path;
		WorkerThreadPool::TaskID task = WorkerThreadPool::INVALID_TASK_ID;
		Ref<PackedScene> scene;
		Node *root = nullptr; // Only while instantiating.
		ObjectID root_id; // After that. Users can free the node at any time.
		uint64_t modified_time = 0; // Of the file. Only in the editor.
		LocalVector<PendingNode> pending; // Nodes to add, last one first.
	};

	struct Target {
		ObjectID id;
		Vector3 position;
		bool active = false;
	};

	String cells_directory;
	real_t cell_size = 256.0;
	real_t load_distance = 512.0;
	real_t unload_margin = 64.0;
	double time_limit = 2.0;
	bool editor_preview = true;
	real_t far_view_distance = 4096.0;
	int far_view_max_triangles = 4096;

	mutable HashMap<Vector2i, String> paths; // Of the files in the directory.
	HashMap<Vector2i, Cell *> cells;
	HashMap<Vector2i, Variant> states;
	LocalVector<Target> targets;
	mutable bool paths_dirty = true;
	bool targets_dirty = true;
	bool remove_next = false;

	WorldFarView far_view;
	bool loaded_cells_dirty = true; // For the far view.

	static void _instantiate(Cell *p_cell);
	static void _instantiate_task(void *p_cell);
	static bool _is_splittable(const Node *p_node, const Node *p_root);

	const HashMap<Vector2i, String> &_get_paths() const;
	bool _update_targets();
	void _update_wanted();
	void _start_loading();
	void _continue_loading();
	static void _wait_for_task(Cell *p_cell);
	Cell *_find_cell(bool p_remove) const;
	void _add_step(Cell *p_cell);
	void _remove_step(Cell *p_cell);
	bool _step();
	void _update_far_view();
	void _update();
	void _clear();

	Vector2i _get_local_cell(const Vector3 &p_position) const;
	Vector3 _get_local_center(const Vector2i &p_cell) const;
	real_t _get_cell_distance(const Vector2i &p_cell, const Vector3 &p_position) const;

protected:
	static void _bind_methods();
	void _notification(int p_what);

public:
#ifdef TOOLS_ENABLED
	static Camera3D *(*get_editor_camera_func)(); // Used by the editor.
#endif // TOOLS_ENABLED

	void set_cells_directory(const String &p_directory);
	String get_cells_directory() const { return cells_directory; }

	void set_cell_size(real_t p_size);
	real_t get_cell_size() const { return cell_size; }

	void set_load_distance(real_t p_distance);
	real_t get_load_distance() const { return load_distance; }

	void set_unload_margin(real_t p_margin);
	real_t get_unload_margin() const { return unload_margin; }

	void set_time_limit(double p_milliseconds);
	double get_time_limit() const { return time_limit; }

	void set_editor_preview(bool p_enabled);
	bool is_editor_preview() const { return editor_preview; }

	void set_far_view_distance(real_t p_distance);
	real_t get_far_view_distance() const { return far_view_distance; }

	void set_far_view_max_triangles(int p_triangles);
	int get_far_view_max_triangles() const { return far_view_max_triangles; }

	Error start_far_view_baker(WorldFarViewBaker &r_baker, bool p_force); // For the editor, which shows the progress.
	void reload_far_view();
	Error bake_far_view(bool p_force = false);
	bool is_far_view_loaded() const;
	int get_far_view_tile_count() const { return far_view.get_drawn_tile_count(); }

	void add_target(Node3D *p_target);
	void remove_target(Node3D *p_target);

	static String get_cell_name(const Vector2i &p_cell);
	static bool parse_cell_name(const String &p_name, Vector2i &r_cell);

	Vector2i get_cell_at(const Vector3 &p_position) const;
	Vector3 get_cell_position(const Vector2i &p_cell) const;
	String get_cell_path(const Vector2i &p_cell) const;
	Node3D *get_cell_root(const Vector2i &p_cell) const;
	bool is_cell_loaded(const Vector2i &p_cell) const;
	bool is_area_loaded(const Vector3 &p_position, real_t p_radius) const;
	TypedArray<Vector2i> get_loaded_cells() const;
	void reload_cell(const Vector2i &p_cell);

	void set_cell_state(const Vector2i &p_cell, const Variant &p_state);
	Variant get_cell_state(const Vector2i &p_cell) const;
	Dictionary get_state();
	Error set_state(const Dictionary &p_state);

	PackedStringArray get_configuration_warnings() const override;

	~WorldStreamer3D();
};
