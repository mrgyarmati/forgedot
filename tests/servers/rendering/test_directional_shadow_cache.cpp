/**************************************************************************/
/*  test_directional_shadow_cache.cpp                                     */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_directional_shadow_cache)

#include "core/math/random_pcg.h"
#include "core/templates/hash_map.h"
#include "servers/rendering/directional_shadow_cache.h"

namespace TestDirectionalShadowCache {

static const RID viewport_a = RID::from_uint64(1);
static const RID viewport_b = RID::from_uint64(2);
static const RID light_a = RID::from_uint64(3);
static const RID light_b = RID::from_uint64(4);

static DirectionalShadowCache::WindowRequest make_request(const Vector3 &p_camera = Vector3(), real_t p_light_degrees = 45.0) {
	DirectionalShadowCache::WindowRequest request;
	request.camera_position = p_camera;
	request.light_basis = Basis(Vector3(1, 0, 0), -Math::deg_to_rad(p_light_degrees));
	request.receiver_radius = 100.0;
	request.pancake_size = 20.0;
	request.texture_size = 1024.0;
	request.angle_tolerance = 0.1;
	return request;
}

static DirectionalShadowCache::CasterSummary make_casters(uint32_t p_cached, uint32_t p_static = 0, uint32_t p_drawn = 0) {
	DirectionalShadowCache::CasterSummary casters;
	for (uint32_t i = 0; i < p_cached; i++) {
		casters.cached_signature += DirectionalShadowCache::hash_change_id(i);
	}
	casters.cached_count = p_cached;
	casters.static_count = MAX(p_cached, p_static);
	for (uint32_t i = 0; i < p_drawn; i++) {
		casters.drawn_cells.add_rect(0.5, 0.5, 0.51, 0.51);
	}
	return casters;
}

/// Runs one frame with a single cascade, like RendererSceneCull does.
static DirectionalShadowCache::Step run_frame(DirectionalShadowCache &r_cache, uint64_t p_frame, const DirectionalShadowCache::WindowRequest &p_request, const DirectionalShadowCache::CasterSummary &p_casters) {
	r_cache.prepare_cascade(0, p_request, p_frame);
	const DirectionalShadowCache::Step step = r_cache.finish_cascade(0, p_casters, p_frame);
	if (step == DirectionalShadowCache::STEP_UPDATE) {
		r_cache.add_contents(0, p_casters.cached_signature, p_casters.cached_count);
	}
	return step;
}

TEST_CASE("[DirectionalShadowCache] Static scenes are drawn once") {
	DirectionalShadowCache cache;
	const DirectionalShadowCache::CasterSummary casters = make_casters(10);

	CHECK(run_frame(cache, 1, make_request(), casters) == DirectionalShadowCache::STEP_UPDATE);
	for (uint64_t frame = 2; frame < 500; frame++) {
		CHECK(run_frame(cache, frame, make_request(), casters) == DirectionalShadowCache::STEP_REUSE);
	}
}

TEST_CASE("[DirectionalShadowCache] Other casters are drawn on top of the cache") {
	DirectionalShadowCache cache;
	run_frame(cache, 1, make_request(), make_casters(10));
	run_frame(cache, 2, make_request(), make_casters(10));

	CHECK(run_frame(cache, 3, make_request(), make_casters(10, 10, 1)) == DirectionalShadowCache::STEP_COMPOSE);
	CHECK(run_frame(cache, 4, make_request(), make_casters(10, 10, 1)) == DirectionalShadowCache::STEP_COMPOSE);
	CHECK_MESSAGE(run_frame(cache, 5, make_request(), make_casters(10)) == DirectionalShadowCache::STEP_COMPOSE, "The last moving shadow has to be removed.");
	CHECK(run_frame(cache, 6, make_request(), make_casters(10)) == DirectionalShadowCache::STEP_REUSE);

	cache.atlas_overwritten();
	CHECK(run_frame(cache, 7, make_request(), make_casters(10)) == DirectionalShadowCache::STEP_COMPOSE);
	CHECK(run_frame(cache, 8, make_request(), make_casters(10)) == DirectionalShadowCache::STEP_REUSE);

	cache.invalidate();
	CHECK(run_frame(cache, 9, make_request(), make_casters(10)) == DirectionalShadowCache::STEP_UPDATE);
}

TEST_CASE("[DirectionalShadowCache] Changes of cached casters cause an update at once") {
	DirectionalShadowCache cache;
	run_frame(cache, 1, make_request(), make_casters(10));
	run_frame(cache, 2, make_request(), make_casters(10));

	SUBCASE("Removed or moved") {
		CHECK(run_frame(cache, 3, make_request(), make_casters(9)) == DirectionalShadowCache::STEP_UPDATE);
	}

	SUBCASE("Replaced by another one") {
		DirectionalShadowCache::CasterSummary casters = make_casters(10);
		casters.cached_signature += 1;
		CHECK(run_frame(cache, 3, make_request(), casters) == DirectionalShadowCache::STEP_UPDATE);
	}

	SUBCASE("Changed settings") {
		DirectionalShadowCache::WindowRequest request = make_request();
		request.settings_hash = 1;
		CHECK(run_frame(cache, 3, request, make_casters(10)) == DirectionalShadowCache::STEP_UPDATE);
	}
}

TEST_CASE("[DirectionalShadowCache] Additional static casters are added later") {
	DirectionalShadowCache cache;
	run_frame(cache, 1, make_request(), make_casters(100));

	SUBCASE("Few of them wait") {
		uint64_t frame = 2;
		while (run_frame(cache, frame, make_request(), make_casters(100, 101, 1)) == DirectionalShadowCache::STEP_COMPOSE) {
			frame++;
			REQUIRE(frame < 1000);
		}
		CHECK(frame > 30);
	}

	SUBCASE("Many of them do not") {
		CHECK(run_frame(cache, 2, make_request(), make_casters(100, 200, 100)) == DirectionalShadowCache::STEP_UPDATE);
	}

	SUBCASE("Casters that left their visibility range") {
		DirectionalShadowCache::CasterSummary casters = make_casters(100);
		casters.static_count = 99;
		casters.hidden_count = 1;
		CHECK(run_frame(cache, 2, make_request(), casters) == DirectionalShadowCache::STEP_REUSE);
		CHECK(run_frame(cache, 200, make_request(), casters) == DirectionalShadowCache::STEP_UPDATE);
	}
}

TEST_CASE("[DirectionalShadowCache] The window always covers the receivers") {
	DirectionalShadowCache cache;
	const DirectionalShadowCache::CasterSummary casters = make_casters(10);
	int updates = 0;

	for (uint64_t frame = 1; frame < 1000; frame++) {
		const Vector3 camera(frame * 0.2, Math::sin(frame * 0.05) * 4.0, frame * -0.13);
		const DirectionalShadowCache::WindowRequest request = make_request(camera);
		if (run_frame(cache, frame, request, casters) == DirectionalShadowCache::STEP_UPDATE) {
			updates++;
		}

		const DirectionalShadowCache::Cascade &cascade = cache.get_cascade(0);
		const Transform3D to_light = cascade.get_transform().affine_inverse();
		const Projection projection = cascade.get_projection();
		Plane planes[6];
		cascade.get_caster_planes(planes);

		const Vector3 directions[6] = { Vector3(1, 0, 0), Vector3(-1, 0, 0), Vector3(0, 1, 0), Vector3(0, -1, 0), Vector3(0, 0, 1), Vector3(0, 0, -1) };
		for (const Vector3 &direction : directions) {
			const Vector3 receiver = camera + cascade.basis.xform(direction) * request.receiver_radius;
			const Vector3 clip = projection.xform(to_light.xform(receiver));
			CHECK(Math::abs(clip.x) <= 1.0);
			CHECK(Math::abs(clip.y) <= 1.0);
			CHECK(Math::abs(clip.z) <= 1.0);
			for (const Plane &plane : planes) {
				CHECK_FALSE(plane.is_point_over(receiver));
			}
		}
	}

	CHECK_MESSAGE(updates < 60, "Movement of the camera must not cause an update in every frame.");
}

TEST_CASE("[DirectionalShadowCache] Texels stay in place when the window moves") {
	DirectionalShadowCache cache;
	cache.prepare_cascade(0, make_request(), 1);
	const DirectionalShadowCache::Cascade first = cache.get_cascade(0);
	cache.prepare_cascade(0, make_request(Vector3(33.3, 5.5, -71.7)), 2);
	const DirectionalShadowCache::Cascade second = cache.get_cascade(0);

	REQUIRE(first.center != second.center);
	CHECK(first.get_texel_size() == doctest::Approx(second.get_texel_size()));
	for (int axis = 0; axis < 2; axis++) {
		const real_t texels = first.basis.get_column(axis).dot(second.center - first.center) / first.get_texel_size();
		CHECK(Math::abs(texels - Math::round(texels)) < 0.01);
	}
}

TEST_CASE("[DirectionalShadowCache] Rotation of the light") {
	DirectionalShadowCache cache;
	const DirectionalShadowCache::CasterSummary casters = make_casters(10);
	run_frame(cache, 1, make_request(Vector3(), 45.0), casters);
	run_frame(cache, 2, make_request(Vector3(), 45.0), casters);

	CHECK(run_frame(cache, 3, make_request(Vector3(), 45.05), casters) == DirectionalShadowCache::STEP_REUSE);
	CHECK(cache.get_cascade(0).basis.is_equal_approx(make_request(Vector3(), 45.0).light_basis));
	CHECK(run_frame(cache, 4, make_request(Vector3(), 45.2), casters) == DirectionalShadowCache::STEP_UPDATE);
	CHECK(cache.get_cascade(0).basis.is_equal_approx(make_request(Vector3(), 45.2).light_basis));
	CHECK(run_frame(cache, 50, make_request(Vector3(), 225.2), casters) == DirectionalShadowCache::STEP_UPDATE);
}

TEST_CASE("[DirectionalShadowCache] The cache is not used if everything changes all the time") {
	DirectionalShadowCache cache;
	int updates = 0;
	int bypassed = 0;
	for (uint64_t frame = 1; frame <= 300; frame++) {
		const DirectionalShadowCache::Step step = run_frame(cache, frame, make_request(Vector3(), 20.0 + frame * 0.2), make_casters(10));
		updates += step == DirectionalShadowCache::STEP_UPDATE;
		bypassed += step == DirectionalShadowCache::STEP_DISABLED;
	}
	CHECK(updates + bypassed == 300);
	CHECK(updates < 60);

	// It is used again once this ends.
	uint64_t frame = 301;
	while (run_frame(cache, frame, make_request(), make_casters(10)) != DirectionalShadowCache::STEP_REUSE) {
		frame++;
		REQUIRE(frame < 500);
	}
}

TEST_CASE("[DirectionalShadowCache] Updates of several cascades are spread") {
	DirectionalShadowCache cache;
	int max_updates = 0;
	for (uint64_t frame = 1; frame < 400; frame++) {
		int updates = 0;
		for (int i = 0; i < DirectionalShadowCache::MAX_CASCADES; i++) {
			// Turns by less than the difference between the early and the latest update in four frames.
			cache.prepare_cascade(i, make_request(Vector3(), 20.0 + frame * 0.005), frame);
			if (cache.finish_cascade(i, make_casters(10), frame) == DirectionalShadowCache::STEP_UPDATE) {
				const DirectionalShadowCache::CasterSummary casters = make_casters(10);
				cache.add_contents(i, casters.cached_signature, casters.cached_count);
				updates++;
			}
		}
		if (frame > 1) {
			max_updates = MAX(max_updates, updates);
		}
	}
	CHECK(max_updates == 1);
}

/// A scene with one cascade. It does the same as RendererSceneCull and the renderers, with lists of casters
/// in place of textures.
struct FakeScene {
	struct Caster {
		Vector3 position;
		uint64_t change_id = 0;
		uint32_t mesh = 0;
		bool visible = true;
		bool removed = false;
		uint64_t content_ids[DirectionalShadowCache::MAX_CASCADES][2] = {};
	};
	LocalVector<Caster> casters;
	uint64_t change_counter = 0;

	DirectionalShadowCache cache;
	struct Shadow {
		uint64_t change_id = 0; // Of the caster when it was drawn.
		DirectionalShadowCache::CellMask cells; // Those of its cells that were not cleared since.
	};
	typedef HashMap<uint32_t, Shadow> Texture;
	Texture cache_texture;
	Texture refresh_texture;
	uint64_t frame = 0;

	// Results of the last frame.
	DirectionalShadowCache::Step step = DirectionalShadowCache::STEP_DISABLED;
	uint32_t drawn_count = 0;
	bool swapped = false;
	int wrong_shadows = 0;

	static constexpr real_t CASTER_SIZE = 4.0;

	FakeScene(uint32_t p_count, uint32_t p_mesh_count, real_t p_extent) {
		cache.acquire(viewport_a, 100, light_a, 1);
		RandomPCG random(1);
		casters.resize(p_count);
		for (Caster &caster : casters) {
			caster.position = Vector3(random.random(-p_extent, p_extent), 0, random.random(-p_extent, p_extent));
			caster.mesh = random.rand(p_mesh_count);
			caster.change_id = ++change_counter;
		}
	}

	void remove_from_cache(Caster &r_caster) {
		const Vector3 size(CASTER_SIZE, CASTER_SIZE, CASTER_SIZE);
		cache.remove_caster(r_caster.content_ids, r_caster.change_id, AABB(r_caster.position - size * 0.5, size));
	}

	void remove(uint32_t p_index) {
		remove_from_cache(casters[p_index]);
		casters[p_index].removed = true;
	}

	void move(uint32_t p_index, const Vector3 &p_position) {
		Caster &caster = casters[p_index];
		remove_from_cache(caster);
		caster.position = p_position;
		caster.change_id = ++change_counter;
		caster.removed = false;
	}

	/// The cells of a caster in the shadow map, without the additional border.
	static DirectionalShadowCache::CellMask get_covered_cells(const DirectionalShadowCache::Window &p_window, const Vector3 &p_position) {
		// Another way than WindowProjection, to check that as well.
		const Transform3D to_light = p_window.get_transform().affine_inverse();
		const Projection projection = p_window.get_projection();
		Rect2 rect;
		for (int i = 0; i < 8; i++) {
			const Vector3 corner = p_position + Vector3(i & 1 ? 0.5 : -0.5, i & 2 ? 0.5 : -0.5, i & 4 ? 0.5 : -0.5) * CASTER_SIZE;
			const Vector3 clip = projection.xform(to_light.xform(corner));
			const Vector2 point = Vector2(clip.x, clip.y) * 0.5 + Vector2(0.5, 0.5);
			if (i == 0) {
				rect.position = point;
			} else {
				rect.expand_to(point);
			}
		}
		constexpr int SIZE = DirectionalShadowCache::CellMask::SIZE;
		DirectionalShadowCache::CellMask cells;
		for (int y = MAX((int)Math::floor(rect.position.y * SIZE), 0); y <= MIN((int)Math::floor(rect.get_end().y * SIZE), SIZE - 1); y++) {
			for (int x = MAX((int)Math::floor(rect.position.x * SIZE), 0); x <= MIN((int)Math::floor(rect.get_end().x * SIZE), SIZE - 1); x++) {
				cells.rows[y] |= uint64_t(1) << x;
			}
		}
		return cells;
	}

	static bool is_inside(const DirectionalShadowCache::Window &p_window, const Vector3 &p_position) {
		Plane planes[6];
		p_window.get_caster_planes(planes);
		for (const Plane &plane : planes) {
			if (plane.is_point_over(p_position)) {
				return false;
			}
		}
		return true;
	}

	static Shadow draw_shadow(const DirectionalShadowCache::Window &p_window, const Caster &p_caster) {
		Shadow shadow;
		shadow.change_id = p_caster.change_id;
		shadow.cells = get_covered_cells(p_window, p_caster.position);
		return shadow;
	}

	void draw(const DirectionalShadowCache::WindowRequest &p_request) {
		frame++;
		cache.prepare_cascade(0, p_request, frame);
		const DirectionalShadowCache::Cascade &cascade = cache.get_cascade(0);
		const DirectionalShadowCache::Refresh &refresh = cache.get_refresh();

		DirectionalShadowCache::CasterSummary summary;
		DirectionalShadowCache::RefreshSummary refresh_summary;
		LocalVector<uint32_t> static_casters;
		LocalVector<uint32_t> uncached_casters;
		LocalVector<uint32_t> refresh_casters;
		LocalVector<uint32_t> repair_casters;
		const DirectionalShadowCache::WindowProjection projection = DirectionalShadowCache::get_window_projection(cascade);
		for (uint32_t i = 0; i < casters.size(); i++) {
			const Caster &caster = casters[i];
			if (caster.removed) {
				continue;
			}
			const uint64_t hash = DirectionalShadowCache::hash_change_id(caster.change_id);
			if (is_inside(cascade, caster.position)) {
				const bool is_cached = !cascade.update_required && caster.content_ids[0][cascade.content_slot] == cascade.contents.id;
				if (is_cached) {
					const Vector3 half_size = Vector3(CASTER_SIZE, CASTER_SIZE, CASTER_SIZE) * 0.5;
					if (projection.overlaps_aabb(caster.position, half_size, cascade.dirty_cells)) {
						repair_casters.push_back(i);
					}
					summary.cached_signature += hash;
					summary.cached_count++;
					summary.hidden_count += !caster.visible;
				}
				if (caster.visible) {
					summary.static_count++;
					static_casters.push_back(i);
					if (!is_cached) {
						uncached_casters.push_back(i);
						summary.drawn_cells.add_rect(0.5, 0.5, 0.5, 0.5);
					}
				}
			}
			if (refresh.is_active() && is_inside(refresh.window, caster.position)) {
				const uint32_t key = DirectionalShadowCache::get_draw_key(caster.mesh, i);
				if (caster.content_ids[0][1 - cascade.content_slot] == refresh.contents.id) {
					refresh_summary.drawn_signature += hash;
					refresh_summary.drawn_count++;
				} else if (caster.visible && refresh.is_counting()) {
					refresh_summary.add_key(key);
				} else if (caster.visible && key < refresh.get_key_limit()) {
					refresh_casters.push_back(i);
				}
			}
		}

		step = cache.finish_cascade(0, summary, frame);
		drawn_count = 0;
		swapped = cascade.swap_required;
		if (swapped) {
			cache_texture = refresh_texture;
		}
		if (step == DirectionalShadowCache::STEP_UPDATE) {
			if (cascade.clear_required) {
				cache_texture.clear();
			} else {
				for (KeyValue<uint32_t, Shadow> &E : cache_texture) {
					for (int y = 0; y < DirectionalShadowCache::CellMask::SIZE; y++) {
						E.value.cells.rows[y] &= ~cascade.clear_cells.rows[y];
					}
				}
				for (const uint32_t i : repair_casters) {
					cache_texture[i] = draw_shadow(cascade, casters[i]);
				}
				drawn_count += repair_casters.size();
			}
			uint64_t signature = 0;
			uint32_t count = 0;
			for (const uint32_t i : static_casters) {
				if (casters[i].content_ids[0][cascade.content_slot] != cascade.contents.id) {
					casters[i].content_ids[0][cascade.content_slot] = cascade.contents.id;
					cache_texture[i] = draw_shadow(cascade, casters[i]);
					signature += DirectionalShadowCache::hash_change_id(casters[i].change_id);
					count++;
				}
			}
			cache.add_contents(0, signature, count);
			drawn_count += count;
			uncached_casters.clear();
		}
		if (cache.finish_refresh(refresh_summary, frame)) {
			if (refresh.step == 0) {
				refresh_texture.clear();
			}
			uint64_t signature = 0;
			for (const uint32_t i : refresh_casters) {
				casters[i].content_ids[0][1 - cascade.content_slot] = refresh.contents.id;
				refresh_texture[i] = draw_shadow(refresh.window, casters[i]);
				signature += DirectionalShadowCache::hash_change_id(casters[i].change_id);
			}
			cache.add_refresh_contents(signature, refresh_casters.size());
			drawn_count += refresh_casters.size();
		}

		// Every visible caster needs a complete shadow, and there must not be a part of one of an earlier state.
		Texture atlas(cache_texture);
		for (const uint32_t i : uncached_casters) {
			atlas[i] = draw_shadow(cascade, casters[i]);
		}
		wrong_shadows = 0;
		for (const uint32_t i : static_casters) {
			const DirectionalShadowCache::CellMask expected = get_covered_cells(cascade, casters[i].position);
			const Texture::Iterator shadow = atlas.find(i);
			wrong_shadows += !shadow || memcmp(expected.rows, shadow->value.cells.rows, sizeof(expected.rows)) != 0;
		}
		for (const KeyValue<uint32_t, Shadow> &E : atlas) {
			const Caster &caster = casters[E.key];
			wrong_shadows += (caster.removed || caster.change_id != E.value.change_id) && !E.value.cells.is_empty();
		}
	}
};

TEST_CASE("[DirectionalShadowCache] Refreshes are spread over several frames") {
	// Many meshes, and a single one.
	for (const uint32_t mesh_count : { 200, 1 }) {
		CAPTURE(mesh_count);
		FakeScene scene(4000, mesh_count, 200.0);
		scene.draw(make_request());
		CHECK(scene.step == DirectionalShadowCache::STEP_UPDATE);
		const uint32_t all = scene.drawn_count;
		REQUIRE(all > 1000);

		int swaps = 0;
		int wrong = 0;
		uint32_t max_drawn = 0;
		for (int i = 1; i < 600; i++) {
			// The margin is 10 m, and the light turns a bit as well.
			scene.draw(make_request(Vector3(i * 0.1, 0, 0), 45.0 + i * 0.0005));
			swaps += scene.swapped;
			wrong += scene.wrong_shadows;
			max_drawn = MAX(max_drawn, scene.drawn_count);
		}
		CHECK(wrong == 0);
		CHECK(swaps >= 6);
		CHECK(swaps <= 12);
		CHECK(max_drawn < all / 5);
	}
}

TEST_CASE("[DirectionalShadowCache] Refreshes that are needed early") {
	FakeScene scene(4000, 200, 200.0);
	real_t x = 0.0;
	scene.draw(make_request());
	const uint32_t all = scene.drawn_count;
	while (scene.cache.get_refresh().step < 4) {
		x += 0.1;
		scene.draw(make_request(Vector3(x, 0, 0)));
		REQUIRE(x < 10.0);
	}

	SUBCASE("The rest is added at once") {
		x += 5.0;
		scene.draw(make_request(Vector3(x, 0, 0)));
		CHECK(scene.swapped);
		CHECK(scene.step == DirectionalShadowCache::STEP_UPDATE);
		CHECK_FALSE(scene.cache.get_cascade(0).clear_required);
		CHECK(scene.drawn_count > 0);
		CHECK(scene.drawn_count < all * 0.9);
		CHECK(scene.wrong_shadows == 0);
	}

	SUBCASE("The new window is too far away as well") {
		scene.draw(make_request(Vector3(x + 50.0, 0, 0)));
		CHECK_FALSE(scene.swapped);
		CHECK(scene.cache.get_cascade(0).clear_required);
		CHECK_FALSE(scene.cache.get_refresh().is_active());
		CHECK(scene.wrong_shadows == 0);
	}

	SUBCASE("Changed settings") {
		DirectionalShadowCache::WindowRequest request = make_request(Vector3(x, 0, 0));
		request.settings_hash = 1;
		scene.draw(request);
		CHECK_FALSE(scene.swapped);
		CHECK(scene.cache.get_cascade(0).clear_required);
		CHECK_FALSE(scene.cache.get_refresh().is_active());
	}

	SUBCASE("The camera stops") {
		for (int i = 0; i < 20; i++) {
			scene.draw(make_request(Vector3(x, 0, 0)));
			CHECK(scene.wrong_shadows == 0);
		}
		CHECK(scene.step == DirectionalShadowCache::STEP_REUSE);
		CHECK(scene.cache.get_cascade(0).origin.x == doctest::Approx(x).epsilon(0.1));
	}
}

TEST_CASE("[DirectionalShadowCache] Changes during a refresh") {
	FakeScene scene(2000, 50, 150.0);
	RandomPCG random(2);
	int wrong = 0;
	int swaps = 0;
	for (int i = 0; i < 3000; i++) {
		if (i % 50 == 0) {
			FakeScene::Caster &caster = scene.casters[random.rand(scene.casters.size())];
			caster.position.x += 1.0;
			caster.change_id = ++scene.change_counter;
		}
		if (i % 20 == 0) {
			FakeScene::Caster &caster = scene.casters[random.rand(scene.casters.size())];
			caster.visible = !caster.visible;
		}
		scene.draw(make_request(Vector3(Math::sin(i * 0.003) * 60.0, 0, 0)));
		wrong += scene.wrong_shadows;
		swaps += scene.swapped;
	}
	CHECK(wrong == 0);
	CHECK(swaps > 5);
}

TEST_CASE("[DirectionalShadowCache] Casters are added to the cache and removed from it") {
	FakeScene scene(2000, 50, 90.0);
	for (int i = 0; i < 100; i++) {
		scene.casters[i].visible = false;
	}
	scene.draw(make_request());
	const uint32_t all = scene.drawn_count;

	for (int i = 0; i < 100; i++) {
		scene.casters[i].visible = true;
	}
	uint32_t drawn = 0;
	for (int i = 0; i < 200; i++) {
		scene.draw(make_request());
		CHECK(scene.wrong_shadows == 0);
		drawn += scene.drawn_count;
	}
	CHECK_MESSAGE(drawn == 100, "The others do not have to be drawn again.");
	CHECK(scene.step == DirectionalShadowCache::STEP_REUSE);
	CHECK(scene.cache_texture.size() == all + 100);

	for (int i = 0; i < 50; i++) {
		scene.casters[i].visible = false;
	}
	uint32_t max_drawn = 0;
	for (int i = 0; i < 200; i++) {
		scene.draw(make_request());
		max_drawn = MAX(max_drawn, scene.drawn_count);
	}
	CHECK(scene.cache_texture.size() == all + 50);
	CHECK(max_drawn < all / 5);
	CHECK(scene.step == DirectionalShadowCache::STEP_REUSE);
}

TEST_CASE("[DirectionalShadowCache] Only the surroundings of a removed caster are drawn again") {
	FakeScene scene(4000, 200, 90.0);
	scene.draw(make_request());
	const uint32_t all = scene.drawn_count;
	for (int i = 0; i < 3; i++) {
		scene.draw(make_request());
	}
	REQUIRE(scene.step == DirectionalShadowCache::STEP_REUSE);

	SUBCASE("Removed") {
		scene.remove(7);
		scene.draw(make_request());
		CHECK(scene.step == DirectionalShadowCache::STEP_UPDATE);
		CHECK_FALSE(scene.cache.get_cascade(0).clear_required);
		CHECK(scene.wrong_shadows == 0);
		CHECK(scene.drawn_count > 0);
		CHECK(scene.drawn_count < all / 8);
	}

	SUBCASE("Moved") {
		scene.move(7, Vector3(20, 0, 20));
		scene.draw(make_request());
		CHECK(scene.wrong_shadows == 0);
		CHECK(scene.drawn_count < all / 8);
	}

	SUBCASE("Next to a caster that is out of its visibility range") {
		scene.casters[8].visible = false;
		scene.casters[8].position = scene.casters[7].position;
		scene.cache.invalidate();
		scene.casters[8].visible = true;
		scene.draw(make_request());
		scene.casters[8].visible = false;
		scene.remove(7);
		scene.draw(make_request());
		scene.casters[8].visible = true;
		scene.draw(make_request());
		CHECK(scene.wrong_shadows == 0);
	}

	SUBCASE("Without notice") {
		scene.casters[7].removed = true;
		scene.draw(make_request());
		CHECK(scene.cache.get_cascade(0).clear_required);
		CHECK(scene.wrong_shadows == 0);
	}

	scene.draw(make_request());
	CHECK(scene.step != DirectionalShadowCache::STEP_UPDATE);
	CHECK(scene.wrong_shadows == 0);
}

TEST_CASE("[DirectionalShadowCache] Many removed casters are not worth a repair") {
	FakeScene scene(4000, 200, 200.0);
	scene.draw(make_request());
	const Vector3 old_origin = scene.cache.get_cascade(0).origin;
	for (int i = 0; i < 3500; i++) {
		scene.remove(i);
	}
	const Vector3 camera(1, 0, 0);
	scene.draw(make_request(camera));
	CHECK(scene.cache.get_cascade(0).clear_required);
	CHECK_MESSAGE(scene.cache.get_cascade(0).origin != old_origin, "The window can follow the camera, as its contents are new anyway.");
	CHECK(scene.wrong_shadows == 0);
	scene.draw(make_request(camera));
	CHECK(scene.step != DirectionalShadowCache::STEP_UPDATE);
	CHECK(scene.wrong_shadows == 0);
}

TEST_CASE("[DirectionalShadowCache] Casters are removed and added all the time while the camera moves") {
	FakeScene scene(6000, 200, 300.0);
	RandomPCG random(3);
	scene.draw(make_request());
	const uint32_t all = scene.drawn_count;
	int wrong = 0;
	int swaps = 0;
	uint32_t max_drawn = 0;
	for (int i = 1; i < 800; i++) {
		if (i % 7 == 0) {
			// Like a game that loads and frees parts of its world.
			for (int j = 0; j < 5; j++) {
				scene.remove(random.rand(scene.casters.size()));
			}
			for (int j = 0; j < 5; j++) {
				scene.move(random.rand(scene.casters.size()), Vector3(random.random(-300.0, 300.0), 0, random.random(-300.0, 300.0)));
			}
		}
		scene.draw(make_request(Vector3(i * 0.1, 0, 0)));
		wrong += scene.wrong_shadows;
		swaps += scene.swapped;
		max_drawn = MAX(max_drawn, scene.drawn_count);
	}
	CHECK(wrong == 0);
	CHECK(swaps > 5);
	CHECK_MESSAGE(max_drawn < all / 3, "All casters must never be drawn in a single frame.");
}

TEST_CASE("[DirectionalShadowCache] A refresh of a cascade that is not used anymore") {
	DirectionalShadowCache cache;
	DirectionalShadowCache::RefreshSummary summary;
	const DirectionalShadowCache::CasterSummary casters = make_casters(1000);
	for (int i = 0; i < 2; i++) {
		cache.prepare_cascade(i, make_request(), 1);
		cache.finish_cascade(i, casters, 1);
		cache.add_contents(i, casters.cached_signature, casters.cached_count);
	}

	uint64_t frame = 2;
	while (!cache.get_refresh().is_active()) {
		cache.prepare_cascade(0, make_request(Vector3(frame * 0.1, 0, 0)), frame);
		cache.prepare_cascade(1, make_request(Vector3(frame * 0.1 + 1.0, 0, 0)), frame);
		cache.finish_refresh(summary, frame);
		frame++;
		REQUIRE(frame < 100);
	}
	CHECK(cache.get_refresh().cascade == 1);

	// The second one is not prepared anymore.
	while (cache.get_refresh().cascade == 1) {
		cache.prepare_cascade(0, make_request(Vector3(frame * 0.1, 0, 0)), frame);
		frame++;
		REQUIRE(frame < 100);
	}
	CHECK(cache.get_refresh().cascade == 0);
}

TEST_CASE("[DirectionalShadowCache] Only changed cells are restored") {
	DirectionalShadowCache cache;
	run_frame(cache, 1, make_request(), make_casters(10));
	CHECK(cache.get_cascade(0).restore_cells.rows[0] == UINT64_MAX);

	DirectionalShadowCache::CasterSummary casters = make_casters(10);
	casters.drawn_cells.add_rect(0.1, 0.1, 0.2, 0.2);
	CHECK(run_frame(cache, 2, make_request(), casters) == DirectionalShadowCache::STEP_COMPOSE);
	CHECK_MESSAGE(cache.get_cascade(0).restore_cells.is_empty(), "Nothing has been drawn on top so far.");

	CHECK(run_frame(cache, 3, make_request(), make_casters(10)) == DirectionalShadowCache::STEP_COMPOSE);
	for (int i = 0; i < DirectionalShadowCache::CellMask::SIZE; i++) {
		CHECK(cache.get_cascade(0).restore_cells.rows[i] == casters.drawn_cells.rows[i]);
	}
	CHECK(run_frame(cache, 4, make_request(), make_casters(10)) == DirectionalShadowCache::STEP_REUSE);
}

TEST_CASE("[DirectionalShadowCache] Cells") {
	DirectionalShadowCache::CellMask cells;
	LocalVector<Rect2i> rects;
	CHECK(cells.is_empty());

	SUBCASE("Rectangles cover exactly the cells") {
		cells.add_rect(0.0, 0.0, 0.05, 0.05);
		cells.add_rect(0.5, 0.25, 0.6, 0.4);
		cells.add_rect(0.55, 0.3, 0.8, 0.31);
		cells.add_rect(0.95, 0.95, 5.0, 5.0);

		for (int flip = 0; flip < 2; flip++) {
			// Not a multiple of the number of cells, and not square.
			const Size2i size(100, 333);
			cells.get_rects(size, flip, rects);
			LocalVector<int> covered;
			covered.resize_initialized(size.x * size.y);
			for (const Rect2i &rect : rects) {
				REQUIRE(Rect2i(Point2i(), size).encloses(rect));
				for (int y = rect.position.y; y < rect.get_end().y; y++) {
					for (int x = rect.position.x; x < rect.get_end().x; x++) {
						covered[y * size.x + x]++;
					}
				}
			}
			int wrong = 0;
			for (int y = 0; y < DirectionalShadowCache::CellMask::SIZE; y++) {
				for (int x = 0; x < DirectionalShadowCache::CellMask::SIZE; x++) {
					const int row = flip ? DirectionalShadowCache::CellMask::SIZE - 1 - y : y;
					const int expected = (cells.rows[row] >> x) & 1;
					for (int py = y * size.y / DirectionalShadowCache::CellMask::SIZE; py < (y + 1) * size.y / DirectionalShadowCache::CellMask::SIZE; py++) {
						for (int px = x * size.x / DirectionalShadowCache::CellMask::SIZE; px < (x + 1) * size.x / DirectionalShadowCache::CellMask::SIZE; px++) {
							wrong += covered[py * size.x + px] != expected;
						}
					}
				}
			}
			CHECK(wrong == 0);
		}
	}

	SUBCASE("Overlaps") {
		cells.add_rect(0.5, 0.25, 0.6, 0.4);
		CHECK(cells.get_count() > 0);
		CHECK(cells.overlaps_rect(0.55, 0.3, 0.55, 0.3));
		CHECK(cells.overlaps_rect(-1e30, -1e30, 1e30, 1e30));
		CHECK_FALSE(cells.overlaps_rect(0.0, 0.3, 0.3, 0.3));
		CHECK_FALSE(cells.overlaps_rect(0.55, 0.6, 0.55, 1.0));
		CHECK_FALSE(cells.overlaps_rect(1.5, 0.3, 1.6, 0.3));
	}

	SUBCASE("Outside of the window and huge") {
		cells.add_rect(1.5, 0.5, 1.6, 0.6);
		cells.add_rect(-1e20, -1e20, -1e10, -1e10);
		CHECK(cells.is_empty());
		cells.add_rect(-1e30, -1e30, 1e30, 1e30);
		cells.get_rects(Size2i(64, 64), false, rects);
		REQUIRE(rects.size() == 1);
		CHECK(rects[0] == Rect2i(0, 0, 64, 64));
	}

	SUBCASE("Many pieces are copied at once") {
		for (int i = 0; i < DirectionalShadowCache::CellMask::SIZE; i++) {
			cells.rows[i] = i % 2 ? 0x1111111111111111 : 0x4444444444444444;
		}
		cells.get_rects(Size2i(64, 64), false, rects);
		REQUIRE(rects.size() == 1);
		CHECK(rects[0] == Rect2i(0, 0, 64, 64));
	}

	SUBCASE("Casters are found at their place in the shadow map") {
		DirectionalShadowCache cache;
		cache.prepare_cascade(0, make_request(Vector3(10, 20, 30)), 1);
		const DirectionalShadowCache::Cascade &cascade = cache.get_cascade(0);
		const Vector3 caster(40, 25, -10);
		DirectionalShadowCache::get_window_projection(cascade).add_aabb(caster, Vector3(0.1, 0.1, 0.1), cells);

		const Vector3 clip = cascade.get_projection().xform(cascade.get_transform().affine_inverse().xform(caster));
		const int x = (clip.x * 0.5 + 0.5) * DirectionalShadowCache::CellMask::SIZE;
		const int y = (clip.y * 0.5 + 0.5) * DirectionalShadowCache::CellMask::SIZE;
		CHECK(((cells.rows[y] >> x) & 1) == 1);
		CHECK(cells.rows[(y + 8) % DirectionalShadowCache::CellMask::SIZE] == 0);
	}
}

TEST_CASE("[DirectionalShadowCache] Ownership") {
	DirectionalShadowCache cache;

	CHECK(cache.acquire(viewport_a, 100, light_a, 1));
	CHECK_FALSE_MESSAGE(cache.acquire(viewport_a, 100, light_b, 1), "A second light in the same viewport has to wait.");
	CHECK_FALSE_MESSAGE(cache.acquire(viewport_b, 100, light_a, 1), "A viewport of the same size has to wait.");
	CHECK_MESSAGE(cache.acquire(viewport_b, 200, light_a, 1), "A larger viewport takes over.");
	CHECK_FALSE(cache.acquire(viewport_a, 100, light_a, 2));
	CHECK(cache.acquire(viewport_b, 200, light_a, 2));

	CHECK_MESSAGE(cache.acquire(viewport_a, 100, light_a, 4), "The owner was not drawn in the last frame.");
	CHECK_FALSE(cache.release_if_unused(10));
	CHECK(cache.is_active());
	CHECK(cache.release_if_unused(1000));
	CHECK_FALSE(cache.is_active());
	CHECK_FALSE(cache.release_if_unused(1001));
}

} // namespace TestDirectionalShadowCache
