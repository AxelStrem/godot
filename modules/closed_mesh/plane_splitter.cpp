/**************************************************************************/
/*  plane_splitter.cpp                                                    */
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

#include "plane_splitter.h"

#include "core/templates/hash_map.h"

#include <manifold/polygon.h>

using namespace ClosedMeshInternal;

// Triangles are taken as lying in one plane when none of their vertices is
// further off it than this share of the snap distance.
static constexpr double FLAT_SHARE = 0.1;

// Loops of up to this many corners are triangulated here, by an even choice of
// triangles that takes a time growing with the cube of the corners at worst.
// Longer ones, and ones with holes, go to Manifold.
static constexpr uint32_t MAX_SIMPLE_LOOP = 40;

void PlaneSplitter::Half::clear() {
	triangles.clear();
	rows.clear();
	kept = 0;
}

void PlaneSplitter::Half::add(int32_t p_a, int32_t p_b, int32_t p_c, int32_t p_row) {
	triangles.push_back(p_a);
	triangles.push_back(p_b);
	triangles.push_back(p_c);
	rows.push_back(p_row);
}

PlaneSplitter::Side PlaneSplitter::classify() {
	distances.resize_uninitialized(vertex_count);
	sides.resize_uninitialized(vertex_count);
	bool any_below = false;
	bool any_above = false;
	for (int32_t i = 0; i < vertex_count; i++) {
		const double distance = normal.dot(vertices[i]) - offset;
		distances[i] = distance;
		if (Math::abs(distance) <= snap) {
			sides[i] = 0;
		} else if (distance < 0.0) {
			sides[i] = -1;
			any_below = true;
		} else {
			sides[i] = 1;
			any_above = true;
		}
	}
	if (any_below && any_above) {
		return SIDE_BOTH;
	}
	return any_above ? SIDE_ABOVE : SIDE_BELOW;
}

// The point where an edge crosses the plane. Both triangles of the edge use the
// one point, and it is worked out from the lower vertex, so it does not depend
// on which of them comes first.
int32_t PlaneSplitter::_add_point(const int32_t p_edge[2]) {
	const int32_t low = MIN(p_edge[0], p_edge[1]);
	const int32_t high = MAX(p_edge[0], p_edge[1]);
	const double t = distances[low] / (distances[low] - distances[high]);
	points.push_back(vertices[low] + (vertices[high] - vertices[low]) * t);
	return vertex_count + int32_t(points.size()) - 1;
}

void PlaneSplitter::_add_crossing(int32_t p_triangle) {
	const int32_t *corners = triangles + p_triangle * 3;
	Crossing crossing;
	crossing.triangle = p_triangle;
	crossing.next = -1;
	crossing.has_previous = false;
	crossing.visited = false;
	for (int k = 0; k < 3; k++) {
		const int32_t a = corners[k];
		const int32_t b = corners[(k + 1) % 3];
		if (sides[a] == 0) {
			int32_t *way = sides[b] < 0 ? crossing.down : crossing.up;
			way[0] = a;
			way[1] = -1;
		} else if (sides[a] * sides[b] < 0) {
			int32_t *way = sides[b] < 0 ? crossing.down : crossing.up;
			way[0] = a;
			way[1] = b;
		}
	}
	crossings.push_back(crossing);
}

PlaneSplitter::Flat PlaneSplitter::_flat_of(int32_t p_triangle) const {
	const int32_t *corners = triangles + p_triangle * 3;
	const Vec3d &a = vertices[corners[0]];
	const Vec3d ab = vertices[corners[1]] - a;
	const Vec3d ac = vertices[corners[2]] - a;
	const Vec3d bc = ac - ab;
	const Vec3d doubled = ab.cross(ac);
	Flat flat;
	flat.origin = a;
	flat.area = doubled.length();
	// The normal of a triangle this thin says nothing.
	const double longest = MAX(ab.length_squared(), MAX(ac.length_squared(), bc.length_squared()));
	if (flat.area <= longest * 1e-12) {
		flat.area = 0.0;
	}
	flat.normal = flat.area > 0.0 ? doubled * (1.0 / flat.area) : Vec3d{ 0.0, 0.0, 0.0 };
	return flat;
}

bool PlaneSplitter::_is_within(const Flat &p_flat, int32_t p_triangle) const {
	const double tolerance = snap * FLAT_SHARE;
	const int32_t *corners = triangles + p_triangle * 3;
	for (int k = 0; k < 3; k++) {
		if (Math::abs(p_flat.normal.dot(vertices[corners[k]] - p_flat.origin)) > tolerance) {
			return false;
		}
	}
	return true;
}

// Whether the triangle of `order[p_next]` lies in one plane with the ones from
// `order[p_first]` on, which it follows. The plane is the largest triangle's.
bool PlaneSplitter::_extend_flat(Flat &r_flat, uint32_t p_first, uint32_t p_next) const {
	const int32_t triangle = crossings[order[p_next]].triangle;
	if (rows[triangle] != rows[crossings[order[p_first]].triangle]) {
		return false;
	}
	const Flat flat = _flat_of(triangle);
	if (r_flat.area == 0.0 && flat.area == 0.0) {
		return false;
	}
	if (r_flat.area > 0.0 && flat.area > 0.0 && r_flat.normal.dot(flat.normal) <= 0.0) {
		return false;
	}
	if (flat.area <= r_flat.area) {
		return _is_within(r_flat, triangle);
	}
	for (uint32_t i = p_first; i < p_next; i++) {
		if (!_is_within(flat, crossings[order[i]].triangle)) {
			return false;
		}
	}
	r_flat = flat;
	return true;
}

// Follows the plane from triangle to triangle and gathers the runs.
void PlaneSplitter::_trace(uint32_t p_first) {
	order.clear();
	int32_t current = p_first;
	while (current != -1 && !crossings[current].visited) {
		crossings[current].visited = true;
		order.push_back(current);
		current = crossings[current].next;
	}
	const uint32_t count = order.size();
	const bool is_loop = current != -1;
	if (is_loop) {
		// Begin where the surface bends, so that no flat stretch is cut in two.
		for (uint32_t i = 0; i < count; i++) {
			const uint32_t pair[2] = { i, (i + 1) % count };
			const int32_t a = crossings[order[pair[0]]].triangle;
			const int32_t b = crossings[order[pair[1]]].triangle;
			const Flat flat_a = _flat_of(a);
			const Flat flat_b = _flat_of(b);
			const bool a_is_larger = flat_a.area >= flat_b.area;
			const Flat &larger = a_is_larger ? flat_a : flat_b;
			if (rows[a] == rows[b] && larger.area > 0.0 && flat_a.normal.dot(flat_b.normal) >= 0.0 && _is_within(larger, a_is_larger ? b : a)) {
				continue;
			}
			LocalVector<int32_t> turned;
			turned.reserve(count);
			for (uint32_t k = 0; k < count; k++) {
				turned.push_back(order[(pair[1] + k) % count]);
			}
			order = turned;
			break;
		}
	}

	const Crossing &first = crossings[order[0]];
	const int32_t first_point = first.down[1] == -1 ? first.down[0] : _add_point(first.down);
	int32_t start = first_point;
	uint32_t i = 0;
	while (i < count) {
		const uint32_t run_first = i;
		Flat flat = _flat_of(crossings[order[i]].triangle);
		Run run;
		run.row = rows[crossings[order[i]].triangle];
		run.start = start;
		run.lower_begin = lower_chain.size();
		run.upper_begin = upper_chain.size();
		while (true) {
			// Going from `down` to `up` along either side, a triangle begins with
			// the vertex the one before it ended with.
			const Crossing &crossing = crossings[order[i]];
			const int32_t *corners = triangles + crossing.triangle * 3;
			int k = 0;
			while (corners[k] != crossing.down[0]) {
				k++;
			}
			for (int step = 1; step <= 2; step++) {
				const int32_t vertex = corners[(k + step) % 3];
				if (sides[vertex] < 0 && (lower_chain.size() == run.lower_begin || lower_chain[lower_chain.size() - 1] != vertex)) {
					lower_chain.push_back(vertex);
				}
			}
			for (int step = 0; step <= 2; step++) {
				const int32_t vertex = corners[(k + 3 - step) % 3];
				if (sides[vertex] > 0 && (upper_chain.size() == run.upper_begin || upper_chain[upper_chain.size() - 1] != vertex)) {
					upper_chain.push_back(vertex);
				}
			}
			i++;
			// A run never goes all the way round, or it would end where it began.
			if (i == count || (is_loop && i - run_first == count - 1) || !_extend_flat(flat, run_first, i)) {
				break;
			}
		}
		const Crossing &last = crossings[order[i - 1]];
		if (last.up[1] == -1) {
			run.end = last.up[0];
		} else {
			run.end = i == count && is_loop ? first_point : _add_point(last.up);
		}
		run.lower_count = lower_chain.size() - run.lower_begin;
		run.upper_count = upper_chain.size() - run.upper_begin;
		runs.push_back(run);
		start = run.end;
	}
}

// Makes new vertices that nearly meet one, so that a cut close to a corner does
// not leave an edge shorter than the snap distance. The mesh's own vertices
// are never joined to each other.
void PlaneSplitter::_weld_runs() {
	HashMap<int32_t, int32_t> joined;
	auto root_of = [&](int32_t p_id) {
		const HashMap<int32_t, int32_t>::Iterator E = joined.find(p_id);
		return E ? E->value : p_id;
	};
	for (const Run &run : runs) {
		int32_t a = root_of(run.start);
		int32_t b = root_of(run.end);
		if (a == b || (a < vertex_count && b < vertex_count)) {
			continue;
		}
		if ((_position(a) - _position(b)).length_squared() >= snap * snap) {
			continue;
		}
		// The lower number stays, which is the mesh's own vertex if one is.
		if (a > b) {
			SWAP(a, b);
		}
		for (KeyValue<int32_t, int32_t> &E : joined) {
			if (E.value == b) {
				E.value = a;
			}
		}
		joined[b] = a;
	}
	if (joined.is_empty()) {
		return;
	}
	for (Run &run : runs) {
		run.start = root_of(run.start);
		run.end = root_of(run.end);
	}
}

// Triangulates the loop in `flattened`, leaving the triangles in `ears` as
// triples of its indices. Takes the ear with the largest height each time, and
// avoids one whose far edge passes over another corner: the edge would then
// run along the loop's own, and the face on the other side could have it too.
void PlaneSplitter::_clip_ears(double p_tolerance) {
	const uint32_t count = flattened.size();
	ears.clear();
	if (count < 3) {
		return;
	}
	uint32_t next[MAX_SIMPLE_LOOP];
	uint32_t previous[MAX_SIMPLE_LOOP];
	int tiers[MAX_SIMPLE_LOOP];
	double heights[MAX_SIMPLE_LOOP];
	for (uint32_t i = 0; i < count; i++) {
		next[i] = (i + 1) % count;
		previous[i] = (i + count - 1) % count;
		tiers[i] = -1;
	}

	uint32_t first = 0;
	for (uint32_t left = count; left > 3; left--) {
		uint32_t best = first;
		uint32_t i = first;
		for (uint32_t step = 0; step < left; step++, i = next[i]) {
			// An ear with nothing in its way stays one as others are cut off.
			if (tiers[i] != 3) {
				const uint32_t ia = previous[i];
				const uint32_t ic = next[i];
				const Vec2d &a = flattened[ia];
				const Vec2d &b = flattened[i];
				const Vec2d &c = flattened[ic];
				const Vec2d ab = b - a;
				const Vec2d bc = c - b;
				const Vec2d ca = a - c;
				const double lab = ab.length();
				const double lbc = bc.length();
				const double lca = ca.length();
				const double longest = MAX(lab, MAX(lbc, lca));
				heights[i] = longest > 0.0 ? ab.cross(bc) / longest : 0.0;
				if (heights[i] < -p_tolerance) {
					tiers[i] = 0;
				} else if (heights[i] <= p_tolerance) {
					tiers[i] = 1;
				} else {
					double deepest = -Math::INF;
					for (uint32_t k = next[ic]; k != ia; k = next[k]) {
						const Vec2d &p = flattened[k];
						const double inside = MIN(ab.cross(p - a) / lab, MIN(bc.cross(p - b) / lbc, ca.cross(p - c) / lca));
						deepest = MAX(deepest, inside);
					}
					tiers[i] = deepest < -p_tolerance ? 3 : (deepest <= p_tolerance ? 2 : 0);
				}
			}
			if (tiers[i] > tiers[best] || (tiers[i] == tiers[best] && heights[i] > heights[best])) {
				best = i;
			}
		}
		ears.push_back(previous[best]);
		ears.push_back(best);
		ears.push_back(next[best]);
		tiers[previous[best]] = -1;
		tiers[next[best]] = -1;
		next[previous[best]] = next[best];
		previous[next[best]] = previous[best];
		first = next[best];
	}
	ears.push_back(previous[first]);
	ears.push_back(first);
	ears.push_back(next[first]);
}

// Adds the loop in `polygon`, the part of a flat face on one side.
void PlaneSplitter::_triangulate_polygon(Half &r_half, int32_t p_row) {
	const uint32_t count = polygon.size();
	if (count < 3) {
		return;
	}
	if (count == 3) {
		r_half.add(polygon[0], polygon[1], polygon[2], p_row);
		return;
	}
	const Vec3d origin = _position(polygon[0]);
	Vec3d doubled = { 0.0, 0.0, 0.0 };
	for (uint32_t i = 1; i + 1 < count; i++) {
		doubled = doubled + (_position(polygon[i]) - origin).cross(_position(polygon[i + 1]) - origin);
	}
	Vec3d facing = doubled.normalized();
	if (facing.length_squared() == 0.0) {
		facing = { 0.0, 1.0, 0.0 };
	}
	const Vec3d u = facing.perpendicular();
	const Vec3d w = facing.cross(u);
	if (count <= MAX_SIMPLE_LOOP) {
		flattened.clear();
		for (int32_t id : polygon) {
			const Vec3d p = _position(id) - origin;
			flattened.push_back({ p.dot(u), p.dot(w) });
		}
		_clip_ears(snap * FLAT_SHARE);
		for (uint32_t i = 0; i < ears.size(); i += 3) {
			r_half.add(polygon[ears[i]], polygon[ears[i + 1]], polygon[ears[i + 2]], p_row);
		}
		return;
	}
	manifold::PolygonsIdx loops(1);
	for (int32_t id : polygon) {
		const Vec3d p = _position(id) - origin;
		loops[0].push_back({ { p.dot(u), p.dot(w) }, id });
	}
	for (const manifold::ivec3 &t : manifold::TriangulateIdx(loops, -1.0, false)) {
		r_half.add(t[0], t[1], t[2], p_row);
	}
}

void PlaneSplitter::_divide_run(const Run &p_run) {
	polygon.clear();
	polygon.push_back(p_run.start);
	for (uint32_t i = 0; i < p_run.lower_count; i++) {
		polygon.push_back(lower_chain[p_run.lower_begin + i]);
	}
	if (p_run.end != p_run.start) {
		polygon.push_back(p_run.end);
	}
	_triangulate_polygon(below, p_run.row);

	polygon.clear();
	polygon.push_back(p_run.end);
	for (uint32_t i = p_run.upper_count; i > 0; i--) {
		polygon.push_back(upper_chain[p_run.upper_begin + i - 1]);
	}
	if (p_run.end != p_run.start) {
		polygon.push_back(p_run.start);
	}
	_triangulate_polygon(above, p_run.row);
}

// The outline of the hole in the half below, as seen from above it, with the
// hole on the left. The hole in the other half has the same outline, turned
// round: every edge in the plane without a partner on one side has it on the
// other. `p_flat_edges` are the edges in the plane of the unchanged triangles
// below.
bool PlaneSplitter::_collect_cap_edges(const LocalVector<CapEdge> &p_flat_edges) {
	LocalVector<CapEdge> found;
	if (!p_flat_edges.is_empty()) {
		edge_map.reset(p_flat_edges.size());
		for (const CapEdge &edge : p_flat_edges) {
			edge_map.insert(edge.from, edge.to, 0);
		}
		for (const CapEdge &edge : p_flat_edges) {
			if (!edge_map.find(edge.to, edge.from)) {
				found.push_back({ edge.to, edge.from });
			}
		}
	}
	for (const Run &run : runs) {
		if (run.start != run.end) {
			found.push_back({ run.start, run.end });
		}
	}
	// Two edges there and back enclose nothing, and are each other's partner.
	edge_map.reset(found.size());
	for (const CapEdge &edge : found) {
		if (!edge_map.insert(edge.from, edge.to, 0)) {
			return false;
		}
	}
	cap_edges.clear();
	for (const CapEdge &edge : found) {
		if (!edge_map.find(edge.to, edge.from)) {
			cap_edges.push_back(edge);
		}
	}
	return true;
}

// Joins the outline into loops and closes the hole in both halves.
bool PlaneSplitter::_close_cap() {
	const uint32_t count = cap_edges.size();
	if (count == 0) {
		return true;
	}
	const Vec3d u = normal.perpendicular();
	const Vec3d w = normal.cross(u);
	const Vec3d origin = _position(cap_edges[0].from);
	auto flatten = [&](int32_t p_id) {
		const Vec3d p = _position(p_id) - origin;
		return Vec2d{ p.dot(u), p.dot(w) };
	};

	// The edges by the vertex they leave.
	struct Leaving {
		int32_t from;
		uint32_t edge;
		bool operator<(const Leaving &p_other) const { return from == p_other.from ? edge < p_other.edge : from < p_other.from; }
	};
	LocalVector<Leaving> leaving;
	leaving.reserve(count);
	for (uint32_t i = 0; i < count; i++) {
		leaving.push_back({ cap_edges[i].from, i });
	}
	leaving.sort();

	LocalVector<bool> used;
	used.resize_initialized(count);
	manifold::PolygonsIdx loops;
	for (uint32_t first = 0; first < count; first++) {
		if (used[first]) {
			continue;
		}
		loops.emplace_back();
		manifold::SimplePolygonIdx &loop = loops.back();
		uint32_t current = first;
		do {
			used[current] = true;
			const CapEdge &edge = cap_edges[current];
			const Vec2d from = flatten(edge.from);
			loop.push_back({ { from.x, from.y }, edge.from });

			uint32_t low = 0;
			uint32_t high = count;
			while (low < high) {
				const uint32_t middle = (low + high) / 2;
				if (leaving[middle].from < edge.to) {
					low = middle + 1;
				} else {
					high = middle;
				}
			}
			// Where loops touch in a vertex several edges leave it. The one that
			// goes round the same part of the solid is the first one clockwise
			// from the way back.
			const Vec2d at = flatten(edge.to);
			const Vec2d back = from - at;
			int64_t next = -1;
			double next_angle = Math::INF;
			for (uint32_t i = low; i < count && leaving[i].from == edge.to; i++) {
				const uint32_t candidate = leaving[i].edge;
				if (used[candidate] && candidate != first) {
					continue;
				}
				const Vec2d way = flatten(cap_edges[candidate].to) - at;
				double angle = Math::atan2(way.cross(back), way.dot(back));
				if (angle <= 0.0) {
					angle += Math::TAU;
				}
				if (next == -1 || angle < next_angle) {
					next = candidate;
					next_angle = angle;
				}
			}
			if (next == -1) {
				return false;
			}
			current = uint32_t(next);
		} while (current != first);
		if (loop.size() < 3) {
			return false;
		}
	}

	auto add = [&](int32_t p_a, int32_t p_b, int32_t p_c) {
		below.add(p_a, p_b, p_c, CUT_ROW);
		above.add(p_a, p_c, p_b, CUT_ROW);
	};
	if (loops.size() == 1 && loops[0].size() <= MAX_SIMPLE_LOOP) {
		const manifold::SimplePolygonIdx &loop = loops[0];
		flattened.clear();
		for (const manifold::PolyVert &vertex : loop) {
			flattened.push_back({ vertex.pos.x, vertex.pos.y });
		}
		_clip_ears(snap * FLAT_SHARE);
		for (uint32_t i = 0; i < ears.size(); i += 3) {
			add(loop[ears[i]].idx, loop[ears[i + 1]].idx, loop[ears[i + 2]].idx);
		}
		return true;
	}
	for (const manifold::ivec3 &t : manifold::TriangulateIdx(loops, -1.0, false)) {
		add(t[0], t[1], t[2]);
	}
	return true;
}

// Only the edges of the new triangles have to be looked at: the unchanged ones
// had theirs once each before.
bool PlaneSplitter::_is_closed(const Half &p_half) {
	const uint32_t first = p_half.kept * 3;
	const uint32_t count = p_half.triangles.size();
	edge_map.reset(count - first);
	for (uint32_t i = first; i < count; i += 3) {
		for (uint32_t k = 0; k < 3; k++) {
			const int32_t a = p_half.triangles[i + k];
			const int32_t b = p_half.triangles[i + (k + 1) % 3];
			if (a == b || !edge_map.insert(a, b, 0)) {
				return false;
			}
		}
	}
	// An edge between two of the mesh's own vertices can also be an unchanged
	// triangle's, or have its partner there.
	marked.clear();
	uint32_t open = 0;
	for (uint32_t i = first; i < count; i += 3) {
		for (uint32_t k = 0; k < 3; k++) {
			const int32_t a = p_half.triangles[i + k];
			const int32_t b = p_half.triangles[i + (k + 1) % 3];
			const bool is_open = !edge_map.find(b, a);
			if (a < vertex_count && b < vertex_count) {
				if (marked.is_empty()) {
					marked.resize_initialized(vertex_count);
				}
				marked[a] = true;
				marked[b] = true;
				open += is_open ? 1 : 0;
			} else if (is_open) {
				return false;
			}
		}
	}
	if (marked.is_empty()) {
		return true;
	}
	for (uint32_t i = 0; i < first; i += 3) {
		for (uint32_t k = 0; k < 3; k++) {
			const int32_t a = p_half.triangles[i + k];
			const int32_t b = p_half.triangles[i + (k + 1) % 3];
			if (!marked[a] || !marked[b]) {
				continue;
			}
			if (edge_map.find(a, b)) {
				return false;
			}
			if (edge_map.find(b, a)) {
				open--;
			}
		}
	}
	return open == 0;
}

bool PlaneSplitter::divide(bool p_weld) {
	points.clear();
	below.clear();
	above.clear();
	crossings.clear();
	runs.clear();
	lower_chain.clear();
	upper_chain.clear();

	LocalVector<CapEdge> flat_edges;
	for (int32_t t = 0; t < triangle_count; t++) {
		const int32_t *corners = triangles + t * 3;
		const int8_t side[3] = { sides[corners[0]], sides[corners[1]], sides[corners[2]] };
		const bool any_below = side[0] < 0 || side[1] < 0 || side[2] < 0;
		const bool any_above = side[0] > 0 || side[1] > 0 || side[2] > 0;
		if (any_below && any_above) {
			_add_crossing(t);
			continue;
		}
		bool is_below = any_below;
		if (!any_below && !any_above) {
			// A triangle lying in the plane belongs to the half the solid is in,
			// which is the one its outward normal points away from.
			const Vec3d &a = vertices[corners[0]];
			is_below = (vertices[corners[1]] - a).cross(vertices[corners[2]] - a).dot(normal) >= 0.0;
		}
		if (!is_below) {
			above.add(corners[0], corners[1], corners[2], rows[t]);
			continue;
		}
		below.add(corners[0], corners[1], corners[2], rows[t]);
		for (int k = 0; k < 3; k++) {
			if (side[k] == 0 && side[(k + 1) % 3] == 0) {
				flat_edges.push_back({ corners[k], corners[(k + 1) % 3] });
			}
		}
	}
	below.kept = below.rows.size();
	above.kept = above.rows.size();

	// An edge the plane crosses is the way up of one of its triangles and the
	// way down of the other.
	edge_map.reset(crossings.size());
	for (uint32_t i = 0; i < crossings.size(); i++) {
		const Crossing &crossing = crossings[i];
		if (crossing.down[1] != -1 && !edge_map.insert(crossing.down[0], crossing.down[1], i)) {
			return false;
		}
	}
	for (Crossing &crossing : crossings) {
		if (crossing.up[1] == -1) {
			continue;
		}
		const int32_t *next = edge_map.find(crossing.up[1], crossing.up[0]);
		if (!next) {
			return false;
		}
		crossing.next = *next;
		crossings[*next].has_previous = true;
	}
	for (uint32_t i = 0; i < crossings.size(); i++) {
		if (!crossings[i].has_previous) {
			_trace(i);
		}
	}
	for (uint32_t i = 0; i < crossings.size(); i++) {
		if (!crossings[i].visited) {
			_trace(i);
		}
	}

	if (p_weld) {
		_weld_runs();
	}
	for (const Run &run : runs) {
		_divide_run(run);
	}
	return _collect_cap_edges(flat_edges) && _close_cap() && _is_closed(below) && _is_closed(above);
}
