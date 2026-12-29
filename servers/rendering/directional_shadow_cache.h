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

#include "core/math/basis.h"
#include "core/math/plane.h"
#include "core/math/projection.h"
#include "core/math/rect2i.h"
#include "core/math/transform_3d.h"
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
/// This class has no knowledge of instances or of the graphics API. RendererSceneCull feeds it with
/// the camera, the light and a summary of the casters, and the renderers carry out the returned Step.
class DirectionalShadowCache {
public:
	static constexpr int MAX_CASCADES = 4;

	/// What a renderer has to do for one cascade in the current frame.
	enum Step {
		/// Not cached: clear the tile in the shadow atlas and draw all casters into it.
		STEP_DISABLED,
		/// Draw the static casters into the cache, copy it to the atlas, then draw the other casters.
		STEP_UPDATE,
		/// Restore the parts of the atlas that are different from the cache, then draw the other casters.
		STEP_COMPOSE,
		/// The atlas already has the right contents: draw nothing.
		STEP_REUSE,
	};

	/// The parts of a cascade that some casters cover, as a grid of cells. This allows to restore only the
	/// parts of the atlas where something was drawn on top of the cache.
	struct CellMask {
		static constexpr int SIZE = 32;
		uint32_t rows[SIZE] = {}; // One bit for each cell. Row 0 is at the bottom, bit 0 at the left, in the view of the light.

		void clear();
		void set_all();
		bool is_empty() const;
		void merge(const CellMask &p_other);
		/// Adds a rectangle, given from 0.0 to 1.0, and a border of one cell around it.
		void add_rect(real_t p_min_x, real_t p_min_y, real_t p_max_x, real_t p_max_y);
		/// Returns rectangles that cover the mask in a texture of the given size. `p_flip_y` puts row 0 at the end.
		void get_rects(const Size2i &p_texture_size, bool p_flip_y, LocalVector<Rect2i> &r_rects) const;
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

	struct Cascade {
		// Window.
		bool placed = false;
		Basis basis;
		Vector3 origin; // Camera position when the window was placed.
		Vector3 center; // `origin` snapped to the texel grid.
		real_t radius = 0.0; // Distance from `origin` that is covered.
		real_t half_extent = 0.0; // Half of the size of the window in the light's X and Y directions.
		real_t pancake_size = 0.0;
		real_t texture_size = 0.0;
		uint64_t settings_hash = 0;

		// Contents.
		uint64_t content_id = 0; // Unique for each time that the cache is drawn, 0 if there are no valid contents.
		uint64_t signature = 0;
		uint32_t caster_count = 0;
		uint64_t update_frame = 0;
		CellMask changed_cells; // Where the atlas is different from the cache.

		// The current frame.
		bool bypassed = false;
		bool update_required = false;
		CellMask restore_cells; // What has to be copied from the cache to the atlas.

		// Protection against contents that change all the time.
		uint32_t update_streak = 0;
		uint64_t bypass_until_frame = 0;

		real_t get_depth_range() const { return radius * 2.0 + pancake_size; }
		real_t get_texel_size() const { return half_extent * 2.0 / texture_size; }
		Transform3D get_transform() const;
		Projection get_projection() const;
		/// Planes around everything that can cast a shadow into the window. There is no limit towards the light.
		void get_caster_planes(Plane r_planes[6]) const;
	};

	/// The place of the window in the light's X and Y directions, to find the cells of a caster.
	struct WindowProjection {
		Vector3 x_vec; // Scaled so that the window has a size of 1.0.
		Vector3 y_vec;
		real_t x_offset = 0.0;
		real_t y_offset = 0.0;

		_FORCE_INLINE_ void add_aabb(const Vector3 &p_center, const Vector3 &p_half_size, CellMask &r_cells) const {
			const real_t x = x_vec.dot(p_center) + x_offset;
			const real_t y = y_vec.dot(p_center) + y_offset;
			const real_t extent_x = x_vec.abs().dot(p_half_size);
			const real_t extent_y = y_vec.abs().dot(p_half_size);
			r_cells.add_rect(x - extent_x, y - extent_y, x + extent_x, y + extent_y);
		}
	};
	static WindowProjection get_window_projection(const Cascade &p_cascade);

private:
	RID viewport;
	RID light;
	int64_t viewport_area = 0;
	uint64_t last_used_frame = 0;
	bool active = false;

	uint64_t content_id_counter = 0;
	uint64_t last_update_frame = 0;

	Cascade cascades[MAX_CASCADES];

	void _place_window(Cascade &r_cascade, const WindowRequest &p_request);
	void _start_contents(Cascade &r_cascade, uint64_t p_frame);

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

	/// First step in a frame, before culling: places the window and decides whether it needs new contents.
	/// If the result has `bypassed` set, the window must be used without the cache.
	const Cascade &prepare_cascade(int p_cascade, const WindowRequest &p_request, uint64_t p_frame);
	/// Second step in a frame, after culling. When this returns STEP_UPDATE, the caller has to mark the
	/// casters it draws with `get_cascade().content_id` and call `set_contents()`.
	Step finish_cascade(int p_cascade, const CasterSummary &p_casters, uint64_t p_frame);
	void set_contents(int p_cascade, uint64_t p_signature, uint32_t p_caster_count);

	const Cascade &get_cascade(int p_cascade) const { return cascades[p_cascade]; }
};
