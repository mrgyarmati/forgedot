/**************************************************************************/
/*  instance_map_type.h                                                   */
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

#include "core/io/resource.h"
#include "scene/resources/mesh.h"

#ifndef PHYSICS_3D_DISABLED
#include "scene/resources/3d/shape_3d.h"
#endif // PHYSICS_3D_DISABLED

// How one kind of object in an InstanceMap3D (a tree species, for example) looks and collides.
class InstanceMapType : public Resource {
	GDCLASS(InstanceMapType, Resource);

	Ref<Mesh> mesh;
	Ref<Mesh> mid_mesh;
	Ref<Mesh> far_mesh;
	Ref<Mesh> removed_mesh;

	real_t mid_distance = 120.0;
	real_t far_distance = 320.0;
	real_t visible_distance = 0.0;
	real_t shadow_distance = 150.0;

#ifndef PHYSICS_3D_DISABLED
	Ref<Shape3D> shape;
	Transform3D shape_transform;
#endif // PHYSICS_3D_DISABLED

protected:
	static void _bind_methods();

public:
	void set_mesh(const Ref<Mesh> &p_mesh);
	Ref<Mesh> get_mesh() const { return mesh; }

	void set_mid_mesh(const Ref<Mesh> &p_mesh);
	Ref<Mesh> get_mid_mesh() const { return mid_mesh; }

	void set_far_mesh(const Ref<Mesh> &p_mesh);
	Ref<Mesh> get_far_mesh() const { return far_mesh; }

	void set_removed_mesh(const Ref<Mesh> &p_mesh);
	Ref<Mesh> get_removed_mesh() const { return removed_mesh; }

	void set_mid_distance(real_t p_distance);
	real_t get_mid_distance() const { return mid_distance; }

	void set_far_distance(real_t p_distance);
	real_t get_far_distance() const { return far_distance; }

	void set_visible_distance(real_t p_distance);
	real_t get_visible_distance() const { return visible_distance; }

	void set_shadow_distance(real_t p_distance);
	real_t get_shadow_distance() const { return shadow_distance; }

#ifndef PHYSICS_3D_DISABLED
	void set_shape(const Ref<Shape3D> &p_shape);
	Ref<Shape3D> get_shape() const { return shape; }

	void set_shape_transform(const Transform3D &p_transform);
	Transform3D get_shape_transform() const { return shape_transform; }
#endif // PHYSICS_3D_DISABLED
};
