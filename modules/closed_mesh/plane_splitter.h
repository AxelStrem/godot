/**************************************************************************/
/*  plane_splitter.h                                                      */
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

// Divides a closed mesh by a plane into two closed halves.
//
// Vertices close to the plane are taken as on it, triangles that do not cross
// it are passed on as they are, and the hole the plane leaves is closed by the
// same triangles on both halves, turned over on one of them.
//
// Neighbouring triangles that lie in one plane and share a row are divided as
// one polygon, so no vertex is left where the cut crosses the edge between
// them. This is what keeps a mesh that is cut again and again from growing: a
// flat face keeps two triangles less than it has corners.
class PlaneSplitter {
public:
	using Vec2d = ClosedMeshInternal::Vec2d;
	using Vec3d = ClosedMeshInternal::Vec3d;

	// The row of the triangles that close the hole.
	static constexpr int32_t CUT_ROW = -1;

	enum Side {
		SIDE_BOTH,
		SIDE_BELOW,
		SIDE_ABOVE,
	};

	struct Half {
		// Vertices from `vertex_count` on are in `points`.
		LocalVector<int32_t> triangles;
		LocalVector<int32_t> rows;
		// How many of the triangles, the first ones, are unchanged.
		uint32_t kept = 0;

		void clear();
		void add(int32_t p_a, int32_t p_b, int32_t p_c, int32_t p_row);
	};

	const Vec3d *vertices = nullptr;
	const int32_t *triangles = nullptr;
	const int32_t *rows = nullptr;
	int32_t vertex_count = 0;
	int32_t triangle_count = 0;

	// The normal is a unit vector, pointing to the side called above.
	Vec3d normal = { 0.0, 1.0, 0.0 };
	double offset = 0.0;
	double snap = 0.0;

	LocalVector<Vec3d> points;
	Half below;
	Half above;

	// Says where each vertex is, and which sides hold anything of the mesh.
	Side classify();
	bool is_on_plane(int32_t p_vertex) const { return sides[p_vertex] == 0; }

	// Fills the halves, after `classify`. False when one of them is not a closed
	// mesh whose edges are each used once in each direction, as when the solid
	// touches itself along an edge lying in the plane. With `p_weld`, new
	// vertices closer to each other than the snap distance are made one.
	bool divide(bool p_weld);

private:
	// A triangle the plane passes through. Going round it, the way from above to
	// below is `down` and the way back `up`. Either is an edge, given by its two
	// vertices, or a vertex on the plane, with -1 for the second.
	struct Crossing {
		int32_t triangle;
		int32_t down[2];
		int32_t up[2];
		int32_t next;
		bool has_previous;
		bool visited;
	};

	// Triangles divided as one polygon, from the point `start` on the plane to
	// `end`, below the plane on the left as seen from outside.
	struct Run {
		int32_t row;
		int32_t start;
		int32_t end;
		uint32_t lower_begin;
		uint32_t lower_count;
		uint32_t upper_begin;
		uint32_t upper_count;
	};

	struct CapEdge {
		int32_t from;
		int32_t to;
	};

	// The plane the triangles of a run lie in.
	struct Flat {
		Vec3d origin;
		Vec3d normal;
		double area = 0.0;
	};

	LocalVector<double> distances;
	LocalVector<int8_t> sides;
	LocalVector<Crossing> crossings;
	LocalVector<Run> runs;
	LocalVector<int32_t> lower_chain;
	LocalVector<int32_t> upper_chain;
	LocalVector<CapEdge> cap_edges;
	LocalVector<int32_t> polygon;
	LocalVector<int32_t> order;
	LocalVector<Vec2d> flattened;
	LocalVector<int32_t> ears;
	LocalVector<bool> marked;
	ClosedMeshInternal::EdgeMap edge_map;

	const Vec3d &_position(int32_t p_id) const { return p_id < vertex_count ? vertices[p_id] : points[p_id - vertex_count]; }
	int32_t _add_point(const int32_t p_edge[2]);
	void _add_crossing(int32_t p_triangle);
	Flat _flat_of(int32_t p_triangle) const;
	bool _is_within(const Flat &p_flat, int32_t p_triangle) const;
	bool _extend_flat(Flat &r_flat, uint32_t p_first, uint32_t p_next) const;
	void _trace(uint32_t p_first);
	void _weld_runs();
	void _divide_run(const Run &p_run);
	void _triangulate_polygon(Half &r_half, int32_t p_row);
	void _clip_ears(double p_tolerance);
	bool _collect_cap_edges(const LocalVector<CapEdge> &p_flat_edges);
	bool _close_cap();
	bool _is_closed(const Half &p_half);
};
