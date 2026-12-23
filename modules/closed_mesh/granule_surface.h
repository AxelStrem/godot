/**************************************************************************/
/*  granule_surface.h                                                     */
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

namespace ClosedMeshInternal {

// Points sorted into cubes, to find those near a place.
class PointGrid {
	Vec3d origin;
	double inverse_cell = 0.0;
	int32_t dims[3] = {};
	LocalVector<int32_t> starts;
	LocalVector<int32_t> ids;
	const Vec3d *points = nullptr;
	int32_t count = 0;

	int32_t _coordinate(double p_value, int p_axis) const {
		return int32_t(CLAMP(Math::floor(p_value * inverse_cell), -1.0, double(dims[p_axis])));
	}

public:
	// `points` have to outlive the grid. The cell is about the distance asked for.
	void build(const Vec3d *p_points, int32_t p_count, double p_cell);

	// Calls with the number and squared distance of each point nearer than this,
	// always in the same order.
	template <typename F>
	void for_each_near(const Vec3d &p_place, double p_distance, F &&p_function) const {
		const Vec3d local = p_place - origin;
		const int32_t low[3] = { MAX(_coordinate(local.x - p_distance, 0), 0), MAX(_coordinate(local.y - p_distance, 1), 0), MAX(_coordinate(local.z - p_distance, 2), 0) };
		const int32_t high[3] = { MIN(_coordinate(local.x + p_distance, 0), dims[0] - 1), MIN(_coordinate(local.y + p_distance, 1), dims[1] - 1), MIN(_coordinate(local.z + p_distance, 2), dims[2] - 1) };
		const double limit = p_distance * p_distance;
		for (int32_t x = low[0]; x <= high[0]; x++) {
			for (int32_t y = low[1]; y <= high[1]; y++) {
				const int32_t row = (x * dims[1] + y) * dims[2];
				if (low[2] > high[2]) {
					continue;
				}
				for (int32_t i = starts[row + low[2]]; i < starts[row + high[2] + 1]; i++) {
					const double squared = (points[ids[i]] - p_place).length_squared();
					if (squared < limit) {
						p_function(ids[i], squared);
					}
				}
			}
		}
	}

	// The nearest point however far it is, or -1 if there are none.
	int32_t find_nearest(const Vec3d &p_place, double p_first_distance) const;
};

// The nearest point of a triangle. The region is 0 for the inside, 1 to 3 for a
// corner and 4 to 6 for the edge that begins at it.
Vec3d find_nearest_on_triangle(const Vec3d &p_a, const Vec3d &p_b, const Vec3d &p_c, const Vec3d &p_point, int &r_region);

// Closed surfaces that stay where they are, to find what a point near them
// touches. A plane stands for the surface there: it goes through the nearest
// point, and its normal points out of the solid.
class SurfaceGrid {
public:
	struct Surface {
		const Vec3d *vertices = nullptr;
		int32_t vertex_count = 0;
		const int32_t *triangles = nullptr;
		int32_t triangle_count = 0;
	};

	struct Contact {
		int32_t surface;
		Vec3d normal;
		// Of the point from the plane, below zero inside the solid.
		double distance;
		// At an outer edge the two sides that meet there, for the first of which the
		// above stands. A point is in the solid only if it is behind both.
		bool is_edge;
		Vec3d edge_normal;
		double edge_distance;
	};
	static constexpr int MAX_CONTACTS = 4;

	// A point on an edge that sticks out.
	struct EdgePoint {
		Vec3d position;
		Vec3d normal;
		int32_t surface;
	};

	// The surfaces are read when the grid is built, and not later. `reach` is how
	// far from a surface it is still found, and `edge_step` how far apart points
	// on its edges are at most, or zero for none.
	void set_surfaces(const LocalVector<Surface> &p_surfaces, double p_reach, double p_edge_step);
	// Sorts the triangles in this box, which has to be done before asking.
	void cover(const Vec3d &p_low, const Vec3d &p_high);
	bool is_covering(const Vec3d &p_low, const Vec3d &p_high) const;
	const LocalVector<EdgePoint> &get_edge_points() const { return edge_points; }
	bool is_empty() const { return triangles.is_empty(); }
	// Whether there may be anything within reach of a point.
	bool is_near(const Vec3d &p_point) const;

	// What a point within reach touches: the nearest place of each surface, and
	// where one has an inner corner, the other sides of the corner as well.
	int find_contacts(const Vec3d &p_point, Contact r_contacts[MAX_CONTACTS]) const;

private:
	struct Triangle {
		Vec3d a, b, c;
		Vec3d normal;
		// Of its three corners and the edges that begin there, not unit vectors.
		Vec3d corner_normals[3];
		Vec3d edge_normals[3];
		int32_t surface;
	};

	struct Hit {
		const Triangle *triangle;
		Vec3d nearest;
		double squared;
		int region;
	};

	LocalVector<Triangle> triangles;
	LocalVector<EdgePoint> edge_points;
	double reach = 0.0;

	bool covered = false;
	Vec3d box_low = { 0.0, 0.0, 0.0 };
	Vec3d box_high = { 0.0, 0.0, 0.0 };
	double cell = 0.0;
	int32_t dims[3] = {};
	LocalVector<int32_t> starts;
	LocalVector<int32_t> ids;

	int32_t _find_cell(const Vec3d &p_point) const;
	static Contact _get_contact(const Hit &p_hit, const Vec3d &p_point);
	bool _find_edge(const Hit &p_hit, const Vec3d &p_point, int32_t p_from, int32_t p_to, Contact &r_contact) const;
};

// Calls with points spread over triangles so that none stands for a piece longer
// than about `p_length`, and with the area each stands for. The points are at
// the corners of the pieces, vertices of the mesh themselves among them, or with
// `CENTERS` in the middle of them.
//
// The function gets the triangle, how much of the second and third corner the
// point is, and the area.
template <bool CENTERS, typename F>
void sample_triangles(const Vec3d *p_vertices, const int32_t *p_triangles, int32_t p_triangle_count, double p_length, F &&p_function) {
	for (int32_t t = 0; t < p_triangle_count; t++) {
		const Vec3d &a = p_vertices[p_triangles[t * 3]];
		const Vec3d ab = p_vertices[p_triangles[t * 3 + 1]] - a;
		const Vec3d ac = p_vertices[p_triangles[t * 3 + 2]] - a;
		const double longest = Math::sqrt(MAX(MAX(ab.length_squared(), ac.length_squared()), (ab - ac).length_squared()));
		const int32_t n = int32_t(CLAMP(Math::ceil(longest / p_length - 1e-6), 1.0, 1000.0));
		const double piece = ab.cross(ac).length() * 0.5 / (double(n) * n);
		const double step = 1.0 / n;
		if constexpr (CENTERS) {
			for (int32_t i = 0; i < n; i++) {
				for (int32_t j = 0; j < n - i; j++) {
					p_function(t, (i + 1.0 / 3.0) * step, (j + 1.0 / 3.0) * step, piece);
					if (j < n - i - 1) {
						p_function(t, (i + 2.0 / 3.0) * step, (j + 2.0 / 3.0) * step, piece);
					}
				}
			}
		} else {
			for (int32_t i = 0; i <= n; i++) {
				for (int32_t j = 0; j <= n - i; j++) {
					// A third of each piece around: one at a corner of the triangle,
					// three on its edges and six within.
					const int32_t sides = (i == 0) + (j == 0) + (i + j == n);
					p_function(t, i * step, j * step, piece * (sides == 2 ? 1.0 : (sides == 1 ? 3.0 : 6.0)) / 3.0);
				}
			}
		}
	}
}

} // namespace ClosedMeshInternal
