/**************************************************************************/
/*  test_instance_map_ground.h                                            */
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

#ifdef TOOLS_ENABLED

#include "../editor/instance_map_ground.h"

#include "core/object/class_db.h"
#include "scene/3d/node_3d.h"
#include "tests/test_macros.h"

#include <cfloat>

namespace TestInstanceMapGround {

// A slope that rises by 0.5 m per meter along X. Like many terrains, it walks along the ray in steps of 1 m.
class SlopeTerrain : public Node3D {
	GDCLASS(SlopeTerrain, Node3D);

protected:
	static void _bind_methods() {
		ClassDB::bind_method(D_METHOD("get_intersection", "from", "direction", "exact"), &SlopeTerrain::get_intersection, DEFVAL(false));
	}

public:
	Vector3 miss = Vector3(Math::INF, Math::INF, Math::INF);

	static real_t get_height(const Vector3 &p_position) { return p_position.x * 0.5; }

	Vector3 get_intersection(const Vector3 &p_from, const Vector3 &p_direction, bool p_exact) const {
		if (p_direction.y < -0.9999) {
			// Like Terrain3D, this ignores whether the ground is above the start.
			return Vector3(p_from.x, get_height(p_from), p_from.z);
		}
		for (int i = 0; i < 1000; i++) {
			const Vector3 position = p_from + p_direction * i;
			if (position.y <= get_height(position)) {
				return position;
			}
		}
		return miss;
	}
};

// Has a method of the same name that does something else.
class UnrelatedNode : public Node3D {
	GDCLASS(UnrelatedNode, Node3D);

protected:
	static void _bind_methods() {
		ClassDB::bind_method(D_METHOD("get_intersection", "road"), &UnrelatedNode::get_intersection);
	}

public:
	int get_intersection(int p_road) const { return p_road; }
};

TEST_CASE("[SceneTree][InstanceMap3D] Ground of terrain nodes") {
	GDREGISTER_CLASS(SlopeTerrain);
	GDREGISTER_CLASS(UnrelatedNode);

	SlopeTerrain *terrain = memnew(SlopeTerrain);
	Vector3 position;

	SUBCASE("Slanted rays end exactly on the ground") {
		REQUIRE(InstanceMapGround::intersect_segment(terrain, Vector3(0, 50, 0), Vector3(100, -20, 30), position));
		CHECK(position.y == doctest::Approx(SlopeTerrain::get_height(position)));
		CHECK(position.x > 30.0);
	}

	SUBCASE("Ground beyond either end of the segment doesn't count") {
		CHECK(InstanceMapGround::intersect_segment(terrain, Vector3(20, 15, 0), Vector3(20, 5, 0), position));
		CHECK(position.is_equal_approx(Vector3(20, 10, 0)));
		CHECK_FALSE(InstanceMapGround::intersect_segment(terrain, Vector3(20, 30, 0), Vector3(20, 11, 0), position));
		CHECK_FALSE(InstanceMapGround::intersect_segment(terrain, Vector3(20, 9, 0), Vector3(20, 0, 0), position));
		CHECK_FALSE(InstanceMapGround::intersect_segment(terrain, Vector3(20, 15, 0), Vector3(20, 15, 0), position));
	}

	SUBCASE("All ways to report a miss are understood") {
		const double values[] = { Math::INF, -Math::INF, Math::NaN, FLT_MAX };
		for (const double value : values) {
			terrain->miss = Vector3(value, value, value);
			CHECK_FALSE(InstanceMapGround::intersect_segment(terrain, Vector3(0, 50, 0), Vector3(0, 100, 10), position));
		}
	}

	SUBCASE("Nodes are found by their method, and others with the same name are harmless") {
		Node *root = memnew(Node);
		Node3D *group = memnew(Node3D);
		UnrelatedNode *unrelated = memnew(UnrelatedNode);
		root->add_child(group);
		group->add_child(terrain);
		root->add_child(unrelated);

		LocalVector<ObjectID> nodes;
		InstanceMapGround::find_nodes(root, nodes);
		CHECK(nodes.has(terrain->get_instance_id()));
		CHECK_FALSE(nodes.has(group->get_instance_id()));
		CHECK_FALSE(InstanceMapGround::intersect_segment(unrelated, Vector3(0, 50, 0), Vector3(0, -50, 0), position));

		group->remove_child(terrain);
		memdelete(root);
	}

	memdelete(terrain);
}

} // namespace TestInstanceMapGround

#endif // TOOLS_ENABLED
