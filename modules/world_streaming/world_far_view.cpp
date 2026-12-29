/**************************************************************************/
/*  world_far_view.cpp                                                    */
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

#include "world_far_view.h"

#include "core/io/resource_loader.h"
#include "servers/rendering/rendering_server.h"

// Files.

String WorldFarView::get_tile_name(const TileID &p_tile) {
	return vformat("far_%d_%d_%d", p_tile.level, p_tile.coords.x, p_tile.coords.y);
}

bool WorldFarView::parse_tile_name(const String &p_name, TileID &r_tile) {
	const PackedStringArray parts = p_name.split("_");
	if (parts.size() != 4 || !parts[1].is_valid_int() || !parts[2].is_valid_int() || !parts[3].is_valid_int()) {
		return false;
	}
	const TileID tile = { (int)parts[1].to_int(), Vector2i(parts[2].to_int(), parts[3].to_int()) };
	if (tile.level < 0 || tile.level >= LEVELS || get_tile_name(tile) != p_name) {
		return false;
	}
	r_tile = tile;
	return true;
}

HashMap<WorldFarView::TileID, String> WorldFarView::find_tiles(const String &p_cells_directory) {
	HashMap<TileID, String> found;
	if (p_cells_directory.is_empty()) {
		return found;
	}
	const String directory = p_cells_directory.path_join(DIRECTORY);
	for (const String &file : ResourceLoader::list_directory(directory)) {
		TileID tile;
		if (file.has_extension("res") && parse_tile_name(file.get_basename(), tile)) {
			found[tile] = directory.path_join(file);
		}
	}
	return found;
}

Rect2 WorldFarView::get_tile_rect(const TileID &p_tile, real_t p_cell_size) {
	const real_t size = p_cell_size * (1 << p_tile.level);
	return Rect2(Vector2(p_tile.coords) * size, Vector2(size, size));
}

// Loading.

WorldFarView::Tile *WorldFarView::_want(const TileID &p_tile, real_t p_distance) {
	const String *path = paths.getptr(p_tile);
	if (!path) {
		return nullptr;
	}
	Tile *&tile = tiles[p_tile];
	if (!tile) {
		tile = memnew(Tile);
		tile->path = *path;
	}
	tile->wanted = true;
	tile->distance = p_distance;
	return tile;
}

// Returns whether anything has changed.
bool WorldFarView::_continue_loading() {
	bool changed = false;
	for (const KeyValue<TileID, Tile *> &E : tiles) {
		Tile *tile = E.value;
		if (tile->stage == STAGE_LOADING) {
			if (ResourceLoader::load_threaded_get_status(tile->path) != ResourceLoader::THREAD_LOAD_IN_PROGRESS) {
				tile->stage = STAGE_FILE_LOADED; // Taken one frame later. WorldStreamer3D explains why.
			}
		} else if (tile->stage == STAGE_FILE_LOADED) {
			tile->mesh = ResourceLoader::load_threaded_get(tile->path);
			tile->stage = tile->mesh.is_valid() ? STAGE_READY : STAGE_FAILED;
			changed = true;
		}
	}
	return changed;
}

void WorldFarView::_start_loading() {
	int loading = 0;
	for (const KeyValue<TileID, Tile *> &E : tiles) {
		loading += E.value->stage == STAGE_LOADING || E.value->stage == STAGE_FILE_LOADED;
	}
	for (; loading < MAX_LOADING; loading++) {
		// Large tiles fill the horizon quickly, so they go first.
		Tile *next = nullptr;
		int next_level = 0;
		for (const KeyValue<TileID, Tile *> &E : tiles) {
			Tile *tile = E.value;
			if (tile->stage == STAGE_QUEUED && (!next || E.key.level > next_level || (E.key.level == next_level && tile->distance < next->distance))) {
				next = tile;
				next_level = E.key.level;
			}
		}
		if (!next) {
			return;
		}
		next->stage = STAGE_LOADING;
		// Only this class uses the file, and it may have been baked again since.
		if (ResourceLoader::load_threaded_request(next->path, Mesh::get_class_static(), false, ResourceLoader::CACHE_MODE_IGNORE) != OK) {
			next->stage = STAGE_FAILED;
			dirty = true;
		}
	}
}

void WorldFarView::_free_tile(Tile *p_tile) {
	if (p_tile->stage == STAGE_LOADING || p_tile->stage == STAGE_FILE_LOADED) {
		ResourceLoader::load_threaded_get(p_tile->path); // Requests can't be canceled.
	}
	if (p_tile->instance.is_valid()) {
		RS::get_singleton()->free_rid(p_tile->instance);
	}
	memdelete(p_tile);
}

// Choosing tiles.

real_t WorldFarView::_get_distance(const TileID &p_tile, const Vector3 &p_position) const {
	const Rect2 rect = get_tile_rect(p_tile, settings.cell_size);
	const Vector2 position(p_position.x, p_position.z);
	return position.distance_to(position.clamp(rect.position, rect.get_end()));
}

// Returns whether the area of a tile could be drawn without a gap, at its own level.
bool WorldFarView::_is_usable(const TileID &p_tile, const Vector3 &p_position) {
	if (!paths.has(p_tile) || (p_tile.level == 0 && covered.has(p_tile)) || _get_distance(p_tile, p_position) > settings.view_distance) {
		return true;
	}
	const Tile *const *tile = tiles.getptr(p_tile);
	return tile && (*tile)->stage >= STAGE_READY;
}

void WorldFarView::_visit(const TileID &p_tile, const Vector3 &p_position) {
	const real_t distance = _get_distance(p_tile, p_position);
	if (distance > settings.view_distance) {
		return;
	}
	// Tiles that are split stay in memory. They can replace their children at any time, and there are few of them.
	Tile *tile = _want(p_tile, distance);
	if (!tile) {
		return;
	}
	const bool is_covered = covered.has(p_tile);
	if (p_tile.level == 0) {
		tile->shown = !is_covered;
		return;
	}

	// Loaded cells need small tiles around them, wherever they are.
	const real_t size = settings.cell_size * (1 << p_tile.level);
	const real_t split_distance = MAX(size * SPLIT_DISTANCE, settings.cells_distance);
	const bool wants_split = is_covered || distance < split_distance * (tile->split ? HYSTERESIS : (real_t)1.0);

	bool children_usable = true;
	if (wants_split || tile->split || distance < split_distance * PRELOAD) {
		for (int i = 0; i < 4; i++) {
			const TileID child = p_tile.get_child(i);
			const real_t child_distance = _get_distance(child, p_position);
			if (child_distance <= settings.view_distance) {
				_want(child, child_distance);
			}
			children_usable = children_usable && _is_usable(child, p_position);
		}
	} else {
		children_usable = false;
	}
	if (wants_split) {
		// A hole in the distance is better than a coarse tile on top of a loaded cell.
		tile->split = is_covered || children_usable || tile->stage < STAGE_READY;
	} else {
		tile->split = children_usable && tile->stage < STAGE_READY;
	}

	if (!tile->split) {
		tile->shown = true;
		return;
	}
	for (int i = 0; i < 4; i++) {
		_visit(p_tile.get_child(i), p_position);
	}
}

void WorldFarView::update(const Settings &p_settings, const LocalVector<Vector2i> *p_loaded_cells, const Vector3 &p_position, const Transform3D &p_transform, RID p_scenario) {
	if (settings.directory != p_settings.directory || settings.cell_size != p_settings.cell_size) {
		reload();
	}
	if (settings.view_distance != p_settings.view_distance || settings.cells_distance != p_settings.cells_distance) {
		dirty = true;
	}
	settings = p_settings;
	if (p_loaded_cells) {
		covered.clear();
		for (const Vector2i &cell : *p_loaded_cells) {
			TileID tile = { 0, cell };
			covered.insert(tile);
			while (tile.level < LEVELS - 1) {
				tile = tile.get_parent();
				covered.insert(tile);
			}
		}
		dirty = true;
	}
	if (settings.view_distance <= 0.0) {
		clear();
		return;
	}
	if (paths_dirty) {
		paths_dirty = false;
		paths = find_tiles(settings.directory);
		dirty = true;
	}
	if (_continue_loading()) {
		dirty = true;
	}
	if (!dirty && p_position.distance_to(last_position) < settings.cell_size / 32) {
		return;
	}
	dirty = false;
	last_position = p_position;

	for (const KeyValue<TileID, Tile *> &E : tiles) {
		E.value->wanted = false;
		E.value->shown = false;
	}
	for (const KeyValue<TileID, String> &E : paths) {
		if (E.key.level == LEVELS - 1) {
			_visit(E.key, p_position);
		}
	}

	RenderingServer *rs = RS::get_singleton();
	LocalVector<TileID> unneeded;
	for (const KeyValue<TileID, Tile *> &E : tiles) {
		Tile *tile = E.value;
		if (!tile->wanted && tile->stage != STAGE_LOADING && tile->stage != STAGE_FILE_LOADED) {
			unneeded.push_back(E.key);
			continue;
		}
		const bool shown = tile->shown && tile->mesh.is_valid();
		if (shown && !tile->instance.is_valid()) {
			if (material.is_null()) {
				material.instantiate();
				material->set_flag(BaseMaterial3D::FLAG_ALBEDO_FROM_VERTEX_COLOR, true);
				material->set_flag(BaseMaterial3D::FLAG_SRGB_VERTEX_COLOR, true);
				material->set_specular(0.0);
			}
			const Vector2 center = get_tile_rect(E.key, settings.cell_size).get_center();
			tile->instance = rs->instance_create2(tile->mesh->get_rid(), p_scenario);
			rs->instance_set_transform(tile->instance, p_transform.translated_local(Vector3(center.x, 0, center.y)));
			rs->instance_geometry_set_material_override(tile->instance, material->get_rid());
			rs->instance_geometry_set_cast_shadows_setting(tile->instance, RSE::SHADOW_CASTING_SETTING_OFF);
		} else if (!shown && tile->instance.is_valid()) {
			rs->free_rid(tile->instance);
			tile->instance = RID();
		}
	}
	for (const TileID &id : unneeded) {
		_free_tile(tiles[id]);
		tiles.erase(id);
	}
	_start_loading();
}

void WorldFarView::set_transform(const Transform3D &p_transform) {
	for (const KeyValue<TileID, Tile *> &E : tiles) {
		if (E.value->instance.is_valid()) {
			const Vector2 center = get_tile_rect(E.key, settings.cell_size).get_center();
			RS::get_singleton()->instance_set_transform(E.value->instance, p_transform.translated_local(Vector3(center.x, 0, center.y)));
		}
	}
}

// Keeps the meshes in memory.
void WorldFarView::hide() {
	for (const KeyValue<TileID, Tile *> &E : tiles) {
		if (E.value->instance.is_valid()) {
			RS::get_singleton()->free_rid(E.value->instance);
			E.value->instance = RID();
		}
	}
	dirty = true;
}

void WorldFarView::clear() {
	for (const KeyValue<TileID, Tile *> &E : tiles) {
		_free_tile(E.value);
	}
	tiles.clear();
	dirty = true;
}

void WorldFarView::reload() {
	clear();
	paths_dirty = true;
}

int WorldFarView::get_drawn_tile_count() const {
	int count = 0;
	for (const KeyValue<TileID, Tile *> &E : tiles) {
		count += E.value->instance.is_valid();
	}
	return count;
}

bool WorldFarView::is_loaded() const {
	if (dirty || paths_dirty) {
		return false;
	}
	for (const KeyValue<TileID, Tile *> &E : tiles) {
		if (E.value->stage < STAGE_READY) {
			return false;
		}
	}
	return true;
}

WorldFarView::~WorldFarView() {
	clear();
}
