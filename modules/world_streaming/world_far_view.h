/**************************************************************************/
/*  world_far_view.h                                                      */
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

#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "scene/resources/material.h"
#include "scene/resources/mesh.h"

// Draws the simplified tiles of a WorldStreamer3D that stand in for the cells that aren't loaded.
//
// Tiles form a quadtree. A tile of level 0 covers one cell, and one of level n covers 2^n × 2^n cells with
// about as many triangles. The distance to the camera decides which level is drawn, so the cost depends
// on the logarithm of the view distance, not on its square.
class WorldFarView {
public:
	static constexpr int LEVELS = 5;

	// The names of the files and of the metadata in them.
	static constexpr const char *DIRECTORY = "far_view";
	static constexpr const char *META_SOURCE = "far_view_source"; // Hash of everything the tile was made of.
	static constexpr const char *META_INDICES = "far_view_indices"; // Without the skirt.

	struct TileID {
		int level = 0;
		Vector2i coords;

		bool operator==(const TileID &p_other) const { return level == p_other.level && coords == p_other.coords; }
		uint32_t hash() const { return hash_murmur3_one_32(level, coords.hash()); }

		// Rounds down for negative coordinates, too.
		TileID get_parent() const { return { level + 1, Vector2i(coords.x >> 1, coords.y >> 1) }; }
		TileID get_child(int p_index) const { return { level - 1, Vector2i(coords.x * 2 + (p_index & 1), coords.y * 2 + (p_index >> 1)) }; }
	};

	struct Settings {
		String directory; // Of the cells.
		real_t cell_size = 0.0;
		real_t view_distance = 0.0;
		real_t cells_distance = 0.0; // How far loaded cells can reach from a target.
	};

	static String get_tile_name(const TileID &p_tile);
	static bool parse_tile_name(const String &p_name, TileID &r_tile);
	static HashMap<TileID, String> find_tiles(const String &p_cells_directory);
	static Rect2 get_tile_rect(const TileID &p_tile, real_t p_cell_size);

private:
	static constexpr int MAX_LOADING = 4;
	// A tile is replaced by its children when the camera is closer than this, in lengths of its sides.
	static constexpr real_t SPLIT_DISTANCE = 2.0;
	static constexpr real_t HYSTERESIS = 1.1;
	// The children are loaded in advance when the camera is within this factor of the split distance.
	static constexpr real_t PRELOAD = 1.25;

	enum Stage {
		STAGE_QUEUED,
		STAGE_LOADING,
		STAGE_FILE_LOADED,
		STAGE_READY,
		STAGE_FAILED,
	};

	struct Tile {
		Stage stage = STAGE_QUEUED;
		String path;
		real_t distance = 0.0;
		bool wanted = false;
		bool shown = false;
		bool split = false;
		Ref<Mesh> mesh;
		RID instance;
	};

	Settings settings;
	HashMap<TileID, String> paths;
	HashMap<TileID, Tile *> tiles;
	HashSet<TileID> covered; // Loaded cells and all tiles above them.
	Ref<StandardMaterial3D> material;
	bool paths_dirty = true;
	bool dirty = true;
	Vector3 last_position;

	Tile *_want(const TileID &p_tile, real_t p_distance);
	bool _is_usable(const TileID &p_tile, const Vector3 &p_position);
	real_t _get_distance(const TileID &p_tile, const Vector3 &p_position) const;
	void _visit(const TileID &p_tile, const Vector3 &p_position);
	bool _continue_loading();
	void _start_loading();
	static void _free_tile(Tile *p_tile);

public:
	// `p_position` is the camera, in the space of the streamer.
	void update(const Settings &p_settings, const LocalVector<Vector2i> *p_loaded_cells, const Vector3 &p_position, const Transform3D &p_transform, RID p_scenario);
	void set_transform(const Transform3D &p_transform);
	void clear();
	void reload();
	void hide();

	int get_drawn_tile_count() const;
	bool is_loaded() const;

	~WorldFarView();
};
