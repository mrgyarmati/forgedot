/**************************************************************************/
/*  directional_shadow_cache.cpp                                          */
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

#include "directional_shadow_cache.h"

#include "core/math/math_funcs.h"

// The window covers this much more than required. A larger value means fewer updates while the camera
// moves, at the cost of larger shadow texels.
static constexpr real_t WINDOW_MARGIN = 1.1;
// A window that is this much larger than a new one would be wastes too much resolution.
static constexpr real_t WINDOW_MAX_OVERSIZE = 1.5;
// Part of the margin or of the angle tolerance after which an update is made early, if no other cascade
// was updated in the frame. This spreads the updates over several frames.
static constexpr real_t EARLY_UPDATE_THRESHOLD = 0.6;

// Static casters which are not in the cache (or that are in the cache, but should be hidden) lead to an
// update when they are more than 1/4 of the contents, or when the contents have this age in frames.
static constexpr uint64_t OUTDATED_CONTENT_FRAMES = 64;
static constexpr uint32_t OUTDATED_CONTENT_MIN_CASTERS = 16;

// Updates that follow each other this closely (in frames) are not worth the effort, as the cache is
// hardly ever used. After a number of them, the cascade is drawn without the cache for some time.
static constexpr uint64_t BYPASS_UPDATE_INTERVAL = 3;
static constexpr uint32_t BYPASS_UPDATE_STREAK = 8;
static constexpr uint64_t BYPASS_FRAMES = 60;

static constexpr uint64_t RELEASE_FRAMES = 120;

// If more of a cascade than this has to be restored, or in more pieces, all of it is copied at once.
static constexpr float MAX_PARTIAL_COPY_AREA = 0.6;
static constexpr uint32_t MAX_PARTIAL_COPY_RECTS = 64;

void DirectionalShadowCache::CellMask::clear() {
	for (uint32_t &row : rows) {
		row = 0;
	}
}

void DirectionalShadowCache::CellMask::set_all() {
	for (uint32_t &row : rows) {
		row = UINT32_MAX;
	}
}

bool DirectionalShadowCache::CellMask::is_empty() const {
	for (const uint32_t row : rows) {
		if (row != 0) {
			return false;
		}
	}
	return true;
}

void DirectionalShadowCache::CellMask::merge(const CellMask &p_other) {
	for (int i = 0; i < SIZE; i++) {
		rows[i] |= p_other.rows[i];
	}
}

void DirectionalShadowCache::CellMask::add_rect(real_t p_min_x, real_t p_min_y, real_t p_max_x, real_t p_max_y) {
	// Clamp before the conversion to integers, as AABBs can be huge. The border is for the size of texels
	// and for vertices that a shader moves a bit out of the AABB.
	const int from_x = (int)Math::floor(CLAMP(p_min_x, (real_t)-1.0, (real_t)2.0) * SIZE) - 1;
	const int from_y = (int)Math::floor(CLAMP(p_min_y, (real_t)-1.0, (real_t)2.0) * SIZE) - 1;
	const int to_x = (int)Math::floor(CLAMP(p_max_x, (real_t)-1.0, (real_t)2.0) * SIZE) + 1;
	const int to_y = (int)Math::floor(CLAMP(p_max_y, (real_t)-1.0, (real_t)2.0) * SIZE) + 1;
	if (from_x >= SIZE || from_y >= SIZE || to_x < 0 || to_y < 0) {
		return;
	}

	const uint32_t bits = (UINT32_MAX << MAX(from_x, 0)) & (UINT32_MAX >> (SIZE - 1 - MIN(to_x, SIZE - 1)));
	for (int y = MAX(from_y, 0); y <= MIN(to_y, SIZE - 1); y++) {
		rows[y] |= bits;
	}
}

void DirectionalShadowCache::CellMask::get_rects(const Size2i &p_texture_size, bool p_flip_y, LocalVector<Rect2i> &r_rects) const {
	r_rects.clear();

	uint32_t remaining[SIZE];
	int cell_count = 0;
	for (int y = 0; y < SIZE; y++) {
		remaining[y] = rows[p_flip_y ? SIZE - 1 - y : y];
		for (uint32_t bits = remaining[y]; bits != 0; bits &= bits - 1) {
			cell_count++;
		}
	}

	if (cell_count <= SIZE * SIZE * MAX_PARTIAL_COPY_AREA) {
		for (int y = 0; y < SIZE; y++) {
			while (remaining[y] != 0) {
				// Take the first run of cells in this row, and extend it over the next rows.
				int from_x = 0;
				while (!(remaining[y] & (1u << from_x))) {
					from_x++;
				}
				int to_x = from_x + 1;
				while (to_x < SIZE && (remaining[y] & (1u << to_x))) {
					to_x++;
				}
				const uint32_t bits = (UINT32_MAX << from_x) & (UINT32_MAX >> (SIZE - to_x));
				int to_y = y;
				while (to_y < SIZE && (remaining[to_y] & bits) == bits) {
					remaining[to_y] &= ~bits;
					to_y++;
				}

				// Rounded so that neighbors share an edge, whatever the size of the texture is.
				const Point2i from(from_x * p_texture_size.x / SIZE, y * p_texture_size.y / SIZE);
				const Point2i to(to_x * p_texture_size.x / SIZE, to_y * p_texture_size.y / SIZE);
				if (to.x > from.x && to.y > from.y) {
					r_rects.push_back(Rect2i(from, to - from));
				}
			}
		}
		if (r_rects.size() <= MAX_PARTIAL_COPY_RECTS) {
			return;
		}
		r_rects.clear();
	}

	r_rects.push_back(Rect2i(Point2i(), p_texture_size));
}

DirectionalShadowCache::WindowProjection DirectionalShadowCache::get_window_projection(const Cascade &p_cascade) {
	WindowProjection projection;
	const real_t scale = 0.5 / p_cascade.half_extent;
	projection.x_vec = p_cascade.basis.get_column(Vector3::AXIS_X) * scale;
	projection.y_vec = p_cascade.basis.get_column(Vector3::AXIS_Y) * scale;
	projection.x_offset = 0.5 - projection.x_vec.dot(p_cascade.center);
	projection.y_offset = 0.5 - projection.y_vec.dot(p_cascade.center);
	return projection;
}

Transform3D DirectionalShadowCache::Cascade::get_transform() const {
	return Transform3D(basis, center + basis.get_column(Vector3::AXIS_Z) * (radius + pancake_size));
}

Projection DirectionalShadowCache::Cascade::get_projection() const {
	Projection projection;
	projection.set_orthogonal(-half_extent, half_extent, -half_extent, half_extent, 0, get_depth_range());
	return projection;
}

void DirectionalShadowCache::Cascade::get_caster_planes(Plane r_planes[6]) const {
	const Vector3 x_vec = basis.get_column(Vector3::AXIS_X);
	const Vector3 y_vec = basis.get_column(Vector3::AXIS_Y);
	const Vector3 z_vec = basis.get_column(Vector3::AXIS_Z);
	const real_t x = x_vec.dot(center);
	const real_t y = y_vec.dot(center);
	const real_t z = z_vec.dot(center);

	r_planes[0] = Plane(x_vec, x + half_extent);
	r_planes[1] = Plane(-x_vec, -(x - half_extent));
	r_planes[2] = Plane(y_vec, y + half_extent);
	r_planes[3] = Plane(-y_vec, -(y - half_extent));
	r_planes[4] = Plane(z_vec, z + radius + 1e6);
	r_planes[5] = Plane(-z_vec, -(z - radius));
}

void DirectionalShadowCache::_place_window(Cascade &r_cascade, const WindowRequest &p_request) {
	r_cascade.placed = true;
	r_cascade.basis = p_request.light_basis;
	r_cascade.origin = p_request.camera_position;
	r_cascade.radius = p_request.receiver_radius * WINDOW_MARGIN;
	r_cascade.pancake_size = p_request.pancake_size;
	r_cascade.texture_size = p_request.texture_size;
	r_cascade.settings_hash = p_request.settings_hash;

	// Soft shadows sample the surroundings of a receiver.
	const real_t soft_shadow_expand = Math::tan(Math::deg_to_rad(p_request.light_angular_size)) * r_cascade.get_depth_range();
	// Two texels at each side for filtering and for the snapping below.
	r_cascade.half_extent = (r_cascade.radius + soft_shadow_expand) * p_request.texture_size / MAX(p_request.texture_size - 4.0, 1.0);

	// Keep texels at the same place in the world when the window moves, so shadow edges do not change.
	const real_t texel_size = r_cascade.get_texel_size();
	const Vector3 x_vec = r_cascade.basis.get_column(Vector3::AXIS_X);
	const Vector3 y_vec = r_cascade.basis.get_column(Vector3::AXIS_Y);
	const Vector3 z_vec = r_cascade.basis.get_column(Vector3::AXIS_Z);
	r_cascade.center = x_vec * Math::snapped(x_vec.dot(r_cascade.origin), texel_size) +
			y_vec * Math::snapped(y_vec.dot(r_cascade.origin), texel_size) +
			z_vec * z_vec.dot(r_cascade.origin);
}

void DirectionalShadowCache::_start_contents(Cascade &r_cascade, uint64_t p_frame) {
	r_cascade.content_id = ++content_id_counter;
	r_cascade.signature = 0;
	r_cascade.caster_count = 0;
	r_cascade.update_required = true;
	last_update_frame = p_frame;
}

DirectionalShadowCache::DirectionalShadowCache() {
	invalidate();
}

bool DirectionalShadowCache::acquire(RID p_viewport, int64_t p_viewport_area, RID p_light, uint64_t p_frame) {
	const bool is_owner = active && viewport == p_viewport && light == p_light;
	if (!is_owner) {
		// Another light in the same viewport never takes over, otherwise two lights would do so in turns.
		if (active && last_used_frame + 1 >= p_frame && (viewport == p_viewport || viewport_area >= p_viewport_area)) {
			return false;
		}
		invalidate();
		viewport = p_viewport;
		light = p_light;
		active = true;
	}
	viewport_area = p_viewport_area;
	last_used_frame = p_frame;
	return true;
}

bool DirectionalShadowCache::release_if_unused(uint64_t p_frame) {
	if (!active || last_used_frame + RELEASE_FRAMES >= p_frame) {
		return false;
	}
	invalidate();
	viewport = RID();
	light = RID();
	active = false;
	return true;
}

void DirectionalShadowCache::invalidate() {
	for (Cascade &cascade : cascades) {
		cascade = Cascade();
		cascade.changed_cells.set_all();
	}
}

void DirectionalShadowCache::atlas_overwritten() {
	for (Cascade &cascade : cascades) {
		cascade.changed_cells.set_all();
	}
}

const DirectionalShadowCache::Cascade &DirectionalShadowCache::prepare_cascade(int p_cascade, const WindowRequest &p_request, uint64_t p_frame) {
	Cascade &cascade = cascades[p_cascade];

	bool move_window = !cascade.placed || cascade.settings_hash != p_request.settings_hash || cascade.texture_size != p_request.texture_size || cascade.pancake_size != p_request.pancake_size;
	bool move_early = false;

	if (!move_window) {
		const real_t distance = cascade.origin.distance_to(p_request.camera_position);
		const real_t margin = cascade.radius - p_request.receiver_radius;
		// Only the direction matters. The sine is as good as the angle here, and precise for small angles.
		const real_t angle = Math::rad_to_deg(cascade.basis.get_column(Vector3::AXIS_Z).cross(p_request.light_basis.get_column(Vector3::AXIS_Z)).length());
		const bool is_opposite = cascade.basis.get_column(Vector3::AXIS_Z).dot(p_request.light_basis.get_column(Vector3::AXIS_Z)) < 0.0;
		const real_t angle_tolerance = MAX(p_request.angle_tolerance, (real_t)0.001);

		move_window = distance > margin || is_opposite || angle > angle_tolerance || cascade.radius > p_request.receiver_radius * WINDOW_MARGIN * WINDOW_MAX_OVERSIZE;
		move_early = distance > margin * EARLY_UPDATE_THRESHOLD || angle > angle_tolerance * EARLY_UPDATE_THRESHOLD;
	}

	cascade.bypassed = p_frame < cascade.bypass_until_frame;
	cascade.update_required = false;

	if (move_window || (move_early && !cascade.bypassed && last_update_frame != p_frame)) {
		_place_window(cascade, p_request);
		cascade.content_id = 0;
	}

	if (cascade.bypassed) {
		cascade.content_id = 0;
		cascade.changed_cells.set_all();
	} else if (cascade.content_id == 0) {
		_start_contents(cascade, p_frame);
	}

	return cascade;
}

DirectionalShadowCache::Step DirectionalShadowCache::finish_cascade(int p_cascade, const CasterSummary &p_casters, uint64_t p_frame) {
	Cascade &cascade = cascades[p_cascade];

	if (cascade.bypassed) {
		return STEP_DISABLED;
	}

	if (!cascade.update_required) {
		// A caster in the cache was changed, removed or hidden: its shadow must not stay.
		bool update = p_casters.cached_signature != cascade.signature || p_casters.cached_count != cascade.caster_count;

		if (!update) {
			// The shadows on screen are right, but there is something to gain from an update.
			const uint32_t visible_cached_count = p_casters.cached_count - p_casters.hidden_count;
			const uint32_t outdated_count = p_casters.static_count - visible_cached_count + p_casters.hidden_count;
			if (outdated_count > MAX(OUTDATED_CONTENT_MIN_CASTERS, cascade.caster_count / 4)) {
				update = true;
			} else if (outdated_count > 0 && p_frame >= cascade.update_frame + OUTDATED_CONTENT_FRAMES && last_update_frame != p_frame) {
				update = true;
			}
		}

		if (update) {
			_start_contents(cascade, p_frame);
		}
	}

	if (cascade.update_required) {
		if (cascade.update_frame != 0 && p_frame <= cascade.update_frame + BYPASS_UPDATE_INTERVAL) {
			cascade.update_streak++;
			if (cascade.update_streak >= BYPASS_UPDATE_STREAK) {
				cascade.update_streak = 0;
				cascade.bypass_until_frame = p_frame + BYPASS_FRAMES;
			}
		} else {
			cascade.update_streak = 0;
		}
		cascade.update_frame = p_frame;
		// All casters that are static are in the cache now, but it costs little to restore some more cells
		// than necessary in the next frame.
		cascade.restore_cells.set_all();
		cascade.changed_cells = p_casters.drawn_cells;
		return STEP_UPDATE;
	}

	cascade.restore_cells = cascade.changed_cells;
	cascade.changed_cells = p_casters.drawn_cells;
	return cascade.restore_cells.is_empty() && cascade.changed_cells.is_empty() ? STEP_REUSE : STEP_COMPOSE;
}

void DirectionalShadowCache::set_contents(int p_cascade, uint64_t p_signature, uint32_t p_caster_count) {
	Cascade &cascade = cascades[p_cascade];
	cascade.signature = p_signature;
	cascade.caster_count = p_caster_count;
}
