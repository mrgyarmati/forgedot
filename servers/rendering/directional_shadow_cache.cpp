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
// was updated in the frame. This leaves time for a refresh.
static constexpr real_t EARLY_UPDATE_THRESHOLD = 0.6;

// With fewer casters than this, the contents are drawn at once.
static constexpr uint32_t REFRESH_MIN_CASTERS = 128;
static constexpr uint32_t REFRESH_MIN_CASTERS_PER_STEP = 64;
// One frame to count the casters, one to use the result, and one in case that the camera gets faster.
static constexpr real_t REFRESH_RESERVED_FRAMES = 3.0;
static constexpr real_t USED_MARGIN_PER_FRAME_DECAY = 0.95;

// Static casters which are not in the cache are added to it when they are more than 1/4 of the contents,
// or after this number of frames. The same limits are used to remove casters that should be hidden.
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
static constexpr uint32_t MAX_PARTIAL_COPY_RECTS = 128;

// If more of a cascade than this has shadows of changed or removed casters, it is drawn anew instead of repaired.
static constexpr float MAX_REPAIR_AREA = 0.6;

void DirectionalShadowCache::CellMask::clear() {
	for (uint64_t &row : rows) {
		row = 0;
	}
}

void DirectionalShadowCache::CellMask::set_all() {
	for (uint64_t &row : rows) {
		row = UINT64_MAX;
	}
}

bool DirectionalShadowCache::CellMask::is_empty() const {
	for (const uint64_t row : rows) {
		if (row != 0) {
			return false;
		}
	}
	return true;
}

uint32_t DirectionalShadowCache::CellMask::get_count() const {
	uint32_t count = 0;
	for (const uint64_t row : rows) {
		for (uint64_t bits = row; bits != 0; bits &= bits - 1) {
			count++;
		}
	}
	return count;
}

void DirectionalShadowCache::CellMask::merge(const CellMask &p_other) {
	for (int i = 0; i < SIZE; i++) {
		rows[i] |= p_other.rows[i];
	}
}

bool DirectionalShadowCache::CellMask::_get_range(real_t p_min_x, real_t p_min_y, real_t p_max_x, real_t p_max_y, uint64_t &r_bits, int &r_from_y, int &r_to_y) {
	// Clamp before the conversion to integers, as AABBs can be huge. The border is for the size of texels
	// and for vertices that a shader moves a bit out of the AABB.
	const int from_x = (int)Math::floor(CLAMP(p_min_x, (real_t)-1.0, (real_t)2.0) * SIZE) - 1;
	const int from_y = (int)Math::floor(CLAMP(p_min_y, (real_t)-1.0, (real_t)2.0) * SIZE) - 1;
	const int to_x = (int)Math::floor(CLAMP(p_max_x, (real_t)-1.0, (real_t)2.0) * SIZE) + 1;
	const int to_y = (int)Math::floor(CLAMP(p_max_y, (real_t)-1.0, (real_t)2.0) * SIZE) + 1;
	if (from_x >= SIZE || from_y >= SIZE || to_x < 0 || to_y < 0) {
		return false;
	}

	r_bits = (UINT64_MAX << MAX(from_x, 0)) & (UINT64_MAX >> (SIZE - 1 - MIN(to_x, SIZE - 1)));
	r_from_y = MAX(from_y, 0);
	r_to_y = MIN(to_y, SIZE - 1);
	return true;
}

void DirectionalShadowCache::CellMask::add_rect(real_t p_min_x, real_t p_min_y, real_t p_max_x, real_t p_max_y) {
	uint64_t bits;
	int from_y, to_y;
	if (_get_range(p_min_x, p_min_y, p_max_x, p_max_y, bits, from_y, to_y)) {
		for (int y = from_y; y <= to_y; y++) {
			rows[y] |= bits;
		}
	}
}

bool DirectionalShadowCache::CellMask::overlaps_rect(real_t p_min_x, real_t p_min_y, real_t p_max_x, real_t p_max_y) const {
	uint64_t bits;
	int from_y, to_y;
	if (_get_range(p_min_x, p_min_y, p_max_x, p_max_y, bits, from_y, to_y)) {
		for (int y = from_y; y <= to_y; y++) {
			if (rows[y] & bits) {
				return true;
			}
		}
	}
	return false;
}

void DirectionalShadowCache::CellMask::get_rects(const Size2i &p_texture_size, bool p_flip_y, LocalVector<Rect2i> &r_rects) const {
	r_rects.clear();

	uint64_t remaining[SIZE];
	for (int y = 0; y < SIZE; y++) {
		remaining[y] = rows[p_flip_y ? SIZE - 1 - y : y];
	}

	if (get_count() <= SIZE * SIZE * MAX_PARTIAL_COPY_AREA) {
		for (int y = 0; y < SIZE; y++) {
			while (remaining[y] != 0) {
				// Take the first run of cells in this row, and extend it over the next rows.
				int from_x = 0;
				while (!(remaining[y] & (uint64_t(1) << from_x))) {
					from_x++;
				}
				int to_x = from_x + 1;
				while (to_x < SIZE && (remaining[y] & (uint64_t(1) << to_x))) {
					to_x++;
				}
				const uint64_t bits = (UINT64_MAX << from_x) & (UINT64_MAX >> (SIZE - to_x));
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

DirectionalShadowCache::WindowProjection DirectionalShadowCache::get_window_projection(const Window &p_window) {
	WindowProjection projection;
	const real_t scale = 0.5 / p_window.half_extent;
	projection.x_vec = p_window.basis.get_column(Vector3::AXIS_X) * scale;
	projection.y_vec = p_window.basis.get_column(Vector3::AXIS_Y) * scale;
	projection.x_offset = 0.5 - projection.x_vec.dot(p_window.center);
	projection.y_offset = 0.5 - projection.y_vec.dot(p_window.center);
	return projection;
}

Transform3D DirectionalShadowCache::Window::get_transform() const {
	return Transform3D(basis, center + basis.get_column(Vector3::AXIS_Z) * (radius + pancake_size));
}

Projection DirectionalShadowCache::Window::get_projection() const {
	Projection projection;
	projection.set_orthogonal(-half_extent, half_extent, -half_extent, half_extent, 0, get_depth_range());
	return projection;
}

void DirectionalShadowCache::Window::get_caster_planes(Plane r_planes[6]) const {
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

void DirectionalShadowCache::_place_window(Window &r_window, const WindowRequest &p_request) {
	r_window.placed = true;
	r_window.basis = p_request.light_basis;
	r_window.origin = p_request.camera_position;
	r_window.radius = p_request.receiver_radius * WINDOW_MARGIN;
	r_window.pancake_size = p_request.pancake_size;
	r_window.texture_size = p_request.texture_size;
	r_window.settings_hash = p_request.settings_hash;

	// Soft shadows sample the surroundings of a receiver.
	const real_t soft_shadow_expand = Math::tan(Math::deg_to_rad(p_request.light_angular_size)) * r_window.get_depth_range();
	// Two texels at each side for filtering and for the snapping below.
	r_window.half_extent = (r_window.radius + soft_shadow_expand) * p_request.texture_size / MAX(p_request.texture_size - 4.0, 1.0);

	// Keep texels at the same place in the world when the window moves, so shadow edges do not change.
	const real_t texel_size = r_window.get_texel_size();
	const Vector3 x_vec = r_window.basis.get_column(Vector3::AXIS_X);
	const Vector3 y_vec = r_window.basis.get_column(Vector3::AXIS_Y);
	const Vector3 z_vec = r_window.basis.get_column(Vector3::AXIS_Z);
	r_window.center = x_vec * Math::snapped(x_vec.dot(r_window.origin), texel_size) +
			y_vec * Math::snapped(y_vec.dot(r_window.origin), texel_size) +
			z_vec * z_vec.dot(r_window.origin);
}

real_t DirectionalShadowCache::_get_used_margin(const Window &p_window, const WindowRequest &p_request) {
	if (!p_window.placed || p_window.settings_hash != p_request.settings_hash || p_window.texture_size != p_request.texture_size || p_window.pancake_size != p_request.pancake_size) {
		return Math::INF;
	}
	const real_t margin = p_window.radius - p_request.receiver_radius;
	if (margin <= 0.0 || p_window.radius > p_request.receiver_radius * WINDOW_MARGIN * WINDOW_MAX_OVERSIZE) {
		return Math::INF;
	}

	// Only the direction of the light matters. The sine is as good as the angle here, and precise for small angles.
	const Vector3 window_direction = p_window.basis.get_column(Vector3::AXIS_Z);
	const Vector3 light_direction = p_request.light_basis.get_column(Vector3::AXIS_Z);
	if (window_direction.dot(light_direction) < 0.0) {
		return Math::INF;
	}
	const real_t angle = Math::rad_to_deg(window_direction.cross(light_direction).length());
	return MAX(p_window.origin.distance_to(p_request.camera_position) / margin, angle / MAX(p_request.angle_tolerance, (real_t)0.001));
}

uint32_t DirectionalShadowCache::_get_available_steps(const Cascade &p_cascade) {
	const real_t frames = (1.0 - p_cascade.used_margin) / MAX(p_cascade.used_margin_per_frame, (real_t)1e-6);
	return (uint32_t)CLAMP(frames - REFRESH_RESERVED_FRAMES, (real_t)0.0, (real_t)MAX_REFRESH_STEPS);
}

bool DirectionalShadowCache::_is_repair_possible(const CellMask &p_dirty_cells) {
	return p_dirty_cells.get_count() <= CellMask::SIZE * CellMask::SIZE * MAX_REPAIR_AREA;
}

void DirectionalShadowCache::_remove_from_contents(Contents &r_contents, const Window &p_window, uint64_t &r_content_id, uint64_t p_change_id, const AABB &p_aabb, CellMask &r_dirty_cells) {
	if (r_contents.id == 0 || r_content_id != r_contents.id) {
		return;
	}
	r_content_id = 0;
	r_contents.signature -= hash_change_id(p_change_id);
	r_contents.caster_count--;
	get_window_projection(p_window).add_aabb(p_aabb.get_center(), p_aabb.size * 0.5, r_dirty_cells);
}

void DirectionalShadowCache::_start_contents(Cascade &r_cascade, uint64_t p_frame) {
	r_cascade.contents = Contents();
	r_cascade.contents.id = ++content_id_counter;
	r_cascade.dirty_cells.clear();
	r_cascade.update_required = true;
	r_cascade.append_required = false;
	r_cascade.swap_required = false;
	r_cascade.refresh_requested = false;
	last_update_frame = p_frame;
}

void DirectionalShadowCache::_start_refresh(int p_cascade, const WindowRequest &p_request, uint32_t p_available_steps, uint64_t p_frame) {
	refresh = Refresh();
	refresh.cascade = p_cascade;
	_place_window(refresh.window, p_request);
	refresh.contents.id = ++content_id_counter;
	refresh.available_steps = p_available_steps;
	refresh.frame = p_frame;
}

void DirectionalShadowCache::_swap_refresh(Cascade &r_cascade, uint64_t p_frame) {
	static_cast<Window &>(r_cascade) = refresh.window;
	r_cascade.contents = refresh.contents;
	r_cascade.dirty_cells = refresh.dirty_cells;
	r_cascade.content_slot = 1 - r_cascade.content_slot;
	r_cascade.swap_required = true;
	r_cascade.append_required = !refresh.is_complete();
	r_cascade.refresh_requested = false;
	r_cascade.update_frame = p_frame;
	r_cascade.append_frame = p_frame;
	last_update_frame = p_frame;
	refresh = Refresh();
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
	refresh = Refresh();
}

void DirectionalShadowCache::atlas_overwritten() {
	for (Cascade &cascade : cascades) {
		cascade.changed_cells.set_all();
	}
}

void DirectionalShadowCache::remove_caster(uint64_t r_content_ids[MAX_CASCADES][2], uint64_t p_change_id, const AABB &p_aabb) {
	if (!active) {
		return;
	}
	for (int i = 0; i < MAX_CASCADES; i++) {
		Cascade &cascade = cascades[i];
		_remove_from_contents(cascade.contents, cascade, r_content_ids[i][cascade.content_slot], p_change_id, p_aabb, cascade.dirty_cells);
		if (refresh.cascade == i) {
			_remove_from_contents(refresh.contents, refresh.window, r_content_ids[i][1 - cascade.content_slot], p_change_id, p_aabb, refresh.dirty_cells);
		}
	}
}

const DirectionalShadowCache::Cascade &DirectionalShadowCache::prepare_cascade(int p_cascade, const WindowRequest &p_request, uint64_t p_frame) {
	Cascade &cascade = cascades[p_cascade];

	// Movement can come in steps, such as with physics ticks, so the highest speed is only forgotten slowly.
	const real_t used_margin = _get_used_margin(cascade, p_request);
	cascade.used_margin_per_frame *= USED_MARGIN_PER_FRAME_DECAY;
	if (Math::is_finite(used_margin) && Math::is_finite(cascade.used_margin)) {
		cascade.used_margin_per_frame = MAX(cascade.used_margin_per_frame, used_margin - cascade.used_margin);
	}
	cascade.used_margin = used_margin;

	cascade.bypassed = p_frame < cascade.bypass_until_frame;
	cascade.update_required = false;
	cascade.append_required = false;
	cascade.clear_required = false;
	cascade.swap_required = false;

	// When a repair is not worth it, all contents have to be new anyway.
	bool move_window = used_margin > 1.0 || (cascade.contents.id != 0 && !_is_repair_possible(cascade.dirty_cells));
	bool move_early = !cascade.bypassed && (used_margin > EARLY_UPDATE_THRESHOLD || cascade.refresh_requested);

	if (refresh.cascade == p_cascade) {
		const real_t refresh_used_margin = _get_used_margin(refresh.window, p_request);
		if (cascade.bypassed || cascade.contents.id == 0 || refresh_used_margin > 1.0 || !_is_repair_possible(refresh.dirty_cells)) {
			refresh = Refresh();
		} else if (refresh.is_complete() || (move_window && refresh.step > 0)) {
			// If the refresh is needed before it is complete, the rest is drawn in this frame.
			_swap_refresh(cascade, p_frame);
			cascade.used_margin = refresh_used_margin;
			move_window = false;
			move_early = false;
		} else if (move_window) {
			refresh = Refresh();
		} else {
			move_early = false; // Already in progress.
		}
	}

	if (move_early && !move_window && cascade.contents.caster_count >= REFRESH_MIN_CASTERS) {
		const uint32_t available_steps = _get_available_steps(cascade);
		if (available_steps >= 2) {
			// A refresh that nobody works on belongs to a cascade that does not exist anymore.
			if (!refresh.is_active() || refresh.frame + 1 < p_frame) {
				_start_refresh(p_cascade, p_request, available_steps, p_frame);
			}
			move_early = false; // Another cascade may have to finish first.
		}
	}

	if (move_window || (move_early && last_update_frame != p_frame)) {
		_place_window(cascade, p_request);
		cascade.used_margin = 0.0;
		cascade.contents.id = 0;
	}

	if (cascade.bypassed) {
		cascade.contents.id = 0;
		cascade.changed_cells.set_all();
	} else if (cascade.contents.id == 0) {
		_start_contents(cascade, p_frame);
	} else if (!cascade.dirty_cells.is_empty()) {
		cascade.append_required = true;
	}

	return cascade;
}

DirectionalShadowCache::Step DirectionalShadowCache::finish_cascade(int p_cascade, const CasterSummary &p_casters, uint64_t p_frame) {
	Cascade &cascade = cascades[p_cascade];

	if (cascade.bypassed) {
		return STEP_DISABLED;
	}

	if (!cascade.update_required) {
		if (p_casters.cached_signature != cascade.contents.signature || p_casters.cached_count != cascade.contents.caster_count) {
			// A caster in the cache was changed or is not found anymore: its shadow must not stay.
			_start_contents(cascade, p_frame);
			if (refresh.cascade == p_cascade) {
				refresh = Refresh(); // Most likely it has the same caster.
			}
		} else {
			// The shadows on screen are right, but there is something to gain from an update.
			const uint32_t many = MAX(OUTDATED_CONTENT_MIN_CASTERS, cascade.contents.caster_count / 4);
			const uint32_t added_count = p_casters.static_count - (p_casters.cached_count - p_casters.hidden_count);

			if (added_count > many || (added_count > 0 && p_frame >= cascade.append_frame + OUTDATED_CONTENT_FRAMES && last_update_frame != p_frame)) {
				cascade.append_required = true;
			}
			if (p_casters.hidden_count > many || (p_casters.hidden_count > 0 && p_frame >= cascade.update_frame + OUTDATED_CONTENT_FRAMES && last_update_frame != p_frame)) {
				// Casters can only be removed by drawing the others again.
				if (cascade.contents.caster_count >= REFRESH_MIN_CASTERS) {
					cascade.refresh_requested = true;
				} else {
					_start_contents(cascade, p_frame);
				}
			}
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
	}

	if (cascade.update_required || cascade.append_required) {
		cascade.append_frame = p_frame;
		last_update_frame = p_frame;
		cascade.clear_required = cascade.update_required;
		cascade.clear_cells = cascade.dirty_cells; // Empty if all of the contents are new.
		cascade.dirty_cells.clear();
		// All casters that are static are in the cache now, but it costs little to restore some more cells
		// than necessary in the next frame.
		cascade.restore_cells.set_all();
		cascade.changed_cells = p_casters.drawn_cells;
		return STEP_UPDATE;
	}

	if (cascade.swap_required) {
		cascade.changed_cells.set_all();
	}
	cascade.restore_cells = cascade.changed_cells;
	cascade.changed_cells = p_casters.drawn_cells;
	return cascade.restore_cells.is_empty() && cascade.changed_cells.is_empty() ? STEP_REUSE : STEP_COMPOSE;
}

void DirectionalShadowCache::add_contents(int p_cascade, uint64_t p_signature, uint32_t p_caster_count) {
	Contents &contents = cascades[p_cascade].contents;
	contents.signature += p_signature;
	contents.caster_count += p_caster_count;
}

bool DirectionalShadowCache::finish_refresh(const RefreshSummary &p_casters, uint64_t p_frame) {
	if (!refresh.is_active() || refresh.is_complete()) {
		return false;
	}
	refresh.frame = p_frame;

	if (refresh.is_counting()) {
		uint32_t remaining = 0;
		for (const uint32_t count : p_casters.key_counts) {
			remaining += count;
		}

		uint32_t remaining_steps = CLAMP(Math::division_round_up(remaining, REFRESH_MIN_CASTERS_PER_STEP), 1u, refresh.available_steps);
		uint32_t step_casters = 0;
		for (uint32_t key = 0; key < DRAW_KEY_COUNT && remaining_steps > 1; key++) {
			step_casters += p_casters.key_counts[key];
			if (step_casters * remaining_steps >= remaining) {
				refresh.key_limits[refresh.step_count++] = key + 1;
				remaining -= step_casters;
				step_casters = 0;
				remaining_steps--;
				if (remaining == 0) {
					break;
				}
			}
		}
		if (remaining > 0 || refresh.step_count == 0) {
			refresh.step_count++;
		}
		// Includes casters that become static in the meantime.
		refresh.key_limits[refresh.step_count - 1] = DRAW_KEY_COUNT;
		return false;
	}

	if (p_casters.drawn_signature != refresh.contents.signature || p_casters.drawn_count != refresh.contents.caster_count) {
		// One of the casters that are already drawn was changed or removed.
		refresh = Refresh();
		return false;
	}
	return true;
}

void DirectionalShadowCache::add_refresh_contents(uint64_t p_signature, uint32_t p_caster_count) {
	refresh.contents.signature += p_signature;
	refresh.contents.caster_count += p_caster_count;
	refresh.step++;
}

void DirectionalShadowCache::RefreshSummary::clear() {
	drawn_signature = 0;
	drawn_count = 0;
	if (has_key_counts) {
		has_key_counts = false;
		memset(key_counts, 0, sizeof(key_counts));
	}
}

void DirectionalShadowCache::RefreshSummary::append(const RefreshSummary &p_other) {
	drawn_signature += p_other.drawn_signature;
	drawn_count += p_other.drawn_count;
	if (p_other.has_key_counts) {
		has_key_counts = true;
		for (uint32_t i = 0; i < DRAW_KEY_COUNT; i++) {
			key_counts[i] += p_other.key_counts[i];
		}
	}
}
