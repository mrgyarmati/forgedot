/**************************************************************************/
/*  world_streamer_3d.cpp                                                 */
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

#include "world_streamer_3d.h"

#include "world_far_view_baker.h"

#include "core/config/engine.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/os/os.h"
#include "core/os/thread_safe.h"
#include "scene/3d/camera_3d.h"
#include "scene/main/viewport.h"
#include "scene/resources/packed_scene.h"
#include "servers/rendering/rendering_server.h"

static constexpr const char *CELL_PREFIX = "cell_";

#ifdef TOOLS_ENABLED
Camera3D *(*WorldStreamer3D::get_editor_camera_func)() = nullptr;
#endif // TOOLS_ENABLED

// Cells.

Vector2i WorldStreamer3D::_get_local_cell(const Vector3 &p_position) const {
	// Cells are centered on multiples of the cell size plus one half, so that the origin is a corner.
	return Vector2i(
			CLAMP(Math::floor(p_position.x / cell_size), -MAX_COORDINATE, MAX_COORDINATE),
			CLAMP(Math::floor(p_position.z / cell_size), -MAX_COORDINATE, MAX_COORDINATE));
}

Vector3 WorldStreamer3D::_get_local_center(const Vector2i &p_cell) const {
	return Vector3((p_cell.x + (real_t)0.5) * cell_size, 0, (p_cell.y + (real_t)0.5) * cell_size);
}

real_t WorldStreamer3D::_get_cell_distance(const Vector2i &p_cell, const Vector3 &p_position) const {
	const Vector2 position(p_position.x, p_position.z);
	const Vector2 corner = Vector2(p_cell) * cell_size;
	return position.distance_to(position.clamp(corner, corner + Vector2(cell_size, cell_size)));
}

String WorldStreamer3D::get_cell_name(const Vector2i &p_cell) {
	return vformat("%s%d_%d", CELL_PREFIX, p_cell.x, p_cell.y);
}

bool WorldStreamer3D::parse_cell_name(const String &p_name, Vector2i &r_cell) {
	const PackedStringArray parts = p_name.trim_prefix(CELL_PREFIX).split("_");
	if (parts.size() != 2 || !parts[0].is_valid_int() || !parts[1].is_valid_int()) {
		return false;
	}
	const Vector2i cell(parts[0].to_int(), parts[1].to_int());
	if (get_cell_name(cell) != p_name) {
		return false; // "cell_01_2", for example, which would be the same cell as "cell_1_2".
	}
	r_cell = cell;
	return true;
}

const HashMap<Vector2i, String> &WorldStreamer3D::_get_paths() const {
	if (!paths_dirty) {
		return paths;
	}
	paths_dirty = false;
	paths.clear();
	if (cells_directory.is_empty()) {
		return paths;
	}
	// This also finds the converted files of exported projects.
	for (const String &file : ResourceLoader::list_directory(cells_directory)) {
		const String extension = file.get_extension();
		Vector2i cell;
		if ((extension != "tscn" && extension != "scn") || !parse_cell_name(file.get_basename(), cell)) {
			continue;
		}
		if (paths.has(cell)) {
			WARN_PRINT(vformat("There are two files for the same cell. Using \"%s\" instead of \"%s\".", paths[cell], file));
			continue;
		}
		paths[cell] = cells_directory.path_join(file);
	}
	return paths;
}

Vector2i WorldStreamer3D::get_cell_at(const Vector3 &p_position) const {
	ERR_FAIL_COND_V(!p_position.is_finite(), Vector2i());
	return _get_local_cell((is_inside_tree() ? get_global_transform() : get_transform()).affine_inverse().xform(p_position));
}

Vector3 WorldStreamer3D::get_cell_position(const Vector2i &p_cell) const {
	return (is_inside_tree() ? get_global_transform() : get_transform()).xform(_get_local_center(p_cell));
}

String WorldStreamer3D::get_cell_path(const Vector2i &p_cell) const {
	const String *path = _get_paths().getptr(p_cell);
	return path ? *path : String();
}

Node3D *WorldStreamer3D::get_cell_root(const Vector2i &p_cell) const {
	Cell *const *cell = cells.getptr(p_cell);
	return cell && (*cell)->stage > STAGE_READY ? ObjectDB::get_instance<Node3D>((*cell)->root_id) : nullptr;
}

bool WorldStreamer3D::is_cell_loaded(const Vector2i &p_cell) const {
	Cell *const *cell = cells.getptr(p_cell);
	return cell && (*cell)->stage == STAGE_LOADED;
}

bool WorldStreamer3D::is_area_loaded(const Vector3 &p_position, real_t p_radius) const {
	ERR_FAIL_COND_V(!p_position.is_finite() || !(p_radius >= 0.0), false);
	const Vector3 center = (is_inside_tree() ? get_global_transform() : get_transform()).affine_inverse().xform(p_position);
	const Vector2i first = _get_local_cell(center - Vector3(p_radius, 0, p_radius));
	const Vector2i last = _get_local_cell(center + Vector3(p_radius, 0, p_radius));
	// Stops at the first cell that is missing, so a radius that is much too large takes no time.
	for (int y = first.y; y <= last.y; y++) {
		for (int x = first.x; x <= last.x; x++) {
			const Vector2i coords(x, y);
			if (_get_cell_distance(coords, center) <= p_radius && !is_cell_loaded(coords)) {
				return false;
			}
		}
	}
	return true;
}

TypedArray<Vector2i> WorldStreamer3D::get_loaded_cells() const {
	TypedArray<Vector2i> loaded;
	for (const KeyValue<Vector2i, Cell *> &E : cells) {
		if (E.value->stage == STAGE_LOADED) {
			loaded.push_back(E.key);
		}
	}
	return loaded;
}

void WorldStreamer3D::reload_cell(const Vector2i &p_cell) {
	paths_dirty = true;
	Cell *const *cell = cells.getptr(p_cell);
	if (cell && (*cell)->stage != STAGE_QUEUED) {
		(*cell)->outdated = true;
	}
	targets_dirty = true;
}

// Loading, on worker threads.

void WorldStreamer3D::_instantiate(Cell *p_cell) {
	p_cell->root = p_cell->scene->instantiate();
	p_cell->scene.unref(); // The nodes keep the resources that they need.
}

void WorldStreamer3D::_instantiate_task(void *p_cell) {
	Cell *cell = static_cast<Cell *>(p_cell);
	if (Thread::is_main_thread()) { // In builds without threads.
		_instantiate(cell);
		return;
	}
	// Deferred calls of the new nodes must run here, because the main thread could run them too early.
	CallQueue *previous_queue = MessageQueue::get_singleton() == MessageQueue::get_main_singleton() ? nullptr : MessageQueue::get_singleton();
	CallQueue queue;
	MessageQueue::set_thread_singleton_override(&queue);
	const bool was_safe = is_current_thread_safe_for_nodes();
	set_current_thread_safe_for_nodes(true);
	_instantiate(cell);
	queue.flush();
	set_current_thread_safe_for_nodes(was_safe);
	MessageQueue::set_thread_singleton_override(previous_queue);
}

// The work on a cell that is no longer needed can't be canceled, but the wait is short.
void WorldStreamer3D::_wait_for_task(Cell *p_cell) {
	if (p_cell->stage == STAGE_LOADING || p_cell->stage == STAGE_FILE_LOADED) {
		p_cell->scene = ResourceLoader::load_threaded_get(p_cell->path);
	}
	if (p_cell->task == WorkerThreadPool::INVALID_TASK_ID) {
		return;
	}
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	while (!pool->is_task_completed(p_cell->task)) {
		// The task may be waiting for the renderer, which may need this thread.
		if (!OS::get_singleton()->is_separate_thread_rendering_enabled()) {
			RS::get_singleton()->sync();
		}
		OS::get_singleton()->delay_usec(500);
	}
	pool->wait_for_task_completion(p_cell->task);
	p_cell->task = WorkerThreadPool::INVALID_TASK_ID;
}

void WorldStreamer3D::_start_loading() {
	const bool in_editor = Engine::get_singleton()->is_editor_hint();
	int loading = 0;
	LocalVector<Cell *> queued;
	for (const KeyValue<Vector2i, Cell *> &E : cells) {
		Cell *cell = E.value;
		if (cell->stage == STAGE_LOADING || cell->stage == STAGE_FILE_LOADED || cell->stage == STAGE_INSTANTIATING) {
			loading++;
		} else if (cell->stage == STAGE_QUEUED) {
			const String *path = _get_paths().getptr(cell->coords);
			if (path) {
				cell->path = *path;
				queued.push_back(cell);
			} else if (!in_editor) {
				// Without a file, there is still an empty node, which scripts can fill.
				cell->root_id = memnew(Node3D)->get_instance_id();
				cell->stage = STAGE_READY;
			}
		}
	}
	while (loading < MAX_LOADING && !queued.is_empty()) {
		uint32_t nearest = 0;
		for (uint32_t i = 1; i < queued.size(); i++) {
			if (queued[i]->distance < queued[nearest]->distance) {
				nearest = i;
			}
		}
		Cell *cell = queued[nearest];
		queued.remove_at_unordered(nearest);
		cell->stage = STAGE_LOADING;
		if (in_editor) {
			cell->modified_time = FileAccess::get_modified_time(cell->path);
		}
		// The file can change at any time in the editor.
		ResourceLoader::load_threaded_request(cell->path, PackedScene::get_class_static(), false, in_editor ? ResourceLoader::CACHE_MODE_IGNORE : ResourceLoader::CACHE_MODE_REUSE);
		loading++;
	}
}

void WorldStreamer3D::_continue_loading() {
	for (const KeyValue<Vector2i, Cell *> &E : cells) {
		Cell *cell = E.value;
		if (cell->stage == STAGE_LOADING) {
			if (ResourceLoader::load_threaded_get_status(cell->path) != ResourceLoader::THREAD_LOAD_IN_PROGRESS) {
				// The loader's thread may still be about to let go of the file. If it is the last one to do so,
				// it doesn't free the file, so don't take it before the next frame.
				cell->stage = STAGE_FILE_LOADED;
			}
			continue;
		}
		if (cell->stage == STAGE_FILE_LOADED) {
			_wait_for_task(cell);
			cell->stage = STAGE_INSTANTIATING;
			if (cell->scene.is_valid()) {
				if (Engine::get_singleton()->is_editor_hint()) {
					// Tool scripts don't expect to be created on another thread.
					_instantiate(cell);
				} else {
					cell->task = WorkerThreadPool::get_singleton()->add_native_task(&WorldStreamer3D::_instantiate_task, cell, false, "Instantiate world cell");
				}
			}
		}
		if (cell->stage != STAGE_INSTANTIATING || (cell->task != WorkerThreadPool::INVALID_TASK_ID && !WorkerThreadPool::get_singleton()->is_task_completed(cell->task))) {
			continue;
		}

		_wait_for_task(cell);
		Node *root = cell->root;
		cell->root = nullptr;
		if (!Object::cast_to<Node3D>(root)) {
			ERR_PRINT(root ? vformat("The root of the cell \"%s\" must be a Node3D.", cell->path) : vformat("Can't load the cell \"%s\".", cell->path));
			if (root) {
				memdelete(root);
			}
			// Go on with an empty cell instead of trying again in every frame.
			root = memnew(Node3D);
		}
		cell->root_id = root->get_instance_id();
		cell->stage = STAGE_READY;
	}
}

// Adding and removing nodes, on the main thread.

// Plain nodes only group others, so nobody notices if their children arrive one after another.
// Everything else enters the tree together with its children, as it would in any other scene.
bool WorldStreamer3D::_is_splittable(const Node *p_node, const Node *p_root) {
	const StringName &type = p_node->get_class_name();
	return (type == Node3D::get_class_static() || type == Node::get_class_static()) && p_node->get_script().is_null() && (p_node == p_root || p_node->get_scene_file_path().is_empty());
}

// Returns the cell to work on next, or null if there is nothing to do.
WorldStreamer3D::Cell *WorldStreamer3D::_find_cell(bool p_remove) const {
	Cell *nearest = nullptr;
	for (const KeyValue<Vector2i, Cell *> &E : cells) {
		Cell *cell = E.value;
		const bool unneeded = !cell->wanted || cell->outdated;
		if (p_remove) {
			if (cell->stage == STAGE_REMOVING) {
				return cell;
			}
			if (unneeded && (cell->stage == STAGE_LOADED || cell->stage == STAGE_READY)) {
				nearest = cell;
			}
		} else {
			if (cell->stage == STAGE_ADDING) {
				return cell;
			}
			if (!unneeded && cell->stage == STAGE_READY && (!nearest || cell->distance < nearest->distance)) {
				nearest = cell;
			}
		}
	}
	return nearest;
}

// Signals can change or delete any cell, so the cell must not be used after emitting one.

void WorldStreamer3D::_add_step(Cell *p_cell) {
	const Vector2i coords = p_cell->coords;
	const bool in_editor = Engine::get_singleton()->is_editor_hint();

	if (p_cell->stage == STAGE_READY) {
		Node3D *root = ObjectDB::get_instance<Node3D>(p_cell->root_id);
		root->set_name(get_cell_name(coords));
		root->set_position(_get_local_center(coords));
		p_cell->pending.push_back({ get_instance_id(), p_cell->root_id });
		p_cell->stage = STAGE_ADDING;
		if (!in_editor) {
			emit_signal(SNAME("cell_prepared"), coords, root);
		}
		return;
	}

	if (!p_cell->pending.is_empty()) {
		const PendingNode next = p_cell->pending[p_cell->pending.size() - 1];
		p_cell->pending.resize(p_cell->pending.size() - 1);
		Node *parent = ObjectDB::get_instance<Node>(next.parent);
		Node *node = ObjectDB::get_instance<Node>(next.node);
		if (!node || node->get_parent()) {
			return; // Freed or used elsewhere by a script.
		}
		if (!parent) {
			memdelete(node);
			return;
		}
		if (_is_splittable(node, ObjectDB::get_instance<Node>(p_cell->root_id))) {
			for (int i = node->get_child_count() - 1; i >= 0; i--) {
				Node *child = node->get_child(i);
				node->remove_child(child);
				p_cell->pending.push_back({ next.node, child->get_instance_id() });
			}
		}
		const InternalMode internal = in_editor && parent == this ? INTERNAL_MODE_BACK : INTERNAL_MODE_DISABLED;
		if (parent->data.children.has(node->get_name())) {
			// A script has added a node with the same name. This one has to be renamed.
			Node *node_owner = node->get_owner();
			node->set_owner(nullptr);
			parent->add_child(node, false, internal);
			if (node_owner && node_owner->is_ancestor_of(node)) {
				node->set_owner(node_owner);
			}
		} else {
			// Node::add_child() would warn about the owner, which isn't an ancestor for this moment.
			parent->_add_child_nocheck(node, node->get_name(), internal);
		}
		return;
	}

	p_cell->stage = STAGE_LOADED;
	loaded_cells_dirty = true;
	Node3D *root = ObjectDB::get_instance<Node3D>(p_cell->root_id);
	if (!in_editor && root) {
		emit_signal(SNAME("cell_loaded"), coords, root);
	}
}

void WorldStreamer3D::_remove_step(Cell *p_cell) {
	const Vector2i coords = p_cell->coords;
	const ObjectID root_id = p_cell->root_id;
	Node *root = ObjectDB::get_instance<Node>(root_id);

	if (p_cell->stage != STAGE_REMOVING) {
		const bool announce = p_cell->stage == STAGE_LOADED && !Engine::get_singleton()->is_editor_hint();
		const bool save = !p_cell->outdated;
		p_cell->stage = STAGE_REMOVING;
		loaded_cells_dirty = true;
		if (announce && save && root) {
			emit_signal(SNAME("cell_saving"), coords, root);
			root = ObjectDB::get_instance<Node>(root_id);
		}
		if (announce && root) {
			emit_signal(SNAME("cell_unloading"), coords, root);
		}
		return;
	}

	Node *node = root;
	while (node && _is_splittable(node, root) && node->get_child_count() > 0) {
		node = node->get_child(-1);
	}
	if (node == root) {
		cells.erase(coords);
		memdelete(p_cell);
		targets_dirty = true; // It may be needed again by now.
	}
	if (node) {
		if (node->get_parent()) {
			node->get_parent()->remove_child(node);
		}
		memdelete(node);
	}
}

bool WorldStreamer3D::_step() {
	// Take turns, so that neither waits for long while targets are moving.
	for (int i = 0; i < 2; i++) {
		const bool remove = remove_next;
		remove_next = !remove_next;
		Cell *cell = _find_cell(remove);
		if (cell) {
			if (remove) {
				_remove_step(cell);
			} else {
				_add_step(cell);
			}
			return true;
		}
	}
	return false;
}

// Removes everything at once.
void WorldStreamer3D::_clear() {
	const auto free_node = [](const ObjectID &p_id) {
		Node *node = ObjectDB::get_instance<Node>(p_id);
		if (!node) {
			return;
		}
		if (node->get_parent()) {
			node->get_parent()->remove_child(node);
		}
		memdelete(node);
	};
	for (const KeyValue<Vector2i, Cell *> &E : cells) {
		Cell *cell = E.value;
		_wait_for_task(cell);
		if (cell->root) {
			memdelete(cell->root);
		}
		for (const PendingNode &pending : cell->pending) {
			const Node *node = ObjectDB::get_instance<Node>(pending.node);
			if (node && !node->get_parent()) {
				free_node(pending.node);
			}
		}
		free_node(cell->root_id);
		memdelete(cell);
	}
	cells.clear();
	targets_dirty = true;
	loaded_cells_dirty = true;
}

// Choosing cells.

bool WorldStreamer3D::_update_targets() {
	bool changed = false;
#ifdef TOOLS_ENABLED
	if (Engine::get_singleton()->is_editor_hint()) {
		// The camera of the editor is the only target there.
		targets.clear();
		const Camera3D *camera = editor_preview && is_part_of_edited_scene() && get_editor_camera_func ? get_editor_camera_func() : nullptr;
		if (camera) {
			Target target;
			target.id = camera->get_instance_id();
			targets.push_back(target);
		}
		changed = true;
	}
#endif // TOOLS_ENABLED
	const Transform3D to_local = get_global_transform().affine_inverse();
	for (uint32_t i = 0; i < targets.size();) {
		Target &target = targets[i];
		const Node3D *node = ObjectDB::get_instance<Node3D>(target.id);
		if (!node) {
			targets.remove_at_unordered(i);
			changed = true;
			continue;
		}
		Vector3 position;
		bool active = node->is_inside_tree();
		if (active) {
			position = to_local.xform(node->get_global_position());
			active = position.is_finite();
		}
		if (active != target.active || (active && position.distance_to(target.position) > cell_size * TARGET_STEP)) {
			target.active = active;
			target.position = position;
			changed = true;
		}
		i++;
	}
	return changed;
}

void WorldStreamer3D::_update_wanted() {
	for (const KeyValue<Vector2i, Cell *> &E : cells) {
		E.value->wanted = false;
		E.value->distance = Math::INF;
		for (const Target &target : targets) {
			if (target.active) {
				E.value->distance = MIN(E.value->distance, _get_cell_distance(E.key, target.position));
			}
		}
	}

	// Targets can move this much further before the next update.
	const real_t radius = load_distance + cell_size * TARGET_STEP;
	const int reach = MIN(Math::ceil(radius / cell_size), (real_t)(MAX_CELLS_PER_SIDE / 2));
	for (const Target &target : targets) {
		if (!target.active) {
			continue;
		}
		const Vector2i center = _get_local_cell(target.position);
		for (int y = -reach; y <= reach; y++) {
			for (int x = -reach; x <= reach; x++) {
				const Vector2i coords = center + Vector2i(x, y);
				const real_t distance = _get_cell_distance(coords, target.position);
				if (distance > radius) {
					continue;
				}
				Cell *&cell = cells[coords];
				if (!cell) {
					cell = memnew(Cell);
					cell->coords = coords;
					cell->distance = distance;
				}
				cell->wanted = true;
				cell->distance = MIN(cell->distance, distance);
			}
		}
	}

	LocalVector<Vector2i> unneeded;
	for (const KeyValue<Vector2i, Cell *> &E : cells) {
		Cell *cell = E.value;
		if (cell->wanted) {
			continue;
		}
		if (cell->stage == STAGE_QUEUED) {
			unneeded.push_back(E.key);
		} else {
			// Loaded cells stay a little longer, so that walking along a border doesn't reload them.
			cell->wanted = cell->distance <= radius + unload_margin;
		}
	}
	for (const Vector2i &coords : unneeded) {
		memdelete(cells[coords]);
		cells.erase(coords);
	}
}

void WorldStreamer3D::_update() {
	if (_update_targets() || targets_dirty) {
		targets_dirty = false;
		_update_wanted();
	}
	_continue_loading();
	_start_loading();

	// At least one step per frame, however long it takes. Otherwise, the world might never load.
	const uint64_t start = OS::get_singleton()->get_ticks_usec();
	const uint64_t limit = time_limit * 1000.0;
	while (is_inside_tree() && _step() && OS::get_singleton()->get_ticks_usec() - start < limit) {
	}
	if (is_inside_tree()) {
		_update_far_view();
	}
}

// Far view.

// Runs after the steps, so that a cell and its simplified version change places within one frame.
void WorldStreamer3D::_update_far_view() {
	const Camera3D *camera = nullptr;
#ifdef TOOLS_ENABLED
	if (Engine::get_singleton()->is_editor_hint()) {
		camera = editor_preview && is_part_of_edited_scene() && get_editor_camera_func ? get_editor_camera_func() : nullptr;
	} else
#endif // TOOLS_ENABLED
	{
		camera = get_viewport()->get_camera_3d();
	}
	if (!camera || !is_visible_in_tree()) {
		far_view.hide();
		return;
	}
	const Transform3D transform = get_global_transform();
	const Vector3 position = transform.affine_inverse().xform(camera->get_global_position());
	if (!position.is_finite()) {
		return;
	}
	WorldFarView::Settings settings;
	settings.directory = cells_directory;
	settings.cell_size = cell_size;
	settings.view_distance = far_view_distance;
	settings.cells_distance = load_distance + unload_margin + cell_size;
	LocalVector<Vector2i> loaded;
	const bool changed = loaded_cells_dirty;
	if (changed) {
		loaded_cells_dirty = false;
		for (const KeyValue<Vector2i, Cell *> &E : cells) {
			if (E.value->stage == STAGE_LOADED) {
				loaded.push_back(E.key);
			}
		}
	}
	far_view.update(settings, changed ? &loaded : nullptr, position, transform, get_world_3d()->get_scenario());
}

Error WorldStreamer3D::start_far_view_baker(WorldFarViewBaker &r_baker, bool p_force) {
	ERR_FAIL_COND_V_MSG(cells_directory.is_empty(), ERR_UNCONFIGURED, "Set the cells directory before baking the far view.");
	paths_dirty = true;
	return r_baker.start(cells_directory, _get_paths(), cell_size, load_distance, far_view_max_triangles, p_force);
}

void WorldStreamer3D::reload_far_view() {
	far_view.reload();
}

bool WorldStreamer3D::is_far_view_loaded() const {
	return far_view_distance <= 0.0 || far_view.is_loaded();
}

Error WorldStreamer3D::bake_far_view(bool p_force) {
	WorldFarViewBaker baker;
	const Error error = start_far_view_baker(baker, p_force);
	if (error != OK) {
		return error;
	}
	while (baker.step()) {
	}
	reload_far_view();
	return baker.get_error();
}

// State.

void WorldStreamer3D::set_cell_state(const Vector2i &p_cell, const Variant &p_state) {
	if (p_state.get_type() == Variant::NIL) {
		states.erase(p_cell);
	} else {
		states[p_cell] = p_state;
	}
}

Variant WorldStreamer3D::get_cell_state(const Vector2i &p_cell) const {
	const Variant *state = states.getptr(p_cell);
	return state ? *state : Variant();
}

Dictionary WorldStreamer3D::get_state() {
	const TypedArray<Vector2i> loaded = get_loaded_cells();
	for (int i = 0; i < loaded.size(); i++) {
		const Vector2i coords = loaded[i];
		Node3D *root = is_cell_loaded(coords) ? get_cell_root(coords) : nullptr;
		if (root) {
			emit_signal(SNAME("cell_saving"), coords, root);
		}
	}
	Dictionary state;
	for (const KeyValue<Vector2i, Variant> &E : states) {
		state[E.key] = E.value.duplicate(true);
	}
	return state;
}

Error WorldStreamer3D::set_state(const Dictionary &p_state) {
	// The state may come from the network, so check all of it before changing anything.
	for (const KeyValue<Variant, Variant> &E : p_state) {
		ERR_FAIL_COND_V_MSG(E.key.get_type() != Variant::VECTOR2I, ERR_INVALID_DATA, "The keys of a WorldStreamer3D state must be Vector2i coordinates.");
	}
	states.clear();
	for (const KeyValue<Variant, Variant> &E : p_state) {
		set_cell_state(E.key, E.value.duplicate(true));
	}
	for (const KeyValue<Vector2i, Cell *> &E : cells) {
		if (E.value->stage == STAGE_ADDING || E.value->stage == STAGE_LOADED) {
			E.value->outdated = true;
		}
	}
	return OK;
}

// Node.

void WorldStreamer3D::set_cells_directory(const String &p_directory) {
	if (cells_directory == p_directory) {
		return;
	}
	cells_directory = p_directory;
	paths_dirty = true;
	far_view.reload();
	_clear();
}

void WorldStreamer3D::set_cell_size(real_t p_size) {
	ERR_FAIL_COND(!Math::is_finite(p_size));
	const real_t size = MAX(p_size, (real_t)1.0);
	if (cell_size == size) {
		return;
	}
	cell_size = size;
	_clear();
	update_configuration_warnings();
}

void WorldStreamer3D::set_load_distance(real_t p_distance) {
	ERR_FAIL_COND(!Math::is_finite(p_distance));
	load_distance = MAX(p_distance, (real_t)0.0);
	targets_dirty = true;
	update_configuration_warnings();
}

void WorldStreamer3D::set_unload_margin(real_t p_margin) {
	unload_margin = MAX(p_margin, (real_t)0.0);
	targets_dirty = true;
}

void WorldStreamer3D::set_time_limit(double p_milliseconds) {
	time_limit = MAX(p_milliseconds, 0.0);
}

void WorldStreamer3D::set_editor_preview(bool p_enabled) {
	editor_preview = p_enabled;
}

void WorldStreamer3D::set_far_view_distance(real_t p_distance) {
	ERR_FAIL_COND(!Math::is_finite(p_distance));
	far_view_distance = MAX(p_distance, (real_t)0.0);
}

void WorldStreamer3D::set_far_view_max_triangles(int p_triangles) {
	far_view_max_triangles = MAX(p_triangles, 64);
}

void WorldStreamer3D::add_target(Node3D *p_target) {
	ERR_FAIL_NULL(p_target);
	for (const Target &target : targets) {
		if (target.id == p_target->get_instance_id()) {
			return;
		}
	}
	Target target;
	target.id = p_target->get_instance_id();
	targets.push_back(target);
	targets_dirty = true;
}

void WorldStreamer3D::remove_target(Node3D *p_target) {
	ERR_FAIL_NULL(p_target);
	for (uint32_t i = 0; i < targets.size(); i++) {
		if (targets[i].id == p_target->get_instance_id()) {
			targets.remove_at_unordered(i);
			targets_dirty = true;
			return;
		}
	}
}

PackedStringArray WorldStreamer3D::get_configuration_warnings() const {
	PackedStringArray warnings = Node3D::get_configuration_warnings();
	if (load_distance > cell_size * (MAX_CELLS_PER_SIDE / 2 - 1)) {
		warnings.push_back(RTR("The load distance is more than 31 cells, so not all of that area is loaded. Use larger cells or a shorter distance."));
	}
	return warnings;
}

void WorldStreamer3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			targets_dirty = true;
			set_process_internal(true);
#ifdef TOOLS_ENABLED
			if (Engine::get_singleton()->is_editor_hint()) {
				// Files may have been saved while another scene was open.
				paths_dirty = true;
				for (const KeyValue<Vector2i, Cell *> &E : cells) {
					Cell *cell = E.value;
					if (cell->stage != STAGE_QUEUED && (get_cell_path(E.key) != cell->path || FileAccess::get_modified_time(cell->path) != cell->modified_time)) {
						cell->outdated = true;
					}
				}
			}
#endif // TOOLS_ENABLED
		} break;

		case NOTIFICATION_ENTER_WORLD: {
			set_notify_transform(true);
		} break;

		case NOTIFICATION_EXIT_WORLD: {
			far_view.hide();
		} break;

		case NOTIFICATION_TRANSFORM_CHANGED: {
			far_view.set_transform(get_global_transform());
		} break;

		case NOTIFICATION_INTERNAL_PROCESS: {
			_update();
		} break;
	}
}

void WorldStreamer3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_cells_directory", "directory"), &WorldStreamer3D::set_cells_directory);
	ClassDB::bind_method(D_METHOD("get_cells_directory"), &WorldStreamer3D::get_cells_directory);
	ClassDB::bind_method(D_METHOD("set_cell_size", "size"), &WorldStreamer3D::set_cell_size);
	ClassDB::bind_method(D_METHOD("get_cell_size"), &WorldStreamer3D::get_cell_size);
	ClassDB::bind_method(D_METHOD("set_load_distance", "distance"), &WorldStreamer3D::set_load_distance);
	ClassDB::bind_method(D_METHOD("get_load_distance"), &WorldStreamer3D::get_load_distance);
	ClassDB::bind_method(D_METHOD("set_unload_margin", "margin"), &WorldStreamer3D::set_unload_margin);
	ClassDB::bind_method(D_METHOD("get_unload_margin"), &WorldStreamer3D::get_unload_margin);
	ClassDB::bind_method(D_METHOD("set_time_limit", "milliseconds"), &WorldStreamer3D::set_time_limit);
	ClassDB::bind_method(D_METHOD("get_time_limit"), &WorldStreamer3D::get_time_limit);
	ClassDB::bind_method(D_METHOD("set_editor_preview", "enabled"), &WorldStreamer3D::set_editor_preview);
	ClassDB::bind_method(D_METHOD("is_editor_preview"), &WorldStreamer3D::is_editor_preview);

	ClassDB::bind_method(D_METHOD("set_far_view_distance", "distance"), &WorldStreamer3D::set_far_view_distance);
	ClassDB::bind_method(D_METHOD("get_far_view_distance"), &WorldStreamer3D::get_far_view_distance);
	ClassDB::bind_method(D_METHOD("set_far_view_max_triangles", "triangles"), &WorldStreamer3D::set_far_view_max_triangles);
	ClassDB::bind_method(D_METHOD("get_far_view_max_triangles"), &WorldStreamer3D::get_far_view_max_triangles);
	ClassDB::bind_method(D_METHOD("bake_far_view", "force"), &WorldStreamer3D::bake_far_view, DEFVAL(false));
	ClassDB::bind_method(D_METHOD("is_far_view_loaded"), &WorldStreamer3D::is_far_view_loaded);
	ClassDB::bind_method(D_METHOD("get_far_view_tile_count"), &WorldStreamer3D::get_far_view_tile_count);

	ClassDB::bind_method(D_METHOD("add_target", "target"), &WorldStreamer3D::add_target);
	ClassDB::bind_method(D_METHOD("remove_target", "target"), &WorldStreamer3D::remove_target);

	ClassDB::bind_static_method("WorldStreamer3D", D_METHOD("get_cell_name", "cell"), &WorldStreamer3D::get_cell_name);
	ClassDB::bind_method(D_METHOD("get_cell_at", "position"), &WorldStreamer3D::get_cell_at);
	ClassDB::bind_method(D_METHOD("get_cell_position", "cell"), &WorldStreamer3D::get_cell_position);
	ClassDB::bind_method(D_METHOD("get_cell_path", "cell"), &WorldStreamer3D::get_cell_path);
	ClassDB::bind_method(D_METHOD("get_cell_root", "cell"), &WorldStreamer3D::get_cell_root);
	ClassDB::bind_method(D_METHOD("is_cell_loaded", "cell"), &WorldStreamer3D::is_cell_loaded);
	ClassDB::bind_method(D_METHOD("is_area_loaded", "position", "radius"), &WorldStreamer3D::is_area_loaded);
	ClassDB::bind_method(D_METHOD("get_loaded_cells"), &WorldStreamer3D::get_loaded_cells);
	ClassDB::bind_method(D_METHOD("reload_cell", "cell"), &WorldStreamer3D::reload_cell);

	ClassDB::bind_method(D_METHOD("set_cell_state", "cell", "state"), &WorldStreamer3D::set_cell_state);
	ClassDB::bind_method(D_METHOD("get_cell_state", "cell"), &WorldStreamer3D::get_cell_state);
	ClassDB::bind_method(D_METHOD("get_state"), &WorldStreamer3D::get_state);
	ClassDB::bind_method(D_METHOD("set_state", "state"), &WorldStreamer3D::set_state);

	ADD_PROPERTY(PropertyInfo(Variant::STRING, "cells_directory", PROPERTY_HINT_DIR), "set_cells_directory", "get_cells_directory");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cell_size", PROPERTY_HINT_RANGE, "16,1024,1,or_greater,suffix:m"), "set_cell_size", "get_cell_size");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "load_distance", PROPERTY_HINT_RANGE, "0,4096,1,or_greater,suffix:m"), "set_load_distance", "get_load_distance");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "unload_margin", PROPERTY_HINT_RANGE, "0,512,1,or_greater,suffix:m"), "set_unload_margin", "get_unload_margin");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "time_limit", PROPERTY_HINT_RANGE, "0.1,16,0.1,or_greater,suffix:ms"), "set_time_limit", "get_time_limit");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "editor_preview"), "set_editor_preview", "is_editor_preview");

	ADD_GROUP("Far View", "far_view_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "far_view_distance", PROPERTY_HINT_RANGE, "0,16384,1,or_greater,suffix:m"), "set_far_view_distance", "get_far_view_distance");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "far_view_max_triangles", PROPERTY_HINT_RANGE, "256,16384,1,or_greater"), "set_far_view_max_triangles", "get_far_view_max_triangles");

	const PropertyInfo cell(Variant::VECTOR2I, "cell");
	const PropertyInfo root(Variant::OBJECT, "root", PROPERTY_HINT_NODE_TYPE, Node3D::get_class_static());
	ADD_SIGNAL(MethodInfo("cell_prepared", cell, root));
	ADD_SIGNAL(MethodInfo("cell_loaded", cell, root));
	ADD_SIGNAL(MethodInfo("cell_saving", cell, root));
	ADD_SIGNAL(MethodInfo("cell_unloading", cell, root));
}

WorldStreamer3D::~WorldStreamer3D() {
	_clear();
}
