/**************************************************************************/
/*  instance_map_type.cpp                                                 */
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

#include "instance_map_type.h"

#include "core/object/class_db.h"

void InstanceMapType::set_mesh(const Ref<Mesh> &p_mesh) {
	if (mesh == p_mesh) {
		return;
	}
	// Keep the old mesh alive until users of this type have stopped drawing it.
	const Ref<Mesh> previous = mesh;
	mesh = p_mesh;
	emit_changed();
}

void InstanceMapType::set_mid_mesh(const Ref<Mesh> &p_mesh) {
	if (mid_mesh == p_mesh) {
		return;
	}
	const Ref<Mesh> previous = mid_mesh;
	mid_mesh = p_mesh;
	emit_changed();
}

void InstanceMapType::set_far_mesh(const Ref<Mesh> &p_mesh) {
	if (far_mesh == p_mesh) {
		return;
	}
	const Ref<Mesh> previous = far_mesh;
	far_mesh = p_mesh;
	emit_changed();
}

void InstanceMapType::set_removed_mesh(const Ref<Mesh> &p_mesh) {
	if (removed_mesh == p_mesh) {
		return;
	}
	const Ref<Mesh> previous = removed_mesh;
	removed_mesh = p_mesh;
	emit_changed();
}

void InstanceMapType::set_mid_distance(real_t p_distance) {
	mid_distance = MAX(p_distance, (real_t)0.0);
	emit_changed();
}

void InstanceMapType::set_far_distance(real_t p_distance) {
	far_distance = MAX(p_distance, (real_t)0.0);
	emit_changed();
}

void InstanceMapType::set_visible_distance(real_t p_distance) {
	visible_distance = MAX(p_distance, (real_t)0.0);
	emit_changed();
}

void InstanceMapType::set_shadow_distance(real_t p_distance) {
	shadow_distance = MAX(p_distance, (real_t)0.0);
	emit_changed();
}

#ifndef PHYSICS_3D_DISABLED
void InstanceMapType::set_shape(const Ref<Shape3D> &p_shape) {
	if (shape == p_shape) {
		return;
	}
	const Ref<Shape3D> previous = shape;
	shape = p_shape;
	emit_changed();
}

void InstanceMapType::set_shape_transform(const Transform3D &p_transform) {
	shape_transform = p_transform;
	emit_changed();
}
#endif // PHYSICS_3D_DISABLED

void InstanceMapType::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_mesh", "mesh"), &InstanceMapType::set_mesh);
	ClassDB::bind_method(D_METHOD("get_mesh"), &InstanceMapType::get_mesh);
	ClassDB::bind_method(D_METHOD("set_mid_mesh", "mesh"), &InstanceMapType::set_mid_mesh);
	ClassDB::bind_method(D_METHOD("get_mid_mesh"), &InstanceMapType::get_mid_mesh);
	ClassDB::bind_method(D_METHOD("set_far_mesh", "mesh"), &InstanceMapType::set_far_mesh);
	ClassDB::bind_method(D_METHOD("get_far_mesh"), &InstanceMapType::get_far_mesh);
	ClassDB::bind_method(D_METHOD("set_removed_mesh", "mesh"), &InstanceMapType::set_removed_mesh);
	ClassDB::bind_method(D_METHOD("get_removed_mesh"), &InstanceMapType::get_removed_mesh);
	ClassDB::bind_method(D_METHOD("set_mid_distance", "distance"), &InstanceMapType::set_mid_distance);
	ClassDB::bind_method(D_METHOD("get_mid_distance"), &InstanceMapType::get_mid_distance);
	ClassDB::bind_method(D_METHOD("set_far_distance", "distance"), &InstanceMapType::set_far_distance);
	ClassDB::bind_method(D_METHOD("get_far_distance"), &InstanceMapType::get_far_distance);
	ClassDB::bind_method(D_METHOD("set_visible_distance", "distance"), &InstanceMapType::set_visible_distance);
	ClassDB::bind_method(D_METHOD("get_visible_distance"), &InstanceMapType::get_visible_distance);
	ClassDB::bind_method(D_METHOD("set_shadow_distance", "distance"), &InstanceMapType::set_shadow_distance);
	ClassDB::bind_method(D_METHOD("get_shadow_distance"), &InstanceMapType::get_shadow_distance);

	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "mesh", PROPERTY_HINT_RESOURCE_TYPE, Mesh::get_class_static()), "set_mesh", "get_mesh");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "mid_mesh", PROPERTY_HINT_RESOURCE_TYPE, Mesh::get_class_static()), "set_mid_mesh", "get_mid_mesh");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "far_mesh", PROPERTY_HINT_RESOURCE_TYPE, Mesh::get_class_static()), "set_far_mesh", "get_far_mesh");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "removed_mesh", PROPERTY_HINT_RESOURCE_TYPE, Mesh::get_class_static()), "set_removed_mesh", "get_removed_mesh");
	ADD_GROUP("Distances", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "mid_distance", PROPERTY_HINT_RANGE, "0,1000,1,or_greater,suffix:m"), "set_mid_distance", "get_mid_distance");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "far_distance", PROPERTY_HINT_RANGE, "0,1000,1,or_greater,suffix:m"), "set_far_distance", "get_far_distance");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "visible_distance", PROPERTY_HINT_RANGE, "0,1000,1,or_greater,suffix:m"), "set_visible_distance", "get_visible_distance");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "shadow_distance", PROPERTY_HINT_RANGE, "0,1000,1,or_greater,suffix:m"), "set_shadow_distance", "get_shadow_distance");

#ifndef PHYSICS_3D_DISABLED
	ClassDB::bind_method(D_METHOD("set_shape", "shape"), &InstanceMapType::set_shape);
	ClassDB::bind_method(D_METHOD("get_shape"), &InstanceMapType::get_shape);
	ClassDB::bind_method(D_METHOD("set_shape_transform", "transform"), &InstanceMapType::set_shape_transform);
	ClassDB::bind_method(D_METHOD("get_shape_transform"), &InstanceMapType::get_shape_transform);

	ADD_GROUP("Collision", "");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "shape", PROPERTY_HINT_RESOURCE_TYPE, Shape3D::get_class_static()), "set_shape", "get_shape");
	ADD_PROPERTY(PropertyInfo(Variant::TRANSFORM3D, "shape_transform", PROPERTY_HINT_NONE, "suffix:m"), "set_shape_transform", "get_shape_transform");
#endif // PHYSICS_3D_DISABLED
}
