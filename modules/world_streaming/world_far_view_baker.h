/**************************************************************************/
/*  world_far_view_baker.h                                                */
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

#include "core/io/image.h"
#include "scene/3d/visual_instance_3d.h"

// Creates the tiles that WorldFarView draws.
//
// Tiles of level 0 are made from the scenes of the cells. All others are made from the four tiles below
// them. Only tiles whose sources have changed are made again.
class WorldFarViewBaker {
public:
	// Triangles with a color for each corner, in the space of the tile. Colors are linear.
	struct Geometry {
		LocalVector<Vector3> vertices;
		LocalVector<Color> colors;
		LocalVector<uint32_t> indices;

		void add(const Geometry &p_other, const Transform3D &p_transform, const Color &p_color = Color(1, 1, 1));
	};

private:
	static constexpr int VERSION = 1; // Raise this when the result changes, so that all tiles are made again.
	static constexpr int BORDER_STEPS = 32; // Points along each edge of a tile where the height is exact.
	static constexpr int BATCH_SIZE = 16;
	static constexpr int TEXTURE_SIZE = 512; // Larger textures are scaled down before they are sampled.

	struct TextureColors {
		Ref<Texture2D> texture; // Keeps the key valid.
		Ref<Image> image;
		Color average;
	};

	struct Surface {
		Ref<Mesh> mesh; // Keeps the key valid.
		Ref<Material> material;
		Geometry geometry;
	};

	struct SurfaceKey {
		uint64_t mesh = 0;
		uint64_t material = 0;
		int surface = 0;

		bool operator==(const SurfaceKey &p_other) const { return mesh == p_other.mesh && material == p_other.material && surface == p_other.surface; }
		uint32_t hash() const { return hash_murmur3_one_32(surface, hash_murmur3_one_64(mesh, hash_murmur3_one_64(material))); }
	};

	struct Job {
		WorldFarView::TileID tile;
		String source;
		Geometry geometry;
		Array arrays; // The result. Empty if there is nothing to see.
		int main_indices = 0;
	};

	String cells_directory;
	real_t cell_size = 0.0;
	real_t visible_from = 0.0;
	int max_triangles = 0;
	bool force = false;

	HashMap<WorldFarView::TileID, String> cells;
	HashMap<WorldFarView::TileID, String> old_tiles;
	HashMap<WorldFarView::TileID, String> hashes; // Of the tiles that exist, with this level's sources.
	HashMap<String, String> file_hashes;
	HashMap<uint64_t, TextureColors> textures;
	HashMap<SurfaceKey, Surface> surfaces;

	LocalVector<WorldFarView::TileID> queue; // Of the current level.
	uint32_t queue_position = 0;
	int level = 0;
	int steps_done = 0;
	int steps_total = 0;
	int baked_count = 0;
	Error error = OK;

	String _get_tile_path(const WorldFarView::TileID &p_tile) const;
	void _get_files(const String &p_path, HashSet<String> &r_files) const;
	String _get_cell_source(const String &p_path);
	String _get_parent_source(const WorldFarView::TileID &p_tile) const;
	static String _get_saved_source(const String &p_path);

	const TextureColors *_get_texture(const Ref<Texture2D> &p_texture);
	const Geometry &_get_surface(const Ref<Mesh> &p_mesh, int p_surface, const Ref<Material> &p_material);
	void _add_mesh(const Ref<Mesh> &p_mesh, const Transform3D &p_transform, const GeometryInstance3D *p_node, const Color &p_color, Geometry &r_geometry);
	void _add_nodes(const Node *p_node, const Transform3D &p_transform, Geometry &r_geometry);
	bool _add_cell(const String &p_path, Geometry &r_geometry);
	bool _add_children(const WorldFarView::TileID &p_tile, Geometry &r_geometry);

	static void _subdivide(const Geometry &p_source, real_t p_length, Geometry &r_result);
	static void _cluster(const Geometry &p_source, real_t p_size, real_t p_cluster_size, Geometry &r_result);
	static void _split_borders(Geometry &r_geometry, real_t p_size, const LocalVector<real_t> *p_points);
	static void _fit_borders(const Geometry &p_source, real_t p_size, int p_steps, real_t p_cluster_size, Geometry &r_result);
	void _process_job(uint32_t p_index, Job *p_jobs);
	void _finish_job(Job &p_job);
	void _start_level();

public:
	// Makes geometry with at most `p_max_triangles` that looks like the source from afar. Areas keep their
	// average color when their details are lost. Returns the size of the lost details.
	static real_t simplify(const Geometry &p_source, real_t p_size, int p_max_triangles, Geometry &r_result);
	static int get_border_steps(int p_max_triangles);
	// Hangs a strip from the edges of the tile, which hides the gaps to tiles of another level.
	static void add_skirt(Geometry &r_geometry, real_t p_size, real_t p_depth);
	static void get_normals(const Geometry &p_geometry, LocalVector<Vector3> &r_normals);

	Error start(const String &p_cells_directory, const HashMap<Vector2i, String> &p_cells, real_t p_cell_size, real_t p_visible_from, int p_max_triangles, bool p_force);
	// Bakes some tiles. Returns whether there are more. All files are valid between steps.
	bool step();

	int get_steps_done() const { return steps_done; }
	int get_steps_total() const { return steps_total; }
	int get_baked_count() const { return baked_count; }
	Error get_error() const { return error; }
};
