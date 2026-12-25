/**************************************************************************/
/*  editor_splash_screen.h                                                */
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

#include "core/io/image.h"
#include "core/math/color.h"
#include "core/string/ustring.h"
#include "core/templates/rid.h"
#include "servers/rendering/rendering_server_enums.h"

class Node;
class SceneTree;

/**
 * Shows what the editor or project manager is loading, on top of the boot splash image.
 *
 * The main loop does not run while the editor is being created, so this cannot use nodes.
 * It draws with the rendering and text servers directly, and presents a frame each time
 * `step()` is called. The last frame stays on screen until the editor draws its first one.
 *
 * Text is not translated, because it is needed before the editor settings, which hold
 * the editor language, are loaded.
 *
 * All methods must be called from the main thread. They do nothing unless `create()` was
 * called, so loading code can report its progress without checking how it is being run.
 */
class EditorSplashScreen {
	static EditorSplashScreen *singleton;

	// When only the progress bar's position changes, it's redrawn after this many times the duration of the
	// last redraw, within the limits below. This keeps the cost low when drawing is slow, as it is without a GPU.
	static constexpr uint64_t REDRAW_INTERVAL_FACTOR = 20;
	static constexpr uint64_t MIN_REDRAW_INTERVAL_USEC = 50000;
	static constexpr uint64_t MAX_REDRAW_INTERVAL_USEC = 500000;

	Size2 image_size;
	Color background_color;
	RSE::SplashStretchMode stretch_mode = RSE::SPLASH_STRETCH_MODE_DISABLED;
	float scale = 1.0;

	RID viewport;
	RID canvas;
	RID canvas_item;
	RID image_texture;
	RID font;

	String status;
	float progress = 0.0;
	uint64_t last_draw_usec = 0;
	uint64_t last_draw_duration_usec = 0;

	// Used by `finish_with_scene_tree()`.
	SceneTree *scene_tree = nullptr;
	float tree_progress_from = 0.0;
	int tree_node_count = 0;
	int tree_nodes_entered = 0;

	void _draw_text(const String &p_text, const Rect2 &p_rect, bool p_align_right, const Color &p_color);
	void _draw();

	static int _count_nodes(const Node *p_node);
	static void _node_added(Node *p_node);

	EditorSplashScreen(const Ref<Image> &p_image, const Color &p_background_color, RSE::SplashStretchMode p_stretch_mode, bool p_use_filter, float p_scale);

public:
	/// Prepares the splash screen, without drawing it. The first parameters must match the boot
	/// splash that is on screen, so that the image does not move when progress is first shown.
	static void create(const Ref<Image> &p_image, const Color &p_background_color, RSE::SplashStretchMode p_stretch_mode, bool p_use_filter, float p_scale);

	/// Shows `p_status`, with the progress bar filled up to `p_progress` (from 0 to 1).
	/// Call this before starting the work that `p_status` describes. Requires a primary text server.
	static void step(const String &p_status, float p_progress);

	/// Fills the rest of the progress bar, from `p_progress`, while the nodes in `p_scene_tree` are
	/// being initialized, which is a large part of the loading time. Then calls `finish()`.
	/// Call this after adding all nodes, and before the scene tree is initialized.
	static void finish_with_scene_tree(SceneTree *p_scene_tree, const String &p_status, float p_progress);

	/// Frees the splash screen. What it last drew stays visible until something else is drawn.
	static void finish();

	~EditorSplashScreen();
};
