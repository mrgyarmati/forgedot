/**************************************************************************/
/*  test_world_far_view.h                                                 */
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

#include "../world_far_view_baker.h"
#include "../world_streamer_3d.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/os/os.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/multimesh_instance_3d.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/resources/3d/primitive_meshes.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/multimesh.h"
#include "scene/resources/packed_scene.h"
#include "tests/test_macros.h"
#include "tests/test_utils.h"

namespace TestWorldFarView {

using Geometry = WorldFarViewBaker::Geometry;

// A square of ground with `p_steps` × `p_steps` quads.
static Geometry make_ground(real_t p_size, int p_steps, const Color &p_color, real_t (*p_height)(real_t, real_t)) {
	Geometry geometry;
	for (int i = 0; i <= p_steps; i++) {
		for (int j = 0; j <= p_steps; j++) {
			const real_t x = p_size * j / p_steps - p_size / 2;
			const real_t z = p_size * i / p_steps - p_size / 2;
			geometry.vertices.push_back(Vector3(x, p_height(x, z), z));
			geometry.colors.push_back(p_color);
		}
	}
	for (int i = 0; i < p_steps; i++) {
		for (int j = 0; j < p_steps; j++) {
			const uint32_t a = i * (p_steps + 1) + j;
			for (const uint32_t index : { a, a + 1, a + p_steps + 1, a + 1, a + p_steps + 2, a + p_steps + 1 }) {
				geometry.indices.push_back(index);
			}
		}
	}
	return geometry;
}

static real_t flat(real_t p_x, real_t p_z) {
	return 0.0;
}

static real_t hills(real_t p_x, real_t p_z) {
	return Math::sin(p_x * 0.05) * Math::cos(p_z * 0.04) * 20.0;
}

static real_t cliffs(real_t p_x, real_t p_z) {
	return Math::sin(p_x * 0.11 + p_z * 0.03) * Math::cos(p_z * 0.09) * 60.0;
}

// Looks down at 1,600 points, and counts those without ground and those where its back is seen.
static int count_holes(const Geometry &p_geometry, real_t p_size) {
	static constexpr int STEPS = 40;
	int holes = 0;
	for (int i = 0; i < STEPS * STEPS; i++) {
		const Vector2 point = (Vector2(i % STEPS, i / STEPS) + Vector2(0.47, 0.53)) * p_size / STEPS - Vector2(p_size, p_size) / 2;
		real_t highest = -Math::INF;
		bool faces_up = false;
		for (uint32_t j = 0; j < p_geometry.indices.size(); j += 3) {
			const Vector3 &a = p_geometry.vertices[p_geometry.indices[j]];
			const Vector3 &b = p_geometry.vertices[p_geometry.indices[j + 1]];
			const Vector3 &c = p_geometry.vertices[p_geometry.indices[j + 2]];
			const Vector2 flat_a(a.x, a.z);
			const Vector2 to_b = Vector2(b.x, b.z) - flat_a;
			const Vector2 to_c = Vector2(c.x, c.z) - flat_a;
			const real_t area = to_b.cross(to_c);
			if (Math::is_zero_approx(area)) {
				continue;
			}
			const real_t u = (point - flat_a).cross(to_c) / area;
			const real_t v = to_b.cross(point - flat_a) / area;
			const real_t height = a.y + (b.y - a.y) * u + (c.y - a.y) * v;
			if (u >= 0 && v >= 0 && u + v <= 1 && height > highest) {
				highest = height;
				faces_up = (c - a).cross(b - a).y > 0;
			}
		}
		holes += !faces_up;
	}
	return holes;
}

static Ref<StandardMaterial3D> make_material(const Color &p_color) {
	Ref<StandardMaterial3D> material;
	material.instantiate();
	material->set_albedo(p_color);
	return material;
}

static MeshInstance3D *add_box(Node *p_root, const Vector3 &p_size, const Vector3 &p_position, const Ref<Material> &p_material) {
	Ref<BoxMesh> mesh;
	mesh.instantiate();
	mesh->set_size(p_size);
	mesh->set_material(p_material);
	MeshInstance3D *instance = memnew(MeshInstance3D);
	instance->set_mesh(mesh);
	instance->set_position(p_position);
	p_root->add_child(instance);
	instance->set_owner(p_root);
	return instance;
}

static void save_cell(const String &p_directory, const Vector2i &p_cell, Node3D *p_root) {
	Ref<PackedScene> scene;
	scene.instantiate();
	REQUIRE(scene->pack(p_root) == OK);
	REQUIRE(ResourceSaver::save(scene, p_directory.path_join(WorldStreamer3D::get_cell_name(p_cell) + ".tscn")) == OK);
	memdelete(p_root);
}

static void save_box_cell(const String &p_directory, const Vector2i &p_cell, const Color &p_color) {
	Node3D *root = memnew(Node3D);
	add_box(root, Vector3(100, 10, 100), Vector3(), make_material(p_color));
	save_cell(p_directory, p_cell, root);
}

static String make_directory(const String &p_name) {
	const String directory = TestUtils::get_temp_path(p_name);
	DirAccess::make_dir_recursive_absolute(directory);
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

static String get_tile_path(const String &p_directory, const WorldFarView::TileID &p_tile) {
	return p_directory.path_join(WorldFarView::DIRECTORY).path_join(WorldFarView::get_tile_name(p_tile) + ".res");
}

static Ref<Mesh> load_tile(const String &p_directory, const WorldFarView::TileID &p_tile) {
	return ResourceLoader::load(get_tile_path(p_directory, p_tile), "Mesh", ResourceLoader::CACHE_MODE_IGNORE);
}

static Color get_first_color(const Ref<Mesh> &p_mesh) {
	const PackedColorArray colors = p_mesh->surface_get_arrays(0)[Mesh::ARRAY_COLOR];
	return colors[0];
}

static bool is_similar(const Color &p_a, const Color &p_b) {
	return Math::abs(p_a.r - p_b.r) < 0.02 && Math::abs(p_a.g - p_b.g) < 0.02 && Math::abs(p_a.b - p_b.b) < 0.02;
}

// Processes frames until nothing has changed for a while. Files are loaded in the background.
static void settle(WorldStreamer3D *p_streamer) {
	const uint64_t quiet_time = 200;
	const uint64_t start = OS::get_singleton()->get_ticks_msec();
	uint64_t last_change = start;
	int previous = -1;
	while (OS::get_singleton()->get_ticks_msec() - last_change < quiet_time && OS::get_singleton()->get_ticks_msec() - start < 20000) {
		SceneTree::get_singleton()->process(0.01);
		OS::get_singleton()->delay_usec(500);
		const int state = p_streamer->get_far_view_tile_count() * 1000 + p_streamer->get_loaded_cells().size();
		if (state != previous) {
			previous = state;
			last_change = OS::get_singleton()->get_ticks_msec();
		}
	}
}

TEST_CASE("[WorldFarView] Tile names and areas") {
	WorldFarView::TileID tile;
	const WorldFarView::TileID expected = { 2, Vector2i(-3, 4) };
	CHECK(WorldFarView::get_tile_name(expected) == "far_2_-3_4");
	CHECK(WorldFarView::parse_tile_name("far_2_-3_4", tile));
	CHECK(tile == expected);
	for (const String name : { "", "far_1_2", "far_9_1_1", "far_-1_1_1", "far_1_01_1", "cell_1_1_1", "far_1_a_1" }) {
		CHECK_FALSE_MESSAGE(WorldFarView::parse_tile_name(name, tile), name);
	}
	CHECK(expected.get_parent() == WorldFarView::TileID({ 3, Vector2i(-2, 2) }));
	for (int i = 0; i < 4; i++) {
		CHECK(expected.get_child(i).get_parent() == expected);
		CHECK(WorldFarView::get_tile_rect(expected, 100).encloses(WorldFarView::get_tile_rect(expected.get_child(i), 100)));
	}
	CHECK(WorldFarView::get_tile_rect(expected, 100) == Rect2(-1200, 1600, 400, 400));
}

TEST_CASE("[WorldFarView] Simplifying ground") {
	Geometry result;
	SUBCASE("Flat ground needs few triangles") {
		WorldFarViewBaker::simplify(make_ground(256, 64, Color(0.2, 0.4, 0.1), flat), 256, 4096, result);
		CHECK(result.indices.size() >= 6);
		CHECK(result.indices.size() < 200 * 3);
		AABB aabb(result.vertices[0], Vector3());
		for (const Vector3 &vertex : result.vertices) {
			aabb.expand_to(vertex);
		}
		CHECK_MESSAGE(aabb.is_equal_approx(AABB(Vector3(-128, 0, -128), Vector3(256, 0, 256))), "The edges should stay where they are, or there would be gaps between tiles.");
		CHECK(is_similar(result.colors[0], Color(0.2, 0.4, 0.1)));
		LocalVector<Vector3> normals;
		WorldFarViewBaker::get_normals(result, normals);
		CHECK_MESSAGE(normals[0].is_equal_approx(Vector3(0, 1, 0)), "Triangles should still face up.");
	}
	SUBCASE("The number of triangles is limited") {
		const Geometry source = make_ground(256, 100, Color(1, 1, 1), hills);
		const real_t fine = WorldFarViewBaker::simplify(source, 256, 4096, result);
		CHECK(result.indices.size() <= 4096 * 3);
		const uint32_t fine_indices = result.indices.size();
		const real_t coarse = WorldFarViewBaker::simplify(source, 256, 300, result);
		CHECK(result.indices.size() <= 300 * 3);
		CHECK(result.indices.size() > 0);
		CHECK(result.indices.size() < fine_indices);
		CHECK(coarse > fine);
		// The hills are still there.
		real_t highest = 0;
		for (const Vector3 &vertex : result.vertices) {
			highest = MAX(highest, vertex.y);
		}
		CHECK(highest > 12);
	}
	SUBCASE("Steep ground has no holes") {
		const Geometry source = make_ground(256, 64, Color(1, 1, 1), cliffs);
		for (const int max_triangles : { 4000, 1000, 300 }) {
			WorldFarViewBaker::simplify(source, 256, max_triangles, result);
			// A few folds remain where the ground is almost vertical.
			CHECK_MESSAGE(count_holes(result, 256) <= 16, vformat("%d triangles", max_triangles));
		}
	}
	SUBCASE("Tiles with different details fit together") {
		const Geometry source = make_ground(256, 64, Color(1, 1, 1), cliffs);
		Geometry detailed = source;
		detailed.add(make_ground(100, 100, Color(1, 1, 1), hills), Transform3D(Basis(), Vector3(0, 70, 0))); // Something above the ground.
		Geometry other;
		CHECK(WorldFarViewBaker::simplify(source, 256, 2048, result) < WorldFarViewBaker::simplify(detailed, 256, 2048, other));
		// Compare the lines on the edges, because the vertices can differ.
		const auto get_height = [](const Geometry &p_geometry, real_t p_z) {
			for (uint32_t i = 0; i < p_geometry.indices.size(); i++) {
				const Vector3 &from = p_geometry.vertices[p_geometry.indices[i]];
				const Vector3 &to = p_geometry.vertices[p_geometry.indices[i % 3 == 2 ? i - 2 : i + 1]];
				if (Math::is_equal_approx(from.x, 128) && Math::is_equal_approx(to.x, 128) && MIN(from.z, to.z) <= p_z && MAX(from.z, to.z) > p_z) {
					return Math::lerp(from.y, to.y, (p_z - from.z) / (to.z - from.z));
				}
			}
			return (real_t)Math::NaN;
		};
		int gaps = 0;
		for (int i = 0; i < 100; i++) {
			const real_t z = i * 2.5 - 124;
			gaps += !(Math::abs(get_height(result, z) - get_height(other, z)) < 0.01); // Also counts NaN.
		}
		CHECK(gaps == 0);
	}
	SUBCASE("The skirt hangs from all four edges and faces outward") {
		WorldFarViewBaker::simplify(make_ground(256, 64, Color(1, 1, 1), flat), 256, 4096, result);
		const uint32_t first = result.indices.size();
		WorldFarViewBaker::add_skirt(result, 256, 10);
		REQUIRE(result.indices.size() >= first + 4 * 6);
		bool outward = true;
		real_t length = 0;
		for (uint32_t i = first; i < result.indices.size(); i += 3) {
			const Vector3 &a = result.vertices[result.indices[i]];
			const Vector3 &b = result.vertices[result.indices[i + 1]];
			const Vector3 &c = result.vertices[result.indices[i + 2]];
			const Vector3 normal = (c - a).cross(b - a);
			outward = outward && normal.dot(Vector3(a.x, 0, a.z)) > 0;
			length += normal.length() / 2 / 10;
		}
		CHECK(outward);
		CHECK(length == doctest::Approx(4 * 256));
	}
}

TEST_CASE("[WorldFarView] Lost details keep their color") {
	// Red boxes that are far too small for the limit, on green ground.
	Geometry source = make_ground(256, 16, Color(0, 1, 0), flat);
	Geometry box;
	for (const Vector3 &vertex : { Vector3(0, 0, 0), Vector3(2, 0, 0), Vector3(0, 4, 0), Vector3(0, 0, 2) }) {
		box.vertices.push_back(vertex);
		box.colors.push_back(Color(1, 0, 0));
	}
	for (const uint32_t index : { 0, 2, 1, 0, 3, 2, 1, 2, 3 }) {
		box.indices.push_back(index);
	}
	for (int i = 0; i < 60; i++) {
		for (int j = 0; j < 60; j++) {
			source.add(box, Transform3D(Basis(), Vector3(i * 4 - 120, 0, j * 4 - 120)));
		}
	}
	Geometry result;
	WorldFarViewBaker::simplify(source, 256, 200, result);
	REQUIRE(result.indices.size() > 0);
	CHECK(result.indices.size() <= 200 * 3);
	real_t red = 0;
	for (const Color &color : result.colors) {
		red += color.r;
	}
	CHECK(red / result.colors.size() > 0.2);
}

TEST_CASE("[SceneTree][WorldFarView] What is baked") {
	const String directory = make_directory("far_view_content");
	Node3D *root = memnew(Node3D);
	Color expected;

	SUBCASE("Plain material") {
		expected = Color(0.8, 0.3, 0.1);
		add_box(root, Vector3(50, 50, 50), Vector3(), make_material(expected));
	}
	SUBCASE("Override on the node") {
		expected = Color(0.1, 0.3, 0.9);
		add_box(root, Vector3(50, 50, 50), Vector3(), make_material(Color(1, 1, 1)))->set_material_override(make_material(expected));
	}
	SUBCASE("Texture with a palette") {
		expected = Color(0, 0.6, 0);
		const Ref<Image> image = Image::create_empty(8, 8, false, Image::FORMAT_RGB8);
		image->fill(Color(1, 0, 0));
		image->fill_rect(Rect2i(4, 0, 4, 8), expected);
		const Ref<StandardMaterial3D> material = make_material(Color(1, 1, 1));
		material->set_texture(BaseMaterial3D::TEXTURE_ALBEDO, ImageTexture::create_from_image(image));
		material->set_uv1_scale(Vector3(0, 0, 0));
		material->set_uv1_offset(Vector3(0.75, 0.5, 0));
		add_box(root, Vector3(50, 50, 50), Vector3(), material);
	}
	SUBCASE("Shader with a color as metadata") {
		expected = Color(0.4, 0.5, 0.6);
		Ref<ShaderMaterial> material;
		material.instantiate();
		material->set_meta("far_view_color", expected);
		add_box(root, Vector3(50, 50, 50), Vector3(), material);
	}
	SUBCASE("MultiMesh with colors") {
		expected = Color(0.5, 0.2, 0.7);
		const Ref<StandardMaterial3D> material = make_material(Color(1, 1, 1));
		material->set_flag(BaseMaterial3D::FLAG_ALBEDO_FROM_VERTEX_COLOR, true);
		material->set_flag(BaseMaterial3D::FLAG_SRGB_VERTEX_COLOR, true);
		Ref<BoxMesh> mesh;
		mesh.instantiate();
		mesh->set_size(Vector3(50, 50, 50));
		mesh->set_material(material);
		Ref<MultiMesh> multimesh;
		multimesh.instantiate();
		multimesh->set_transform_format(MultiMesh::TRANSFORM_3D);
		multimesh->set_use_colors(true);
		multimesh->set_mesh(mesh);
		multimesh->set_instance_count(1);
		multimesh->set_buffer({ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, expected.r, expected.g, expected.b, 1 });
		MultiMeshInstance3D *instance = memnew(MultiMeshInstance3D);
		instance->set_multimesh(multimesh);
		root->add_child(instance);
		instance->set_owner(root);
	}

	// None of these should be there.
	add_box(root, Vector3(1, 90, 1), Vector3(40, 0, 40), make_material(Color(1, 1, 1)))->set_visible(false);
	add_box(root, Vector3(1, 90, 1), Vector3(40, 0, 40), make_material(Color(1, 1, 1)))->set_visibility_range_end(40);
	const Ref<StandardMaterial3D> glass = make_material(Color(1, 1, 1, 0.2));
	glass->set_transparency(BaseMaterial3D::TRANSPARENCY_ALPHA);
	add_box(root, Vector3(1, 90, 1), Vector3(40, 0, 40), glass);

	save_cell(directory, Vector2i(0, 0), root);
	WorldStreamer3D *streamer = make_streamer(directory);
	CHECK(streamer->bake_far_view() == OK);
	const Ref<Mesh> tile = load_tile(directory, { 0, Vector2i(0, 0) });
	REQUIRE(tile.is_valid());
	CHECK(is_similar(get_first_color(tile), expected));
	CHECK(tile->get_aabb().size.is_equal_approx(Vector3(50, 50, 50)));
	memdelete(streamer);
	DirAccess::remove_absolute(directory.path_join("cell_0_0.tscn"));
}

TEST_CASE("[SceneTree][WorldFarView] Large tiles have no holes") {
	const String directory = make_directory("far_view_holes");
	for (int i = 0; i < 16; i++) {
		// Neighbors have the same ground at their common edge.
		static Vector3 offset;
		const Vector2i cell(i % 4, i / 4);
		offset = Vector3(cell.x * 100 + 50, 0, cell.y * 100 + 50);
		const Geometry ground = make_ground(100, 25, Color(0.5, 0.5, 0.5), [](real_t p_x, real_t p_z) { return cliffs(p_x + offset.x, p_z + offset.z); });
		PackedVector3Array vertices;
		PackedInt32Array indices;
		for (const Vector3 &vertex : ground.vertices) {
			vertices.push_back(vertex);
		}
		for (const uint32_t index : ground.indices) {
			indices.push_back(index);
		}
		Array arrays;
		arrays.resize(Mesh::ARRAY_MAX);
		arrays[Mesh::ARRAY_VERTEX] = vertices;
		arrays[Mesh::ARRAY_INDEX] = indices;
		Ref<ArrayMesh> mesh;
		mesh.instantiate();
		mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
		Node3D *root = memnew(Node3D);
		MeshInstance3D *instance = memnew(MeshInstance3D);
		instance->set_mesh(mesh);
		root->add_child(instance);
		instance->set_owner(root);
		save_cell(directory, cell, root);
	}
	WorldStreamer3D *streamer = make_streamer(directory);
	streamer->set_far_view_max_triangles(1000);
	REQUIRE(streamer->bake_far_view() == OK);
	for (int level = 1; level <= 2; level++) {
		const Ref<Mesh> tile = load_tile(directory, { level, Vector2i(0, 0) });
		REQUIRE(tile.is_valid());
		const Array arrays = tile->surface_get_arrays(0);
		Geometry geometry;
		for (const Vector3 &vertex : (PackedVector3Array)arrays[Mesh::ARRAY_VERTEX]) {
			geometry.vertices.push_back(vertex);
		}
		for (const int index : (PackedInt32Array)arrays[Mesh::ARRAY_INDEX]) {
			geometry.indices.push_back(index);
		}
		CHECK_MESSAGE(count_holes(geometry, 100 << level) <= 8, vformat("Level %d", level));
	}
	memdelete(streamer);
}

TEST_CASE("[SceneTree][WorldFarView] Only changes are baked again") {
	const String directory = make_directory("far_view_changes");
	save_box_cell(directory, Vector2i(0, 0), Color(1, 0, 0));
	save_box_cell(directory, Vector2i(1, 0), Color(0, 1, 0));
	save_box_cell(directory, Vector2i(-1, 0), Color(0, 0, 1));
	WorldStreamer3D *streamer = make_streamer(directory);

	const auto bake = [&](bool p_force = false) {
		WorldFarViewBaker baker;
		REQUIRE(streamer->start_far_view_baker(baker, p_force) == OK);
		while (baker.step()) {
		}
		CHECK(baker.get_error() == OK);
		return baker.get_baked_count();
	};
	// Three cells, and four levels above on both sides of the origin.
	CHECK(bake() == 3 + 4 * 2);
	CHECK(bake() == 0);
	CHECK(bake(true) == 3 + 4 * 2);

	save_box_cell(directory, Vector2i(1, 0), Color(1, 1, 0));
	CHECK(bake() == 1 + 4);
	CHECK(is_similar(get_first_color(load_tile(directory, { 0, Vector2i(1, 0) })), Color(1, 1, 0)));

	DirAccess::remove_absolute(directory.path_join("cell_-1_0.tscn"));
	CHECK(bake() == 0);
	CHECK_FALSE(FileAccess::exists(get_tile_path(directory, { 0, Vector2i(-1, 0) })));
	CHECK_FALSE(FileAccess::exists(get_tile_path(directory, { 4, Vector2i(-1, 0) })));
	CHECK(FileAccess::exists(get_tile_path(directory, { 4, Vector2i(0, 0) })));

	streamer->set_far_view_max_triangles(100);
	CHECK_MESSAGE(bake() == 2 + 4, "Other settings should bake everything again.");
	memdelete(streamer);
}

TEST_CASE("[SceneTree][WorldFarView] Tiles take the place of cells that aren't loaded") {
	const String directory = make_directory("far_view_drawing");
	for (int x = 0; x < 8; x++) {
		save_box_cell(directory, Vector2i(x, 0), Color(1, 1, 1));
	}
	WorldStreamer3D *streamer = make_streamer(directory);
	REQUIRE(streamer->bake_far_view() == OK);
	Camera3D *camera = memnew(Camera3D);
	SceneTree::get_singleton()->get_root()->add_child(camera);
	camera->make_current();

	SUBCASE("Without loaded cells") {
		CHECK_FALSE(streamer->is_far_view_loaded());
		// The first cells one by one, up to 200 m × 2. Then larger tiles.
		camera->set_position(Vector3(50, 0, 50));
		settle(streamer);
		CHECK(streamer->get_far_view_tile_count() > 1);
		CHECK(streamer->get_far_view_tile_count() < 8);
		CHECK(streamer->is_far_view_loaded());
		// Nothing may change while the camera stands still.
		const int count = streamer->get_far_view_tile_count();
		bool steady = true;
		for (int i = 0; i < 200; i++) {
			SceneTree::get_singleton()->process(0.01);
			OS::get_singleton()->delay_usec(200);
			steady = steady && streamer->get_far_view_tile_count() == count;
		}
		CHECK(steady);
		camera->set_position(Vector3(-3500, 0, 50));
		settle(streamer);
		CHECK(streamer->get_far_view_tile_count() == 1);
		streamer->set_far_view_distance(3000);
		settle(streamer);
		CHECK(streamer->get_far_view_tile_count() == 0);
	}

	SUBCASE("With loaded cells") {
		camera->set_position(Vector3(50, 0, 50));
		settle(streamer);
		const int before = streamer->get_far_view_tile_count();
		streamer->add_target(camera);
		settle(streamer);
		// Cells 0 and 1 are loaded. Their neighbors in other rows have no file and no tile.
		CHECK(streamer->is_cell_loaded(Vector2i(0, 0)));
		CHECK(streamer->is_cell_loaded(Vector2i(1, 0)));
		CHECK(streamer->get_far_view_tile_count() == before - 2);
		// Every cell is shown exactly once at any time, either itself or as a tile.
		streamer->remove_target(camera);
		settle(streamer);
		CHECK(streamer->get_loaded_cells().is_empty());
		CHECK(streamer->get_far_view_tile_count() == before);
	}

	SUBCASE("Hidden or turned off") {
		camera->set_position(Vector3(50, 0, 50));
		settle(streamer);
		streamer->hide();
		settle(streamer);
		CHECK(streamer->get_far_view_tile_count() == 0);
		streamer->show();
		settle(streamer);
		CHECK(streamer->get_far_view_tile_count() > 0);
		streamer->set_far_view_distance(0);
		settle(streamer);
		CHECK(streamer->get_far_view_tile_count() == 0);
	}

	SUBCASE("Deleting the streamer at any moment") {
		for (int frames = 0; frames < 20; frames++) {
			WorldStreamer3D *other = make_streamer(directory);
			for (int i = 0; i < frames; i++) {
				SceneTree::get_singleton()->process(0.01);
				OS::get_singleton()->delay_usec(100);
			}
			memdelete(other);
		}
	}

	memdelete(streamer);
	memdelete(camera);
}

} // namespace TestWorldFarView
