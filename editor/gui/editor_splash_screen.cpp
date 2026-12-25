/**************************************************************************/
/*  editor_splash_screen.cpp                                              */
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

#include "editor_splash_screen.h"

#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/version.h"
#include "editor/themes/builtin_fonts.gen.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/scene_string_names.h"
#include "servers/display/display_server.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_types.h"
#include "servers/text/text_server.h"

EditorSplashScreen *EditorSplashScreen::singleton = nullptr;

void EditorSplashScreen::_draw_text(const String &p_text, const Rect2 &p_rect, bool p_align_right, const Color &p_color) {
	if (p_text.is_empty()) {
		return;
	}
	if (font.is_null()) {
		if (!TS->has_feature(TextServer::FEATURE_FONT_DYNAMIC)) {
			return; // Can't load the font, so only the progress bar is shown.
		}
		font = TS->create_font();
		TS->font_set_data_ptr(font, _font_Inter_Regular, _font_Inter_Regular_size);
	}

	RID text = TS->create_shaped_text();
	TypedArray<RID> fonts;
	fonts.push_back(font);
	TS->shaped_text_add_string(text, p_text, fonts, Math::round(14 * scale));

	const Size2 text_size = TS->shaped_text_get_size(text);
	Point2 position = p_rect.position;
	if (p_align_right) {
		position.x += p_rect.size.x - text_size.x;
	}
	position.y += (p_rect.size.y - text_size.y) / 2 + TS->shaped_text_get_ascent(text);
	TS->shaped_text_draw(text, canvas_item, position.round(), -1, -1, p_color);
	TS->free_rid(text);
}

void EditorSplashScreen::_draw() {
	RenderingServer *rs = RenderingServer::get_singleton();

	// The window can still change size while loading, for example when it's being maximized.
	const Size2i window_size = DisplayServer::get_singleton()->window_get_size();
	if (window_size.x <= 0 || window_size.y <= 0) {
		return;
	}
	rs->viewport_set_size(viewport, window_size.x, window_size.y);
	rs->viewport_attach_to_screen(viewport, Rect2(Point2(), window_size), DisplayServerEnums::MAIN_WINDOW_ID);

	rs->canvas_item_clear(canvas_item);
	rs->canvas_item_add_rect(canvas_item, Rect2(Point2(), window_size), background_color);
	rs->canvas_item_add_texture_rect(canvas_item, RenderingServerTypes::get_splash_stretched_screen_rect(image_size, window_size, stretch_mode), image_texture);

	// Projects can use their own image and background color, so nothing is known about what's behind the text.
	const float bar_height = Math::round(4 * scale);
	const float strip_height = Math::round(40 * scale);
	const float margin = Math::round(16 * scale);
	const Rect2 strip_rect(0, window_size.y - strip_height, window_size.x, strip_height);
	const Rect2 text_rect(margin, strip_rect.position.y, window_size.x - margin * 2, strip_height - bar_height);
	const Rect2 bar_rect(0, window_size.y - bar_height, window_size.x, bar_height);

	const Color text_color = background_color.get_luminance() < 0.5 ? Color(1, 1, 1) : Color(0, 0, 0);
	rs->canvas_item_add_rect(canvas_item, strip_rect, Color(background_color, 0.85));
	_draw_text(status, text_rect, false, Color(text_color, 0.85));
	_draw_text(GODOT_VERSION_NAME " " GODOT_VERSION_FULL_CONFIG, text_rect, true, Color(text_color, 0.5));

	// The orange used in the logo.
	const Color bar_color = Color::hex(0xff6b1aff);
	rs->canvas_item_add_rect(canvas_item, bar_rect, Color(text_color, 0.1));
	rs->canvas_item_add_rect(canvas_item, Rect2(bar_rect.position, Size2(Math::round(bar_rect.size.x * progress), bar_rect.size.y)), bar_color);

	// Keep the partially initialized editor from being drawn over the splash screen.
	const bool hide_root = scene_tree && scene_tree->get_root()->is_inside_tree();
	if (hide_root) {
		rs->viewport_set_active(scene_tree->get_root()->get_viewport_rid(), false);
	}

	const uint64_t draw_start_usec = OS::get_singleton()->get_ticks_usec();
	rs->draw();
	last_draw_usec = OS::get_singleton()->get_ticks_usec();
	last_draw_duration_usec = last_draw_usec - draw_start_usec;

	if (hide_root) {
		rs->viewport_set_active(scene_tree->get_root()->get_viewport_rid(), true);
	}
}

void EditorSplashScreen::create(const Ref<Image> &p_image, const Color &p_background_color, RSE::SplashStretchMode p_stretch_mode, bool p_use_filter, float p_scale) {
	ERR_FAIL_COND(singleton);
	ERR_FAIL_COND(p_image.is_null() || p_image->is_empty());
	singleton = memnew(EditorSplashScreen(p_image, p_background_color, p_stretch_mode, p_use_filter, p_scale));
}

void EditorSplashScreen::step(const String &p_status, float p_progress) {
	if (!singleton) {
		return;
	}

	const bool status_changed = singleton->status != p_status;
	singleton->status = p_status;
	singleton->progress = CLAMP(p_progress, 0.0f, 1.0f);

	const uint64_t redraw_interval_usec = CLAMP(singleton->last_draw_duration_usec * REDRAW_INTERVAL_FACTOR, MIN_REDRAW_INTERVAL_USEC, MAX_REDRAW_INTERVAL_USEC);
	if (status_changed || OS::get_singleton()->get_ticks_usec() - singleton->last_draw_usec >= redraw_interval_usec) {
		singleton->_draw();
	}
}

int EditorSplashScreen::_count_nodes(const Node *p_node) {
	int count = 1;
	for (int i = 0; i < p_node->get_child_count(); i++) {
		count += _count_nodes(p_node->get_child(i));
	}
	return count;
}

void EditorSplashScreen::_node_added(Node *p_node) {
	if (!singleton) {
		return;
	}
	// Nodes can add more nodes while they're being initialized, so this can go past the initial count.
	singleton->tree_nodes_entered++;
	const float ratio = MIN(1.0f, (float)singleton->tree_nodes_entered / singleton->tree_node_count);
	step(singleton->status, Math::lerp(singleton->tree_progress_from, 1.0f, ratio));
}

void EditorSplashScreen::finish_with_scene_tree(SceneTree *p_scene_tree, const String &p_status, float p_progress) {
	if (!singleton) {
		return;
	}
	ERR_FAIL_NULL(p_scene_tree);

	singleton->scene_tree = p_scene_tree;
	singleton->tree_progress_from = p_progress;
	singleton->tree_node_count = _count_nodes(p_scene_tree->get_root());
	step(p_status, p_progress);

	p_scene_tree->connect("node_added", callable_mp_static(&EditorSplashScreen::_node_added));
	p_scene_tree->get_root()->connect(SceneStringName(ready), callable_mp_static(&EditorSplashScreen::finish), Object::CONNECT_ONE_SHOT);
}

void EditorSplashScreen::finish() {
	if (singleton) {
		memdelete(singleton);
		singleton = nullptr;
	}
}

EditorSplashScreen::EditorSplashScreen(const Ref<Image> &p_image, const Color &p_background_color, RSE::SplashStretchMode p_stretch_mode, bool p_use_filter, float p_scale) {
	image_size = p_image->get_size();
	background_color = Color(p_background_color, 1.0);
	stretch_mode = p_stretch_mode;
	scale = p_scale;

	RenderingServer *rs = RenderingServer::get_singleton();
	image_texture = rs->texture_2d_create(p_image);
	canvas = rs->canvas_create();
	canvas_item = rs->canvas_item_create();
	rs->canvas_item_set_parent(canvas_item, canvas);
	rs->canvas_item_set_default_texture_filter(canvas_item, p_use_filter ? RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR : RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST);

	viewport = rs->viewport_create();
	rs->viewport_set_disable_3d(viewport, true);
	rs->viewport_set_update_mode(viewport, RSE::VIEWPORT_UPDATE_ALWAYS);
	rs->viewport_attach_canvas(viewport, canvas);
	rs->viewport_set_active(viewport, true);
}

EditorSplashScreen::~EditorSplashScreen() {
	if (scene_tree) {
		scene_tree->disconnect("node_added", callable_mp_static(&EditorSplashScreen::_node_added));
	}

	if (font.is_valid()) {
		TS->free_rid(font);
	}

	RenderingServer *rs = RenderingServer::get_singleton();
	rs->free_rid(viewport);
	rs->free_rid(canvas_item);
	rs->free_rid(canvas);
	rs->free_rid(image_texture);
}
