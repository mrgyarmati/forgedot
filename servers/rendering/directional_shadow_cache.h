/**************************************************************************/
/*  directional_shadow_cache.h                                            */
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

#include "core/math/aabb.h"
#include "core/math/basis.h"
#include "core/math/plane.h"
#include "core/math/projection.h"
#include "core/math/rect2i.h"
#include "core/math/transform_3d.h"
#include "core/math/vector2.h"
#include "core/templates/hashfuncs.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"

/// Decides, for each cascade of a DirectionalLight3D, when the shadows of static objects have to be
/// drawn again and when an earlier result can be used.
///
/// The shadow map of a cascade normally follows the camera frustum closely, so nearly every camera
/// movement changes all of its contents. A cached cascade uses a *window* instead: a square that is
/// centered on the camera, large enough for any view direction, and a bit larger than required.
/// The window stays in place until the camera gets close to its border, which means that the depth of
/// static objects in it can be kept in a second texture (the cache) and be reused for many frames.
///
/// A window that has to follow the camera needs new contents, which can take longer to draw than a frame
/// without a cache. So this starts early where possible: the contents of the new window are drawn over
/// several frames into a third texture, while the old window is still in use. This is called a *refresh*.
/// There is one at a time. When it is complete, the third texture is copied to the cache.
///
/// When an object in the cache is changed or removed, its shadow must be gone in the next frame. Only the cells
/// that it covered are cleared then, and the other casters which overlap them are drawn again. This is called
/// a *repair*. If too much of the cascade is affected, all of it is drawn anew.
///
/// This class has no knowledge of instances or of the graphics API. RendererSceneCull feeds it with
/// the camera, the light and a summary of the casters, and the renderers carry out the returned Step.
class DirectionalShadowCache {
public:
	static constexpr int MAX_CASCADES = 4;

	/// What a renderer has to do for one cascade in the current frame.
	enum Step {
		/// Not cached: clear the tile in the shadow atlas and draw all casters into it.
		STEP_DISABLED,
		/// Draw static casters into the cache, copy it to the atlas, then draw the other casters. The cache has
		/// to be cleared first if Cascade::clear_required is set. Otherwise casters are added to it, after
		/// Cascade::clear_cells were cleared.
		STEP_UPDATE,
		/// Restore the parts of the atlas that are different from the cache, then draw the other casters.
		STEP_COMPOSE,
		/// The atlas already has the right contents: draw nothing.
		STEP_REUSE,
	};

	/// The parts of a cascade that some casters cover, as a grid of cells. This allows to restore only the
	/// parts of the atlas where something was drawn on top of the cache.
	struct CellMask {
		static constexpr int SIZE = 64;
		uint64_t rows[SIZE] = {}; // One bit for each cell. Row 0 is at the bottom, bit 0 at the left, in the view of the light.

		void clear();
		void set_all();
		bool is_empty() const;
		uint32_t get_count() const;
		void merge(const CellMask &p_other);
		/// Adds a rectangle, given from 0.0 to 1.0, and a border of one cell around it.
		void add_rect(real_t p_min_x, real_t p_min_y, real_t p_max_x, real_t p_max_y);
		/// Whether `add_rect()` would add a cell that is in the mask already.
		bool overlaps_rect(real_t p_min_x, real_t p_min_y, real_t p_max_x, real_t p_max_y) const;
		/// Returns rectangles that cover the mask in a texture of the given size. `p_flip_y` puts row 0 at the end.
		void get_rects(const Size2i &p_texture_size, bool p_flip_y, LocalVector<Rect2i> &r_rects) const;

	private:
		static bool _get_range(real_t p_min_x, real_t p_min_y, real_t p_max_x, real_t p_max_y, uint64_t &r_bits, int &r_from_y, int &r_to_y);
	};

	/// Everything that determines the window of a cascade.
	struct WindowRequest {
		Vector3 camera_position;
		Basis light_basis; // Orthonormal. Light shines towards -Z.
		real_t receiver_radius = 0.0; // Distance from the camera to the farthest point that receives this cascade.
		real_t pancake_size = 0.0;
		real_t light_angular_size = 0.0; // Degrees, for soft shadows.
		real_t texture_size = 0.0; // Size of the cascade in texels.
		real_t angle_tolerance = 0.0; // Degrees that the light may turn before the shadows are drawn again.
		uint64_t settings_hash = 0; // Hash of all other settings that change the contents of the cascade.
	};

	/// Summary of the casters in the window of a cascade.
	struct CasterSummary {
		uint64_t cached_signature = 0; // Sum of the hashed change IDs of the casters that are in the cache.
		uint32_t cached_count = 0; // Casters that are in the cache and still unchanged.
		uint32_t hidden_count = 0; // The part of `cached_count` that has left its visibility range.
		uint32_t static_count = 0; // Static casters in the window that are visible, in the cache or not.
		CellMask drawn_cells; // Covered by casters which have to be drawn on top of the cache, as they affect visible receivers.

		void append(const CasterSummary &p_other) {
			cached_signature += p_other.cached_signature;
			cached_count += p_other.cached_count;
			hidden_count += p_other.hidden_count;
			static_count += p_other.static_count;
			drawn_cells.merge(p_other.drawn_cells);
		}
	};

	/// Spreads the bits of a change ID, so that sums of them are practically unique.
	static uint64_t hash_change_id(uint64_t p_id) {
		p_id += 0x9e3779b97f4a7c15;
		p_id = (p_id ^ (p_id >> 30)) * 0xbf58476d1ce4e5b9;
		p_id = (p_id ^ (p_id >> 27)) * 0x94d049bb133111eb;
		return p_id ^ (p_id >> 31);
	}

	/// The area that a cascade covers.
	struct Window {
		bool placed = false;
		Basis basis;
		Vector3 origin; // Camera position when the window was placed.
		Vector3 center; // `origin` snapped to the texel grid.
		real_t radius = 0.0; // Distance from `origin` that is covered.
		real_t half_extent = 0.0; // Half of the size of the window in the light's X and Y directions.
		real_t pancake_size = 0.0;
		real_t texture_size = 0.0;
		uint64_t settings_hash = 0;

		real_t get_depth_range() const { return radius * 2.0 + pancake_size; }
		real_t get_texel_size() const { return half_extent * 2.0 / texture_size; }
		Transform3D get_transform() const;
		Projection get_projection() const;
		/// Planes around everything that can cast a shadow into the window. There is no limit towards the light.
		void get_caster_planes(Plane r_planes[6]) const;
	};

	/// The casters that were drawn for a window.
	struct Contents {
		uint64_t id = 0; // Unique for each time that drawing starts anew, 0 if there are no valid contents.
		uint64_t signature = 0;
		uint32_t caster_count = 0;
	};

	struct Cascade : public Window {
		Contents contents;
		uint32_t content_slot = 0; // Which of the two content IDs of a caster belongs to `contents`. The other one is for a refresh.
		uint64_t update_frame = 0; // When all of the contents were replaced.
		uint64_t append_frame = 0; // When casters were added, or all of the contents were replaced.
		CellMask changed_cells; // Where the atlas is different from the cache.
		CellMask dirty_cells; // Where the cache may have shadows of casters that were changed or removed.

		// The current frame.
		bool bypassed = false;
		bool update_required = false; // All static casters have to be drawn.
		bool append_required = false; // The static casters which are not in the cache have to be added.
		bool clear_required = false; // For STEP_UPDATE.
		CellMask clear_cells; // For STEP_UPDATE without `clear_required`: what has to be cleared for a repair.
		bool swap_required = false; // The result of a refresh has to be copied to the cache, before anything else is done.
		CellMask restore_cells; // What has to be copied from the cache to the atlas.

		// To predict when a new window is required.
		real_t used_margin = 0.0; // Part of the margin or of the angle tolerance that is used up.
		real_t used_margin_per_frame = 0.0;
		bool refresh_requested = false;

		// Protection against contents that change all the time.
		uint32_t update_streak = 0;
		uint64_t bypass_until_frame = 0;
	};

	/// The static casters of a refresh are divided by their draw key, so that each frame draws a similar number
	/// of them. Instances of the same mesh have neighboring keys, as they are usually drawn together.
	static constexpr uint32_t DRAW_KEY_COUNT = 1024;
	static uint32_t get_draw_key(uint32_t p_base_index, uint32_t p_instance_index) {
		return ((hash_murmur3_one_32(p_base_index) & 127) << 3) | (hash_murmur3_one_32(p_instance_index) & 7);
	}

	static constexpr uint32_t MAX_REFRESH_STEPS = 16;

	struct Refresh {
		int cascade = -1; // -1 if there is no refresh.
		Window window;
		Contents contents;
		CellMask dirty_cells; // Like Cascade::dirty_cells. They are repaired when the result is used.
		uint64_t frame = 0; // Last frame in which this was worked on.

		// The first frame only counts the casters. Then, each step draws those which have a draw key below
		// the limit of the step and which were not drawn before.
		uint32_t available_steps = 0;
		uint32_t step_count = 0; // 0 while counting.
		uint32_t step = 0;
		uint32_t key_limits[MAX_REFRESH_STEPS] = {};

		bool is_active() const { return cascade >= 0; }
		bool is_counting() const { return step_count == 0; }
		bool is_complete() const { return step_count > 0 && step == step_count; }
		uint32_t get_key_limit() const { return step < step_count ? key_limits[step] : 0; }
	};

	/// Summary of the static casters in the window of a refresh.
	struct RefreshSummary {
		uint64_t drawn_signature = 0; // Like CasterSummary, for the casters which were drawn in earlier steps.
		uint32_t drawn_count = 0;
		bool has_key_counts = false;
		uint32_t key_counts[DRAW_KEY_COUNT] = {}; // Number of visible casters for each draw key. Only needed while counting.

		void add_key(uint32_t p_key) {
			has_key_counts = true;
			key_counts[p_key]++;
		}
		void clear();
		void append(const RefreshSummary &p_other);
	};

	/// The place of the window in the light's X and Y directions, to find the cells of a caster.
	struct WindowProjection {
		Vector3 x_vec; // Scaled so that the window has a size of 1.0.
		Vector3 y_vec;
		real_t x_offset = 0.0;
		real_t y_offset = 0.0;

		_FORCE_INLINE_ void add_aabb(const Vector3 &p_center, const Vector3 &p_half_size, CellMask &r_cells) const {
			const Vector2 position = _get_position(p_center);
			const Vector2 extent = _get_extent(p_half_size);
			r_cells.add_rect(position.x - extent.x, position.y - extent.y, position.x + extent.x, position.y + extent.y);
		}

		_FORCE_INLINE_ bool overlaps_aabb(const Vector3 &p_center, const Vector3 &p_half_size, const CellMask &p_cells) const {
			const Vector2 position = _get_position(p_center);
			const Vector2 extent = _get_extent(p_half_size);
			return p_cells.overlaps_rect(position.x - extent.x, position.y - extent.y, position.x + extent.x, position.y + extent.y);
		}

	private:
		_FORCE_INLINE_ Vector2 _get_position(const Vector3 &p_center) const {
			return Vector2(x_vec.dot(p_center) + x_offset, y_vec.dot(p_center) + y_offset);
		}
		_FORCE_INLINE_ Vector2 _get_extent(const Vector3 &p_half_size) const {
			return Vector2(x_vec.abs().dot(p_half_size), y_vec.abs().dot(p_half_size));
		}
	};
	static WindowProjection get_window_projection(const Window &p_window);

private:
	RID viewport;
	RID light;
	int64_t viewport_area = 0;
	uint64_t last_used_frame = 0;
	bool active = false;

	uint64_t content_id_counter = 0;
	uint64_t last_update_frame = 0;

	Cascade cascades[MAX_CASCADES];
	Refresh refresh;

	static void _place_window(Window &r_window, const WindowRequest &p_request);
	static real_t _get_used_margin(const Window &p_window, const WindowRequest &p_request);
	static uint32_t _get_available_steps(const Cascade &p_cascade);
	static bool _is_repair_possible(const CellMask &p_dirty_cells);
	static void _remove_from_contents(Contents &r_contents, const Window &p_window, uint64_t &r_content_id, uint64_t p_change_id, const AABB &p_aabb, CellMask &r_dirty_cells);
	void _start_contents(Cascade &r_cascade, uint64_t p_frame);
	void _start_refresh(int p_cascade, const WindowRequest &p_request, uint32_t p_available_steps, uint64_t p_frame);
	void _swap_refresh(Cascade &r_cascade, uint64_t p_frame);

public:
	DirectionalShadowCache();

	/// Asks for the use of the cache in this frame. There is a single cache, so only one light in one
	/// viewport can use it. The largest viewport wins.
	bool acquire(RID p_viewport, int64_t p_viewport_area, RID p_light, uint64_t p_frame);
	/// Frees the cache if it has not been used for a while. Returns true if that happened.
	bool release_if_unused(uint64_t p_frame);
	bool is_active() const { return active; }

	/// Forgets all contents, for example because the textures were created anew.
	void invalidate();
	/// To be called when something other than the cached cascades was drawn to the atlas.
	void atlas_overwritten();

	/// To be called before a caster is changed or removed, with the content IDs it was marked with (two for each cascade,
	/// see Cascade::content_slot) and with its change ID and bounds until now. Takes it out of the contents.
	/// This is optional: if it is not done, all of the contents are drawn again when the caster is missed.
	void remove_caster(uint64_t r_content_ids[MAX_CASCADES][2], uint64_t p_change_id, const AABB &p_aabb);

	/// First step in a frame, before culling: places the window and decides whether it needs new contents.
	/// If the result has `bypassed` set, the window must be used without the cache.
	const Cascade &prepare_cascade(int p_cascade, const WindowRequest &p_request, uint64_t p_frame);
	/// Second step in a frame, after culling. When this returns STEP_UPDATE, the caller has to mark the
	/// casters it draws with `get_cascade().contents.id` and call `add_contents()`. If Cascade::clear_cells is not
	/// empty, it also has to draw all casters in the cache that overlap them, but without counting these again.
	Step finish_cascade(int p_cascade, const CasterSummary &p_casters, uint64_t p_frame);
	void add_contents(int p_cascade, uint64_t p_signature, uint32_t p_caster_count);

	/// The refresh in progress. Read it after all cascades were prepared.
	const Refresh &get_refresh() const { return refresh; }
	/// Last step in a frame if there is a refresh. When this returns true, the caller has to draw the casters below
	/// the key limit for the window of the refresh, mark them with `get_refresh().contents.id` and call
	/// `add_refresh_contents()`. The texture has to be cleared in the first step.
	bool finish_refresh(const RefreshSummary &p_casters, uint64_t p_frame);
	void add_refresh_contents(uint64_t p_signature, uint32_t p_caster_count);

	const Cascade &get_cascade(int p_cascade) const { return cascades[p_cascade]; }
};
