/**************************************************************************/
/*  instance_map_ground.cpp                                               */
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

#include "instance_map_ground.h"

#include "core/object/object.h"
#include "core/variant/variant.h"
#include "scene/3d/node_3d.h"

// Terrains usually step along the ray, so what they return can be this far off, in meters.
static constexpr real_t TOLERANCE = 2.0;

static bool _intersect_ray(Node3D *p_node, const Vector3 &p_from, const Vector3 &p_direction, real_t p_length, Vector3 &r_position) {
	const Variant from = p_from;
	const Variant direction = p_direction;
	const Variant *args[2] = { &from, &direction };
	Callable::CallError error;
	const Variant result = p_node->callp(SNAME("get_intersection"), args, 2, error);
	if (error.error != Callable::CallError::CALL_OK || result.get_type() != Variant::VECTOR3) {
		return false; // An unrelated method that happens to have the same name.
	}
	const Vector3 position = result;
	const real_t distance = (position - p_from).dot(p_direction);
	// Written so that NAN fails, too.
	if (!(distance >= 0.0 && distance <= p_length && position.distance_to(p_from + p_direction * distance) <= TOLERANCE)) {
		return false;
	}
	r_position = position;
	return true;
}

void InstanceMapGround::find_nodes(Node *p_root, LocalVector<ObjectID> &r_nodes) {
	if (Object::cast_to<Node3D>(p_root) && p_root->has_method(SNAME("get_intersection"))) {
		r_nodes.push_back(p_root->get_instance_id());
	}
	for (int i = 0; i < p_root->get_child_count(); i++) {
		find_nodes(p_root->get_child(i), r_nodes);
	}
}

bool InstanceMapGround::intersect_segment(Node3D *p_node, const Vector3 &p_from, const Vector3 &p_to, Vector3 &r_position) {
	const real_t length = p_from.distance_to(p_to);
	if (length <= CMP_EPSILON) {
		return false;
	}
	const Vector3 direction = (p_to - p_from) / length;
	if (!_intersect_ray(p_node, p_from, direction, length, r_position)) {
		return false;
	}
	const Vector3 down(0, -1, 0);
	if (!direction.is_equal_approx(down)) {
		// Stepping along a slanted ray overshoots. Straight down, terrains know the exact height.
		Vector3 exact;
		if (_intersect_ray(p_node, r_position - down * TOLERANCE, down, TOLERANCE * 2.0, exact)) {
			r_position = exact;
		}
	}
	return true;
}
