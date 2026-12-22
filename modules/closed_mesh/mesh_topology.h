/**************************************************************************/
/*  mesh_topology.h                                                       */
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

#include "core/math/math_funcs.h"
#include "core/templates/hashfuncs.h"
#include "core/templates/local_vector.h"

// What ClosedMesh and its plane splitter share. Everything is in doubles
// whatever real_t is, so that many cuts one after another stay exact.
namespace ClosedMeshInternal {

// No default values, so that arrays of these can be resized without being
// cleared first.
struct Vec3d {
	double x, y, z;

	Vec3d operator+(const Vec3d &p_v) const { return { x + p_v.x, y + p_v.y, z + p_v.z }; }
	Vec3d operator-(const Vec3d &p_v) const { return { x - p_v.x, y - p_v.y, z - p_v.z }; }
	Vec3d operator*(double p_s) const { return { x * p_s, y * p_s, z * p_s }; }
	double dot(const Vec3d &p_v) const { return x * p_v.x + y * p_v.y + z * p_v.z; }
	Vec3d cross(const Vec3d &p_v) const { return { y * p_v.z - z * p_v.y, z * p_v.x - x * p_v.z, x * p_v.y - y * p_v.x }; }
	double length_squared() const { return dot(*this); }
	double length() const { return Math::sqrt(dot(*this)); }
	Vec3d normalized() const {
		const double l = length();
		return l > 0.0 ? *this * (1.0 / l) : Vec3d{ 0.0, 0.0, 0.0 };
	}
	// A unit vector at right angles to this one, which has to be a unit vector.
	Vec3d perpendicular() const {
		const double ax = Math::abs(x);
		const double ay = Math::abs(y);
		const double az = Math::abs(z);
		const Vec3d axis = ax <= ay && ax <= az ? Vec3d{ 1.0, 0.0, 0.0 } : (ay <= az ? Vec3d{ 0.0, 1.0, 0.0 } : Vec3d{ 0.0, 0.0, 1.0 });
		return axis.cross(*this).normalized();
	}
	bool is_finite() const { return Math::is_finite(x) && Math::is_finite(y) && Math::is_finite(z); }
};

struct Vec2d {
	double x, y;

	Vec2d operator-(const Vec2d &p_v) const { return { x - p_v.x, y - p_v.y }; }
	double dot(const Vec2d &p_v) const { return x * p_v.x + y * p_v.y; }
	double cross(const Vec2d &p_v) const { return x * p_v.y - y * p_v.x; }
	double length() const { return Math::sqrt(dot(*this)); }
};

// Directed edges, each with a number of the caller's. A closed mesh uses every
// directed edge once, and the opposite one once.
class EdgeMap {
	struct Slot {
		int32_t from = -1;
		int32_t to = -1;
		int32_t value = -1;
	};

	LocalVector<Slot> slots;
	uint32_t mask = 0;

	uint32_t _slot(int32_t p_from, int32_t p_to) const {
		const uint64_t key = (uint64_t(uint32_t(p_from)) << 32) | uint32_t(p_to);
		uint32_t i = uint32_t(hash_one_uint64(key)) & mask;
		while (slots[i].from != -1 && (slots[i].from != p_from || slots[i].to != p_to)) {
			i = (i + 1) & mask;
		}
		return i;
	}

public:
	// Empties the map and makes room for this many edges, which is a limit.
	void reset(uint32_t p_edges) {
		uint32_t capacity = 16;
		while (capacity < p_edges * 2) {
			capacity *= 2;
		}
		slots.clear();
		slots.resize_initialized(capacity);
		mask = capacity - 1;
	}

	// False if the edge is there already.
	bool insert(int32_t p_from, int32_t p_to, int32_t p_value) {
		Slot &slot = slots[_slot(p_from, p_to)];
		if (slot.from != -1) {
			return false;
		}
		slot.from = p_from;
		slot.to = p_to;
		slot.value = p_value;
		return true;
	}

	// The edge's number, or null.
	int32_t *find(int32_t p_from, int32_t p_to) {
		Slot &slot = slots[_slot(p_from, p_to)];
		return slot.from == -1 ? nullptr : &slot.value;
	}
};

} // namespace ClosedMeshInternal
