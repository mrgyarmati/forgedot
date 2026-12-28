/**************************************************************************/
/*  world_far_view_baker.cpp                                              */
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

#include "world_far_view_baker.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/io/resource_uid.h"
#include "core/object/worker_thread_pool.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/multimesh_instance_3d.h"
#include "scene/resources/multimesh.h"
#include "scene/resources/packed_scene.h"
#include "scene/resources/surface_tool.h"

using TileID = WorldFarView::TileID;

// Sources. Every tile remembers a hash of what it was made of.

String WorldFarViewBaker::_get_tile_path(const TileID &p_tile) const {
	return cells_directory.path_join(WorldFarView::DIRECTORY).path_join(WorldFarView::get_tile_name(p_tile) + ".res");
}

void WorldFarViewBaker::_get_files(const String &p_path, HashSet<String> &r_files) const {
	const String extension = p_path.get_extension().to_lower();
	if (r_files.has(p_path) || extension == "gd" || extension == "cs" || !FileAccess::exists(p_path)) {
		return; // Scripts don't run while baking, so they don't matter.
	}
	r_files.insert(p_path);
	List<String> dependencies;
	ResourceLoader::get_dependencies(p_path, &dependencies);
	for (const String &dependency : dependencies) {
		// Either a path, or "uid://…::type::path".
		String path = dependency.get_slice("::", 0);
		if (path.begins_with("uid://")) {
			const ResourceUID::ID id = ResourceUID::get_singleton()->text_to_id(path);
			path = ResourceUID::get_singleton()->has_id(id) ? ResourceUID::get_singleton()->get_id_path(id) : dependency.get_slice("::", 2);
		}
		_get_files(path, r_files);
	}
}

String WorldFarViewBaker::_get_cell_source(const String &p_path) {
	HashSet<String> files;
	_get_files(p_path, files);
	PackedStringArray lines;
	for (const String &file : files) {
		String *hash = file_hashes.getptr(file);
		if (!hash) {
			// Import settings can change the result, too.
			const String import = file + ".import";
			hash = &file_hashes.insert(file, FileAccess::get_md5(file) + (FileAccess::exists(import) ? FileAccess::get_md5(import) : String()))->value;
		}
		lines.push_back(file + " " + *hash);
	}
	lines.sort();
	lines.push_back(vformat("%d %s %d %s", VERSION, String::num(cell_size), max_triangles, String::num(visible_from)));
	return String("\n").join(lines).md5_text();
}

String WorldFarViewBaker::_get_parent_source(const TileID &p_tile) const {
	String text;
	for (int i = 0; i < 4; i++) {
		const String *hash = hashes.getptr(p_tile.get_child(i));
		text += (hash ? *hash : String()) + "\n";
	}
	return text.md5_text();
}

String WorldFarViewBaker::_get_saved_source(const String &p_path) {
	const Ref<Resource> resource = ResourceLoader::load(p_path, Mesh::get_class_static(), ResourceLoader::CACHE_MODE_IGNORE);
	return resource.is_valid() ? String(resource->get_meta(WorldFarView::META_SOURCE, String())) : String();
}

// Colors. A material becomes one color per vertex.

const WorldFarViewBaker::TextureColors *WorldFarViewBaker::_get_texture(const Ref<Texture2D> &p_texture) {
	if (p_texture.is_null()) {
		return nullptr;
	}
	const uint64_t key = p_texture->get_instance_id();
	const TextureColors *existing = textures.getptr(key);
	if (existing) {
		return existing;
	}
	TextureColors colors;
	colors.texture = p_texture;
	colors.average = Color(1, 1, 1);
	Ref<Image> image = p_texture->get_image();
	if (image.is_valid() && !image->is_empty()) {
		image = image->duplicate();
		if (!image->is_compressed() || image->decompress() == OK) {
			image->clear_mipmaps();
			if (image->get_width() > TEXTURE_SIZE || image->get_height() > TEXTURE_SIZE) {
				image->resize(MIN(image->get_width(), TEXTURE_SIZE), MIN(image->get_height(), TEXTURE_SIZE), Image::INTERPOLATE_TRILINEAR);
				image->clear_mipmaps();
			}
			image->convert(Image::FORMAT_RGBA8);
			// Transparent pixels, such as those around leaves, don't count.
			Color sum(0, 0, 0, 0);
			for (int y = 0; y < image->get_height(); y++) {
				for (int x = 0; x < image->get_width(); x++) {
					const Color pixel = image->get_pixel(x, y);
					const Color linear = pixel.srgb_to_linear();
					sum += Color(linear.r * pixel.a, linear.g * pixel.a, linear.b * pixel.a, pixel.a);
				}
			}
			if (sum.a > 0.0f) {
				colors.average = Color(sum.r / sum.a, sum.g / sum.a, sum.b / sum.a);
			}
			colors.image = image;
		}
	}
	return &textures.insert(key, colors)->value;
}

// The average color of a texture within a triangle.
static Color sample_triangle(const Ref<Image> &p_image, const Color &p_average, const Vector2 *p_uvs) {
	const Vector2 low = p_uvs[0].min(p_uvs[1]).min(p_uvs[2]);
	const Vector2 high = p_uvs[0].max(p_uvs[1]).max(p_uvs[2]);
	const Vector2 extent = high - low;
	if (p_image.is_null() || !low.is_finite() || !high.is_finite() || extent.x >= 1.0 || extent.y >= 1.0) {
		return p_average;
	}
	static constexpr int STEPS = 4;
	Color sum(0, 0, 0, 0);
	for (int i = 0; i < STEPS; i++) {
		for (int j = 0; j < STEPS - i; j++) {
			const real_t u = (i + (real_t)(1.0 / 3.0)) / STEPS;
			const real_t v = (j + (real_t)(1.0 / 3.0)) / STEPS;
			const Vector2 uv = p_uvs[0] + (p_uvs[1] - p_uvs[0]) * u + (p_uvs[2] - p_uvs[0]) * v;
			const int x = CLAMP((int)(Math::fposmod(uv.x, (real_t)1.0) * p_image->get_width()), 0, p_image->get_width() - 1);
			const int y = CLAMP((int)(Math::fposmod(uv.y, (real_t)1.0) * p_image->get_height()), 0, p_image->get_height() - 1);
			const Color pixel = p_image->get_pixel(x, y);
			const Color linear = pixel.srgb_to_linear();
			sum += Color(linear.r * pixel.a, linear.g * pixel.a, linear.b * pixel.a, pixel.a);
		}
	}
	return sum.a > 0.0f ? Color(sum.r / sum.a, sum.g / sum.a, sum.b / sum.a) : p_average;
}

static constexpr const char *META_COLOR = "far_view_color";

// Whether a material multiplies its color with those of vertices and instances.
static bool has_vertex_colors(const Ref<Material> &p_material) {
	const Ref<BaseMaterial3D> material = p_material;
	// Nobody knows what a shader does. Colors are the best guess, unless the material says otherwise.
	return p_material.is_valid() && !p_material->has_meta(META_COLOR) && (material.is_null() || material->get_flag(BaseMaterial3D::FLAG_ALBEDO_FROM_VERTEX_COLOR));
}

static bool has_srgb_vertex_colors(const Ref<Material> &p_material) {
	const Ref<BaseMaterial3D> material = p_material;
	return material.is_valid() && material->get_flag(BaseMaterial3D::FLAG_SRGB_VERTEX_COLOR);
}

const WorldFarViewBaker::Geometry &WorldFarViewBaker::_get_surface(const Ref<Mesh> &p_mesh, int p_surface, const Ref<Material> &p_material) {
	const SurfaceKey key = { p_mesh->get_instance_id(), p_material.is_valid() ? (uint64_t)p_material->get_instance_id() : 0, p_surface };
	const Surface *existing = surfaces.getptr(key);
	if (existing) {
		return existing->geometry;
	}
	Surface &surface = surfaces[key];
	surface.mesh = p_mesh;
	surface.material = p_material;
	Geometry &geometry = surface.geometry;
	if (p_mesh->surface_get_primitive_type(p_surface) != Mesh::PRIMITIVE_TRIANGLES) {
		return geometry;
	}

	Color albedo(1, 1, 1);
	const bool srgb_vertex_colors = has_srgb_vertex_colors(p_material);
	bool triplanar = false;
	Vector2 uv_scale(1, 1);
	Vector2 uv_offset;
	const TextureColors *texture = nullptr;
	const Ref<BaseMaterial3D> material = p_material;
	if (material.is_valid()) {
		albedo = material->get_albedo();
		if (material->get_transparency() != BaseMaterial3D::TRANSPARENCY_DISABLED && albedo.a < 0.5) {
			return geometry;
		}
		albedo = albedo.srgb_to_linear();
		triplanar = material->get_flag(BaseMaterial3D::FLAG_UV1_USE_TRIPLANAR);
		uv_scale = Vector2(material->get_uv1_scale().x, material->get_uv1_scale().y);
		uv_offset = Vector2(material->get_uv1_offset().x, material->get_uv1_offset().y);
		texture = _get_texture(material->get_texture(BaseMaterial3D::TEXTURE_ALBEDO));
	}
	if (p_material.is_valid() && p_material->has_meta(META_COLOR)) {
		albedo = Color(p_material->get_meta(META_COLOR)).srgb_to_linear();
		texture = nullptr;
	}

	const Array arrays = p_mesh->surface_get_arrays(p_surface);
	if (arrays.size() != Mesh::ARRAY_MAX) {
		return geometry;
	}
	const PackedVector3Array vertices = arrays[Mesh::ARRAY_VERTEX];
	const PackedColorArray colors = arrays[Mesh::ARRAY_COLOR];
	const PackedVector2Array uvs = arrays[Mesh::ARRAY_TEX_UV];
	const PackedInt32Array indices = arrays[Mesh::ARRAY_INDEX];
	const int vertex_count = vertices.size();
	const int index_count = (indices.is_empty() ? vertex_count : indices.size()) / 3 * 3;

	geometry.vertices.resize(vertex_count);
	geometry.colors.resize(vertex_count);
	geometry.indices.reserve(index_count);
	LocalVector<Color> sums;
	LocalVector<float> weights;
	sums.resize(vertex_count);
	weights.resize(vertex_count);
	for (int i = 0; i < vertex_count; i++) {
		geometry.vertices[i] = vertices[i];
		sums[i] = Color(0, 0, 0);
		weights[i] = 0.0f;
	}
	const bool sample = texture && !triplanar && uvs.size() == vertex_count;
	for (int i = 0; i < index_count; i += 3) {
		uint32_t corners[3];
		bool valid = true;
		for (int j = 0; j < 3; j++) {
			corners[j] = indices.is_empty() ? i + j : indices[i + j];
			valid = valid && corners[j] < (uint32_t)vertex_count;
		}
		if (!valid) {
			continue;
		}
		Color color = texture ? texture->average : Color(1, 1, 1);
		if (sample) {
			Vector2 corner_uvs[3];
			for (int j = 0; j < 3; j++) {
				corner_uvs[j] = uvs[corners[j]] * uv_scale + uv_offset;
			}
			color = sample_triangle(texture->image, texture->average, corner_uvs);
		}
		const float area = (vertices[corners[1]] - vertices[corners[0]]).cross(vertices[corners[2]] - vertices[corners[0]]).length() + CMP_EPSILON2;
		for (int j = 0; j < 3; j++) {
			sums[corners[j]] += color * area;
			weights[corners[j]] += area;
			geometry.indices.push_back(corners[j]);
		}
	}
	const bool use_vertex_colors = has_vertex_colors(p_material) && colors.size() == vertex_count;
	for (int i = 0; i < vertex_count; i++) {
		Color color = weights[i] > 0.0f ? sums[i] / weights[i] : Color(1, 1, 1);
		color = color * albedo;
		if (use_vertex_colors) {
			color = color * (srgb_vertex_colors ? colors[i].srgb_to_linear() : colors[i]);
		}
		geometry.colors[i] = color;
	}
	return geometry;
}

// Collecting geometry.

void WorldFarViewBaker::Geometry::add(const Geometry &p_other, const Transform3D &p_transform, const Color &p_color) {
	const uint32_t first = vertices.size();
	const uint32_t first_index = indices.size();
	vertices.resize(first + p_other.vertices.size());
	colors.resize(first + p_other.vertices.size());
	for (uint32_t i = 0; i < p_other.vertices.size(); i++) {
		vertices[first + i] = p_transform.xform(p_other.vertices[i]);
		colors[first + i] = p_other.colors[i] * p_color;
	}
	// Mirrored objects have their triangles turned around.
	const int flip = p_transform.basis.determinant() < 0 ? 1 : 0;
	indices.resize(first_index + p_other.indices.size());
	for (uint32_t i = 0; i < p_other.indices.size(); i += 3) {
		indices[first_index + i] = first + p_other.indices[i];
		indices[first_index + i + 1 + flip] = first + p_other.indices[i + 1];
		indices[first_index + i + 2 - flip] = first + p_other.indices[i + 2];
	}
}

void WorldFarViewBaker::_add_mesh(const Ref<Mesh> &p_mesh, const Transform3D &p_transform, const GeometryInstance3D *p_node, const Color &p_color, Geometry &r_geometry) {
	if (p_mesh.is_null() || !p_transform.is_finite()) {
		return;
	}
	const MeshInstance3D *mesh_instance = Object::cast_to<MeshInstance3D>(p_node);
	for (int i = 0; i < p_mesh->get_surface_count(); i++) {
		Ref<Material> material = p_node ? p_node->get_material_override() : Ref<Material>();
		if (material.is_null() && mesh_instance && i < mesh_instance->get_surface_override_material_count()) {
			material = mesh_instance->get_surface_override_material(i);
		}
		if (material.is_null()) {
			material = p_mesh->surface_get_material(i);
		}
		Color color(1, 1, 1);
		if (has_vertex_colors(material)) {
			color = has_srgb_vertex_colors(material) ? p_color.srgb_to_linear() : p_color;
		}
		r_geometry.add(_get_surface(p_mesh, i, material), p_transform, color);
	}
}

void WorldFarViewBaker::_add_nodes(const Node *p_node, const Transform3D &p_transform, Geometry &r_geometry) {
	Transform3D transform = p_transform;
	const Node3D *node_3d = Object::cast_to<Node3D>(p_node);
	if (node_3d) {
		if (!node_3d->is_visible()) {
			return;
		}
		transform = p_transform * node_3d->get_transform();
	}

	const GeometryInstance3D *geometry_instance = Object::cast_to<GeometryInstance3D>(p_node);
	const real_t range_end = geometry_instance ? geometry_instance->get_visibility_range_end() : 0.0;
	const bool ends_before = range_end > 0.0 && range_end <= visible_from;
	const MeshInstance3D *mesh_instance = Object::cast_to<MeshInstance3D>(p_node);
	const MultiMeshInstance3D *multimesh_instance = Object::cast_to<MultiMeshInstance3D>(p_node);
	if (ends_before) {
		// Hidden at this distance. Its children have ranges of their own.
	} else if (mesh_instance) {
		_add_mesh(mesh_instance->get_mesh(), transform, mesh_instance, Color(1, 1, 1), r_geometry);
	} else if (multimesh_instance) {
		const Ref<MultiMesh> multimesh = multimesh_instance->get_multimesh();
		if (multimesh.is_valid() && multimesh->get_mesh().is_valid() && multimesh->get_transform_format() == MultiMesh::TRANSFORM_3D) {
			const PackedFloat32Array buffer = multimesh->get_buffer();
			const int stride = 12 + (multimesh->is_using_colors() ? 4 : 0) + (multimesh->is_using_custom_data() ? 4 : 0);
			int count = multimesh->get_visible_instance_count();
			count = count < 0 ? multimesh->get_instance_count() : MIN(count, multimesh->get_instance_count());
			count = MIN(count, (int)(buffer.size() / stride));
			for (int i = 0; i < count; i++) {
				const float *data = buffer.ptr() + i * stride;
				const Transform3D instance(
						data[0], data[1], data[2],
						data[4], data[5], data[6],
						data[8], data[9], data[10],
						data[3], data[7], data[11]);
				const Color color = multimesh->is_using_colors() ? Color(data[12], data[13], data[14]) : Color(1, 1, 1);
				_add_mesh(multimesh->get_mesh(), transform * instance, multimesh_instance, color, r_geometry);
			}
		}
	} else if (node_3d && node_3d->has_method(SNAME("get_meshes"))) {
		// GridMap has this method, and scripts with `@tool` can have it, too.
		const Variant result = const_cast<Node3D *>(node_3d)->call(SNAME("get_meshes"));
		const Array meshes = result.get_type() == Variant::ARRAY ? (Array)result : Array();
		for (int i = 0; i + 1 < meshes.size(); i += 2) {
			if (meshes[i].get_type() == Variant::TRANSFORM3D) {
				_add_mesh(meshes[i + 1], transform * (Transform3D)meshes[i], geometry_instance, Color(1, 1, 1), r_geometry);
			}
		}
	}

	for (int i = 0; i < p_node->get_child_count(); i++) {
		_add_nodes(p_node->get_child(i), transform, r_geometry);
	}
}

bool WorldFarViewBaker::_add_cell(const String &p_path, Geometry &r_geometry) {
	const Ref<PackedScene> scene = ResourceLoader::load(p_path, PackedScene::get_class_static(), ResourceLoader::CACHE_MODE_IGNORE);
	ERR_FAIL_COND_V_MSG(scene.is_null(), false, vformat("Can't load the cell \"%s\".", p_path));
	Node *root = scene->instantiate();
	Node3D *root_3d = Object::cast_to<Node3D>(root);
	if (root_3d) {
		root_3d->set_position(Vector3()); // WorldStreamer3D sets it to the center of the cell.
		_add_nodes(root_3d, Transform3D(), r_geometry);
	}
	if (root) {
		memdelete(root);
	}
	ERR_FAIL_NULL_V_MSG(root_3d, false, vformat("The root of the cell \"%s\" must be a Node3D.", p_path));
	return true;
}

// Which edges of the tile a point is on: -1, 0 or 1 for each axis.
static Vector2i get_border(const Vector3 &p_position, real_t p_size) {
	const real_t half = p_size / 2;
	const real_t tolerance = p_size * (real_t)0.0002; // Positions in compressed meshes aren't exact.
	return Vector2i(
			Math::abs(Math::abs(p_position.x) - half) < tolerance ? SIGN(p_position.x) : 0,
			Math::abs(Math::abs(p_position.z) - half) < tolerance ? SIGN(p_position.z) : 0);
}

// The sides are -X, +X, -Z and +Z.
static constexpr int SIDES = 4;

static bool is_on_side(const Vector3 &p_position, real_t p_size, int p_side) {
	const Vector2i border = get_border(p_position, p_size);
	return border[p_side / 2] == (p_side % 2 ? 1 : -1);
}

// The axis that a side runs along.
static int get_side_axis(int p_side) {
	return p_side < 2 ? Vector3::AXIS_Z : Vector3::AXIS_X;
}

bool WorldFarViewBaker::_add_children(const TileID &p_tile, Geometry &r_geometry) {
	const Vector2 center = WorldFarView::get_tile_rect(p_tile, cell_size).get_center();
	const real_t child_size = cell_size * (1 << (p_tile.level - 1));
	Geometry children[4];
	LocalVector<real_t> points[4][SIDES];
	for (int i = 0; i < 4; i++) {
		const TileID child = p_tile.get_child(i);
		if (!hashes.has(child)) {
			continue;
		}
		const String path = _get_tile_path(child);
		const Ref<Mesh> mesh = ResourceLoader::load(path, Mesh::get_class_static(), ResourceLoader::CACHE_MODE_IGNORE);
		ERR_FAIL_COND_V_MSG(mesh.is_null() || mesh->get_surface_count() != 1, false, vformat("Can't load \"%s\".", path));
		const Array arrays = mesh->surface_get_arrays(0);
		const PackedVector3Array vertices = arrays[Mesh::ARRAY_VERTEX];
		const PackedColorArray colors = arrays[Mesh::ARRAY_COLOR];
		const PackedInt32Array indices = arrays[Mesh::ARRAY_INDEX];
		const int count = MIN((int)mesh->get_meta(WorldFarView::META_INDICES, 0), (int)indices.size());
		ERR_FAIL_COND_V(colors.size() != vertices.size(), false);
		Geometry &geometry = children[i];
		for (int j = 0; j < vertices.size(); j++) {
			geometry.vertices.push_back(vertices[j]);
			geometry.colors.push_back(colors[j].srgb_to_linear());
		}
		for (int j = 0; j < count; j++) {
			geometry.indices.push_back(indices[j]);
		}
	}

	// The edges between the children are on the same line, but have different vertices. Give each the vertices
	// of the other. Otherwise, there would be cracks when they are simplified again.
	for (int i = 0; i < 4; i++) {
		for (int side = 0; side < SIDES; side++) {
			const int neighbor = i ^ (side < 2 ? 1 : 2);
			const bool inside = side % 2 ? neighbor > i : neighbor < i;
			if (!inside) {
				continue;
			}
			for (const Vector3 &vertex : children[neighbor].vertices) {
				if (is_on_side(vertex, child_size, side ^ 1)) {
					points[i][side].push_back(vertex[get_side_axis(side)]);
				}
			}
		}
	}
	const real_t tolerance = child_size * (real_t)0.0005; // Positions in the files are rounded.
	HashMap<Vector2i, LocalVector<uint32_t>> seams;
	for (int i = 0; i < 4; i++) {
		Geometry &geometry = children[i];
		_split_borders(geometry, child_size, points[i]);
		const Vector2 offset = WorldFarView::get_tile_rect(p_tile.get_child(i), cell_size).get_center() - center;
		const uint32_t first_vertex = r_geometry.vertices.size();
		const uint32_t first_index = r_geometry.indices.size();
		r_geometry.add(geometry, Transform3D(Basis(), Vector3(offset.x, 0, offset.y)));
		LocalVector<uint32_t> replacements;
		replacements.resize(geometry.vertices.size());
		for (uint32_t j = 0; j < geometry.vertices.size(); j++) {
			const uint32_t vertex = first_vertex + j;
			replacements[j] = vertex;
			if (get_border(geometry.vertices[j], child_size) == Vector2i()) {
				continue;
			}
			// Look around, because equal positions can be rounded to different squares.
			const Vector3 position = r_geometry.vertices[vertex];
			const Vector2i square(Math::round(position.x / tolerance / 2), Math::round(position.z / tolerance / 2));
			for (int k = 0; k < 9 && replacements[j] == vertex; k++) {
				const LocalVector<uint32_t> *others = seams.getptr(square + Vector2i(k % 3 - 1, k / 3 - 1));
				for (uint32_t l = 0; others && l < others->size(); l++) {
					// The slope of the ground makes errors in height larger.
					const Vector3 difference = (r_geometry.vertices[(*others)[l]] - position).abs();
					if (difference.x < tolerance && difference.z < tolerance && difference.y < tolerance * 8) {
						replacements[j] = (*others)[l];
						break;
					}
				}
			}
			if (replacements[j] == vertex) {
				seams[square].push_back(vertex);
			}
		}
		for (uint32_t j = first_index; j < r_geometry.indices.size(); j++) {
			r_geometry.indices[j] = replacements[r_geometry.indices[j] - first_vertex];
		}
	}
	return true;
}

// Simplification.

// Splits triangles until no edge is longer than `p_length`. Edges are always split in the middle, so triangles
// that share an edge still do so afterwards.
void WorldFarViewBaker::_subdivide(const Geometry &p_source, real_t p_length, Geometry &r_result) {
	static constexpr int MAX_DEPTH = 16; // For triangles that are far larger than the tile.
	struct Triangle {
		uint32_t corners[3];
		int depth;
	};
	r_result = p_source;
	r_result.indices.clear();
	HashMap<Vector2i, uint32_t> middles;
	LocalVector<Triangle> stack;
	for (uint32_t i = 0; i < p_source.indices.size(); i += 3) {
		stack.push_back({ { p_source.indices[i], p_source.indices[i + 1], p_source.indices[i + 2] }, 0 });
		while (!stack.is_empty()) {
			const Triangle triangle = stack[stack.size() - 1];
			stack.resize(stack.size() - 1);
			int longest = 0;
			real_t longest_squared = 0.0;
			for (int j = 0; j < 3; j++) {
				const real_t squared = r_result.vertices[triangle.corners[j]].distance_squared_to(r_result.vertices[triangle.corners[(j + 1) % 3]]);
				if (squared > longest_squared) {
					longest = j;
					longest_squared = squared;
				}
			}
			if (longest_squared <= p_length * p_length || triangle.depth == MAX_DEPTH) {
				for (const uint32_t corner : triangle.corners) {
					r_result.indices.push_back(corner);
				}
				continue;
			}
			const uint32_t from = triangle.corners[longest];
			const uint32_t to = triangle.corners[(longest + 1) % 3];
			const uint32_t opposite = triangle.corners[(longest + 2) % 3];
			const Vector2i edge(MIN(from, to), MAX(from, to));
			uint32_t middle = r_result.vertices.size();
			const HashMap<Vector2i, uint32_t>::Iterator existing = middles.find(edge);
			if (existing) {
				middle = existing->value;
			} else {
				const Vector3 position = (r_result.vertices[from] + r_result.vertices[to]) / 2;
				const Color color = (r_result.colors[from] + r_result.colors[to]) / 2;
				r_result.vertices.push_back(position);
				r_result.colors.push_back(color);
				middles.insert(edge, middle);
			}
			stack.push_back({ { from, middle, opposite }, triangle.depth + 1 });
			stack.push_back({ { middle, to, opposite }, triangle.depth + 1 });
		}
	}
}

// Merges all vertices within each cube of a grid into one, at their average position and with their average
// color. Large triangles count more. Whatever is smaller than a cube disappears, but the ground below it takes
// on its color. Forests become a green layer on the ground, for example, instead of vanishing.
void WorldFarViewBaker::_cluster(const Geometry &p_source, real_t p_size, real_t p_cluster_size, Geometry &r_result) {
	struct Cluster {
		Vector4i key;
		Vector3 position;
		Color color = Color(0, 0, 0);
		real_t weight = 0.0;
		bool used = false;
		uint32_t new_index = UINT32_MAX;
	};
	// Every cube on the surface needs a vertex. Otherwise, small things on large triangles have no ground to
	// give their color to.
	Geometry source;
	_subdivide(p_source, p_cluster_size, source);

	LocalVector<uint32_t> vertex_clusters;
	LocalVector<Cluster> clusters;
	HashMap<Vector4i, uint32_t> grid;
	vertex_clusters.resize(source.vertices.size());
	const Vector3 corner(p_size / 2, 0, p_size / 2);
	for (uint32_t i = 0; i < source.vertices.size(); i++) {
		const Vector3 &position = source.vertices[i];
		const Vector2i border = get_border(position, p_size);
		const Vector3 cube = ((position + corner) / p_cluster_size).floor().clampf(-1.0e6, 1.0e6);
		// Vertices on the edges of the tile stay there.
		const Vector4i key(border.x ? 0 : cube.x, cube.y, border.y ? 0 : cube.z, (border.x + 1) * 3 + border.y + 1);
		const HashMap<Vector4i, uint32_t>::Iterator existing = grid.find(key);
		if (existing) {
			vertex_clusters[i] = existing->value;
		} else {
			vertex_clusters[i] = clusters.size();
			grid.insert(key, clusters.size());
			Cluster cluster;
			cluster.key = key;
			clusters.push_back(cluster);
		}
	}

	HashSet<Vector3i> found;
	LocalVector<Vector3i> triangles;
	for (uint32_t i = 0; i < source.indices.size(); i += 3) {
		const uint32_t *corners = &source.indices[i];
		const Vector3 &origin = source.vertices[corners[0]];
		const real_t area = (source.vertices[corners[1]] - origin).cross(source.vertices[corners[2]] - origin).length() + (real_t)CMP_EPSILON2;
		Vector3i triangle;
		for (int j = 0; j < 3; j++) {
			triangle[j] = vertex_clusters[corners[j]];
			Cluster &cluster = clusters[triangle[j]];
			cluster.position += source.vertices[corners[j]] * area;
			cluster.color += source.colors[corners[j]] * area;
			cluster.weight += area;
		}
		if (triangle.x == triangle.y || triangle.y == triangle.z || triangle.x == triangle.z) {
			continue;
		}
		// Start with the lowest number, which doesn't turn the triangle around.
		while (triangle.x > triangle.y || triangle.x > triangle.z) {
			triangle = Vector3i(triangle.y, triangle.z, triangle.x);
		}
		if (found.has(triangle)) {
			continue;
		}
		found.insert(triangle);
		triangles.push_back(triangle);
		for (int j = 0; j < 3; j++) {
			clusters[triangle[j]].used = true;
		}
	}

	// Clusters without triangles go to the nearest one below, such as the ground under a tree.
	static constexpr int MAX_DROP = 4;
	for (const Cluster &cluster : clusters) {
		if (cluster.used) {
			continue;
		}
		Vector4i key = cluster.key;
		for (int i = 0; i < MAX_DROP; i++) {
			key.y--;
			const HashMap<Vector4i, uint32_t>::Iterator below = grid.find(key);
			if (below && clusters[below->value].used) {
				Cluster &target = clusters[below->value];
				target.position += cluster.position;
				target.color += cluster.color;
				target.weight += cluster.weight;
				break;
			}
		}
	}

	r_result = Geometry();
	for (const Vector3i &triangle : triangles) {
		for (int j = 0; j < 3; j++) {
			Cluster &cluster = clusters[triangle[j]];
			if (cluster.new_index == UINT32_MAX) {
				cluster.new_index = r_result.vertices.size();
				r_result.vertices.push_back(cluster.position / cluster.weight);
				r_result.colors.push_back(cluster.color / cluster.weight);
			}
			r_result.indices.push_back(cluster.new_index);
		}
	}
}

int WorldFarViewBaker::get_border_steps(int p_max_triangles) {
	// With few triangles, the edges must not use up all of them. Powers of two, so that every second point
	// of a tile is also there in the tile above.
	int steps = BORDER_STEPS;
	while (steps > 2 && steps * 32 > p_max_triangles) {
		steps /= 2;
	}
	return steps;
}

// Adds vertices to the edges of the tile, `p_points[side]` from the middle of each side.
void WorldFarViewBaker::_split_borders(Geometry &r_geometry, real_t p_size, const LocalVector<real_t> *p_points) {
	const real_t tolerance = p_size * (real_t)0.0002;
	for (int side = 0; side < SIDES; side++) {
		LocalVector<uint32_t> indices;
		for (uint32_t i = 0; i < r_geometry.indices.size(); i += 3) {
			const uint32_t *corners = &r_geometry.indices[i];
			int edge = -1;
			int count = 0;
			for (int j = 0; j < 3; j++) {
				if (is_on_side(r_geometry.vertices[corners[j]], p_size, side)) {
					count++;
					if (is_on_side(r_geometry.vertices[corners[(j + 1) % 3]], p_size, side)) {
						edge = j;
					}
				}
			}
			if (count != 2) {
				indices.push_back(corners[0]);
				indices.push_back(corners[1]);
				indices.push_back(corners[2]);
				continue;
			}
			const uint32_t from = corners[edge];
			const uint32_t to = corners[(edge + 1) % 3];
			const uint32_t opposite = corners[(edge + 2) % 3];
			const int axis = get_side_axis(side);
			const real_t start = r_geometry.vertices[from][axis];
			const real_t end = r_geometry.vertices[to][axis];
			LocalVector<real_t> between;
			for (const real_t point : p_points[side]) {
				if (point > MIN(start, end) + tolerance && point < MAX(start, end) - tolerance) {
					between.push_back(point);
				}
			}
			between.sort();
			if (start > end) {
				between.reverse();
			}
			uint32_t previous = from;
			for (const real_t point : between) {
				const real_t part = (point - start) / (end - start);
				Vector3 position = r_geometry.vertices[from].lerp(r_geometry.vertices[to], part);
				position[axis] = point;
				const Color color = r_geometry.colors[from].lerp(r_geometry.colors[to], part);
				indices.push_back(previous);
				indices.push_back(r_geometry.vertices.size());
				indices.push_back(opposite);
				previous = r_geometry.vertices.size();
				r_geometry.vertices.push_back(position);
				r_geometry.colors.push_back(color);
			}
			indices.push_back(previous);
			indices.push_back(to);
			indices.push_back(opposite);
		}
		r_geometry.indices = indices;
	}
}

// Neighbors of the same level are simplified in different ways, but they must meet at their common edge. Both
// see the same line of ground there. So measure the height of that line at fixed points, and move the edges of
// both tiles to the straight lines between these points.
void WorldFarViewBaker::_fit_borders(const Geometry &p_source, real_t p_size, int p_steps, real_t p_cluster_size, Geometry &r_result) {
	const real_t step = p_size / p_steps;
	const real_t tolerance = step * (real_t)0.001;
	const real_t half = p_size / 2;
	LocalVector<real_t> heights[SIDES];
	LocalVector<real_t> points[SIDES];
	for (int side = 0; side < SIDES; side++) {
		const int axis = get_side_axis(side);
		for (int i = 0; i <= p_steps; i++) {
			heights[side].push_back(-Math::INF);
			points[side].push_back(i * step - half);
		}
		for (uint32_t i = 0; i < p_source.indices.size(); i++) {
			const Vector3 *from = &p_source.vertices[p_source.indices[i]];
			const Vector3 *to = &p_source.vertices[p_source.indices[i % 3 == 2 ? i - 2 : i + 1]];
			if (!is_on_side(*from, p_size, side) || !is_on_side(*to, p_size, side)) {
				continue;
			}
			if ((*from)[axis] > (*to)[axis]) {
				SWAP(from, to);
			}
			const real_t start = (*from)[axis];
			const real_t length = (*to)[axis] - start;
			if (length < tolerance) {
				continue;
			}
			const int first = MAX(Math::ceil((start + half - tolerance) / step), 0);
			const int last = MIN(Math::floor((start + length + half + tolerance) / step), p_steps);
			for (int j = first; j <= last; j++) {
				const real_t part = CLAMP((points[side][j] - start) / length, (real_t)0.0, (real_t)1.0);
				heights[side][j] = MAX(heights[side][j], Math::lerp(from->y, to->y, part));
			}
		}
	}

	_split_borders(r_result, p_size, points);
	// Walls that stand on the edge aren't ground, so leave them alone.
	const real_t reach = p_cluster_size * 2 + step;
	for (Vector3 &vertex : r_result.vertices) {
		for (int side = 0; side < SIDES; side++) {
			if (!is_on_side(vertex, p_size, side)) {
				continue;
			}
			const real_t position = CLAMP((vertex[get_side_axis(side)] + half) / step, (real_t)0.0, (real_t)p_steps);
			const int index = MIN((int)position, p_steps - 1);
			const real_t height = Math::lerp(heights[side][index], heights[side][index + 1], position - index);
			if (Math::is_finite(height) && Math::abs(height - vertex.y) < reach) {
				vertex.y = height;
			}
		}
	}
}

real_t WorldFarViewBaker::simplify(const Geometry &p_source, real_t p_size, int p_max_triangles, Geometry &r_result) {
	const int border_steps = get_border_steps(p_max_triangles);
	const uint32_t max_indices = MAX(p_max_triangles - 4 * border_steps, 1) * 3; // The edges are split afterwards.
	// Skip sizes that are certainly too small. A square of the surface becomes about two triangles, and flat
	// areas lose most of them again.
	static constexpr real_t MAX_REDUCTION = 8.0;
	real_t area = 0.0;
	for (uint32_t i = 0; i < p_source.indices.size(); i += 3) {
		const Vector3 &origin = p_source.vertices[p_source.indices[i]];
		area += (p_source.vertices[p_source.indices[i + 1]] - origin).cross(p_source.vertices[p_source.indices[i + 2]] - origin).length() / 2;
	}
	real_t cluster_size = p_size / 128;
	if (area > p_size * p_size * (real_t)1.5) { // Otherwise, it is mostly ground, which may be flat.
		cluster_size = CLAMP(Math::sqrt(area * 2 / (MAX_REDUCTION * max_indices / 3)), cluster_size, p_size);
	}
	while (true) {
		// Always from the source. Going on from the last result would lose the colors of hidden surfaces.
		_cluster(p_source, p_size, cluster_size, r_result);
		if (SurfaceTool::simplify_with_attrib_func && !r_result.indices.is_empty()) {
			// Merge triangles in flat areas of one color.
			LocalVector<float> positions;
			LocalVector<float> attributes;
			LocalVector<uint8_t> locked;
			for (uint32_t i = 0; i < r_result.vertices.size(); i++) {
				const Vector2i border = get_border(r_result.vertices[i], p_size);
				locked.push_back(border.x && border.y); // The corners of the tile.
				const Color color = r_result.colors[i].linear_to_srgb();
				for (int j = 0; j < 3; j++) {
					positions.push_back(r_result.vertices[i][j]);
					attributes.push_back(color[j]);
				}
			}
			const float max_error = cluster_size * 0.5f;
			const float weight = cluster_size * 4.0f; // A step of 1/8 in color is as bad as the largest error.
			const float weights[3] = { weight, weight, weight };
			LocalVector<uint32_t> indices;
			indices.resize(r_result.indices.size());
			const size_t count = SurfaceTool::simplify_with_attrib_func(
					indices.ptr(), r_result.indices.ptr(), r_result.indices.size(),
					positions.ptr(), r_result.vertices.size(), sizeof(float) * 3,
					attributes.ptr(), sizeof(float) * 3, weights, 3,
					locked.ptr(), 0, max_error, SurfaceTool::SIMPLIFY_ERROR_ABSOLUTE, nullptr);
			indices.resize(count);
			r_result.indices = indices;
		}
		if (r_result.indices.size() <= max_indices || cluster_size > p_size) {
			break;
		}
		cluster_size *= CLAMP(Math::sqrt((real_t)r_result.indices.size() / max_indices), (real_t)1.1, (real_t)2.0);
	}

	// Drop the vertices that are no longer used.
	Geometry compact;
	LocalVector<uint32_t> new_indices;
	new_indices.resize(r_result.vertices.size());
	for (uint32_t &index : new_indices) {
		index = UINT32_MAX;
	}
	for (const uint32_t old : r_result.indices) {
		if (new_indices[old] == UINT32_MAX) {
			new_indices[old] = compact.vertices.size();
			compact.vertices.push_back(r_result.vertices[old]);
			compact.colors.push_back(r_result.colors[old]);
		}
		compact.indices.push_back(new_indices[old]);
	}
	r_result = compact;
	_fit_borders(p_source, p_size, border_steps, cluster_size, r_result);

	// Merging vertices can fold steep ground over, and the back of a triangle is a hole. Turn triangles around
	// that face away from all of their neighbors. Things that are thin or small have no clear direction.
	static constexpr real_t MIN_OPPOSITE = 0.2;
	LocalVector<Vector3> normals;
	get_normals(r_result, normals);
	for (uint32_t i = 0; i < r_result.indices.size(); i += 3) {
		uint32_t *corners = &r_result.indices[i];
		const Vector3 &origin = r_result.vertices[corners[0]];
		const Vector3 normal = (r_result.vertices[corners[2]] - origin).cross(r_result.vertices[corners[1]] - origin).normalized();
		if (normal.dot(normals[corners[0]]) < -MIN_OPPOSITE && normal.dot(normals[corners[1]]) < -MIN_OPPOSITE && normal.dot(normals[corners[2]]) < -MIN_OPPOSITE) {
			SWAP(corners[1], corners[2]);
		}
	}
	return cluster_size;
}

void WorldFarViewBaker::get_normals(const Geometry &p_geometry, LocalVector<Vector3> &r_normals) {
	r_normals.resize(p_geometry.vertices.size());
	for (Vector3 &normal : r_normals) {
		normal = Vector3();
	}
	for (uint32_t i = 0; i < p_geometry.indices.size(); i += 3) {
		const uint32_t *corners = &p_geometry.indices[i];
		const Vector3 &a = p_geometry.vertices[corners[0]];
		const Vector3 normal = (p_geometry.vertices[corners[2]] - a).cross(p_geometry.vertices[corners[1]] - a);
		for (int j = 0; j < 3; j++) {
			r_normals[corners[j]] += normal;
		}
	}
	for (Vector3 &normal : r_normals) {
		normal.normalize();
		if (normal.is_zero_approx()) {
			normal = Vector3(0, 1, 0);
		}
	}
}

void WorldFarViewBaker::add_skirt(Geometry &r_geometry, real_t p_size, real_t p_depth) {
	HashSet<Vector2i> edges;
	for (uint32_t i = 0; i < r_geometry.indices.size(); i++) {
		edges.insert(Vector2i(r_geometry.indices[i], r_geometry.indices[i % 3 == 2 ? i - 2 : i + 1]));
	}
	HashMap<uint32_t, uint32_t> lower; // The vertices at the bottom of the skirt.
	const auto get_lower = [&](uint32_t p_vertex) {
		const HashMap<uint32_t, uint32_t>::Iterator existing = lower.find(p_vertex);
		if (existing) {
			return existing->value;
		}
		const uint32_t index = r_geometry.vertices.size();
		const Vector3 position = r_geometry.vertices[p_vertex] - Vector3(0, p_depth, 0);
		const Color color = r_geometry.colors[p_vertex];
		r_geometry.vertices.push_back(position);
		r_geometry.colors.push_back(color);
		lower.insert(p_vertex, index);
		return index;
	};
	for (const Vector2i &edge : edges) {
		if (edges.has(Vector2i(edge.y, edge.x))) {
			continue; // Between two triangles.
		}
		const Vector2i from = get_border(r_geometry.vertices[edge.x], p_size);
		const Vector2i to = get_border(r_geometry.vertices[edge.y], p_size);
		if (!(from.x && from.x == to.x) && !(from.y && from.y == to.y)) {
			continue;
		}
		const uint32_t lower_from = get_lower(edge.x);
		const uint32_t lower_to = get_lower(edge.y);
		for (const uint32_t index : { (uint32_t)edge.y, (uint32_t)edge.x, lower_from, (uint32_t)edge.y, lower_from, lower_to }) {
			r_geometry.indices.push_back(index);
		}
	}
}

// Baking.

void WorldFarViewBaker::_process_job(uint32_t p_index, Job *p_jobs) {
	Job &job = p_jobs[p_index];
	const real_t size = cell_size * (1 << job.tile.level);
	Geometry result;
	const real_t lost = simplify(job.geometry, size, max_triangles, result);
	job.geometry = Geometry();
	if (result.indices.is_empty()) {
		return;
	}
	if (SurfaceTool::optimize_vertex_cache_func) {
		LocalVector<uint32_t> indices;
		indices.resize(result.indices.size());
		SurfaceTool::optimize_vertex_cache_func(indices.ptr(), result.indices.ptr(), indices.size(), result.vertices.size());
		result.indices = indices;
	}
	job.main_indices = result.indices.size();
	LocalVector<Vector3> normals;
	get_normals(result, normals);
	const uint32_t main_vertices = result.vertices.size();
	// Deep enough for tiles of the next level, which lose twice as much.
	add_skirt(result, size, MAX(lost * 4, size / get_border_steps(max_triangles) * 2));

	PackedVector3Array vertices;
	PackedVector3Array packed_normals;
	PackedColorArray colors;
	PackedInt32Array indices;
	vertices.resize(result.vertices.size());
	packed_normals.resize(result.vertices.size());
	colors.resize(result.vertices.size());
	indices.resize(result.indices.size());
	for (uint32_t i = 0; i < result.vertices.size(); i++) {
		vertices.write[i] = result.vertices[i];
		packed_normals.write[i] = i < main_vertices ? normals[i] : Vector3(0, 1, 0);
		colors.write[i] = result.colors[i].clamp().linear_to_srgb();
	}
	for (uint32_t i = 0; i < result.indices.size(); i++) {
		indices.write[i] = result.indices[i];
	}
	job.arrays.resize(Mesh::ARRAY_MAX);
	job.arrays[Mesh::ARRAY_VERTEX] = vertices;
	job.arrays[Mesh::ARRAY_NORMAL] = packed_normals;
	job.arrays[Mesh::ARRAY_COLOR] = colors;
	job.arrays[Mesh::ARRAY_INDEX] = indices;
}

void WorldFarViewBaker::_finish_job(Job &p_job) {
	const String path = _get_tile_path(p_job.tile);
	if (p_job.arrays.is_empty()) {
		if (FileAccess::exists(path)) {
			DirAccess::remove_absolute(path);
		}
		return;
	}
	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, p_job.arrays, TypedArray<Array>(), Dictionary(), Mesh::ARRAY_FLAG_COMPRESS_ATTRIBUTES);
	mesh->set_meta(WorldFarView::META_SOURCE, p_job.source);
	mesh->set_meta(WorldFarView::META_INDICES, p_job.main_indices);
	const Error save_error = ResourceSaver::save(mesh, path, ResourceSaver::FLAG_COMPRESS);
	if (save_error != OK) {
		error = save_error;
		ERR_FAIL_MSG(vformat("Can't save \"%s\".", path));
	}
	hashes[p_job.tile] = p_job.source;
	baked_count++;
}

void WorldFarViewBaker::_start_level() {
	queue.clear();
	queue_position = 0;
	if (level == 0) {
		for (const KeyValue<TileID, String> &E : cells) {
			queue.push_back(E.key);
		}
		return;
	}
	HashSet<TileID> parents;
	for (const KeyValue<TileID, String> &E : hashes) {
		if (E.key.level == level - 1) {
			parents.insert(E.key.get_parent());
		}
	}
	for (const TileID &tile : parents) {
		queue.push_back(tile);
	}
}

Error WorldFarViewBaker::start(const String &p_cells_directory, const HashMap<Vector2i, String> &p_cells, real_t p_cell_size, real_t p_visible_from, int p_max_triangles, bool p_force) {
	cells_directory = p_cells_directory;
	cell_size = p_cell_size;
	visible_from = p_visible_from;
	max_triangles = p_max_triangles;
	force = p_force;
	for (const KeyValue<Vector2i, String> &E : p_cells) {
		cells[{ 0, E.key }] = E.value;
	}
	error = DirAccess::make_dir_recursive_absolute(cells_directory.path_join(WorldFarView::DIRECTORY));
	ERR_FAIL_COND_V_MSG(error != OK, error, vformat("Can't create the folder \"%s\".", cells_directory.path_join(WorldFarView::DIRECTORY)));
	old_tiles = WorldFarView::find_tiles(cells_directory);

	HashSet<TileID> all;
	for (const KeyValue<TileID, String> &E : cells) {
		TileID tile = E.key;
		all.insert(tile);
		while (tile.level < WorldFarView::LEVELS - 1) {
			tile = tile.get_parent();
			all.insert(tile);
		}
	}
	steps_total = all.size();
	_start_level();
	return OK;
}

bool WorldFarViewBaker::step() {
	while (error == OK && queue_position == queue.size() && level < WorldFarView::LEVELS - 1) {
		level++;
		_start_level();
	}
	if (error != OK) {
		return false;
	}
	if (queue_position == queue.size()) {
		// Remove tiles whose cells are gone.
		for (const KeyValue<TileID, String> &E : old_tiles) {
			if (!hashes.has(E.key) && FileAccess::exists(E.value)) {
				DirAccess::remove_absolute(E.value);
			}
		}
		return false;
	}

	// Loading scenes isn't safe on several threads at once, but the slow part is.
	LocalVector<Job> jobs;
	while (queue_position < queue.size() && jobs.size() < BATCH_SIZE) {
		const TileID tile = queue[queue_position++];
		steps_done++;
		Job job;
		job.tile = tile;
		job.source = level == 0 ? _get_cell_source(cells[tile]) : _get_parent_source(tile);
		if (!force && old_tiles.has(tile) && _get_saved_source(old_tiles[tile]) == job.source) {
			hashes[tile] = job.source;
			continue;
		}
		if (!(level == 0 ? _add_cell(cells[tile], job.geometry) : _add_children(tile, job.geometry))) {
			error = ERR_CANT_OPEN;
			return false;
		}
		jobs.push_back(job);
	}
	surfaces.clear();
	if (jobs.is_empty()) {
		return true;
	}
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	pool->wait_for_group_task_completion(pool->add_template_group_task(this, &WorldFarViewBaker::_process_job, jobs.ptr(), jobs.size(), -1, true, "Bake far view"));
	for (Job &job : jobs) {
		_finish_job(job);
	}
	return error == OK;
}
