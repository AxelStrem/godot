/**************************************************************************/
/*  plate_profile.h                                                       */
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

#include "mesh_topology.h"

#include "core/templates/vector.h"

namespace ClosedMeshInternal {

// The pattern on a plate: heights that repeat over X and Z, with a slope between
// one and the next. What sticks out most is at zero and the grooves are below it,
// so the height of a plate is that of its tips. An empty one is a flat plate.
//
// Points are given and normals returned as seen by the plate: Y is how far a
// point is in front of the tips, for a lid that faces down as well.
struct PlateProfile {
	double size[2] = {};
	double offset[2] = {};
	// Along X and Z. The heights are row by row along X.
	int32_t counts[2] = {};
	Vector<float> heights;

	bool is_empty() const { return heights.is_empty(); }

	// Turns the heights upside down.
	void flip();
	// Moves the tips to zero, and returns by how much they stood out. For one that
	// turns out to be flat this leaves an empty one.
	float normalize();

	// Looks up for each cell what is within this distance of it, so that places on
	// or over something flat are quick. Answers can differ by rounding, so what has
	// to come out the same every time is asked without.
	void prepare(double p_distance);
	void clear_prepared() { ranges.clear(); }

	double get_height(double p_x, double p_z) const;
	// How far a point is from the nearest place of the profile, below zero behind
	// it, and the way out from there. Further in front than `p_reach` it only says
	// `p_reach`, which is quicker.
	double get_distance(const Vec3d &p_point, double p_reach, Vec3d &r_normal) const;

private:
	// The lowest and the highest place around each cell, for `prepare`.
	struct Range {
		float low;
		float high;
	};
	Vector<Range> ranges;
	double range_distance = 0.0;

	// The corners of the cell at these numbers, which may be past the ends.
	void _get_cell(int32_t p_x, int32_t p_z, Vec3d r_corners[4]) const;
	// Cells are two triangles that meet between the corners that are more alike,
	// so that a pattern that is symmetric stays so.
	static bool _is_split_at_first(const Vec3d p_corners[4]);
	static double _get_height(const Vec3d p_corners[4], double p_u, double p_v);
};

} // namespace ClosedMeshInternal
