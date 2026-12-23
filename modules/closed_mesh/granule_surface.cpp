/**************************************************************************/
/*  granule_surface.cpp                                                   */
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

#include "granule_surface.h"

using namespace ClosedMeshInternal;

// Grids hold no more cubes than this. Larger cubes only make them slower.
static constexpr double MAX_CELLS = 4e6;

static double _fit_cell(const Vec3d &p_size, double p_cell, int32_t r_dims[3]) {
	double cell = p_cell;
	while ((p_size.x / cell + 1.0) * (p_size.y / cell + 1.0) * (p_size.z / cell + 1.0) > MAX_CELLS) {
		cell *= 1.5;
	}
	r_dims[0] = int32_t(p_size.x / cell) + 1;
	r_dims[1] = int32_t(p_size.y / cell) + 1;
	r_dims[2] = int32_t(p_size.z / cell) + 1;
	return cell;
}

void PointGrid::build(const Vec3d *p_points, int32_t p_count, double p_cell) {
	points = p_points;
	count = p_count;
	Vec3d low = { 0.0, 0.0, 0.0 };
	Vec3d high = low;
	for (int32_t i = 0; i < count; i++) {
		const Vec3d &p = points[i];
		low = i == 0 ? p : Vec3d{ MIN(low.x, p.x), MIN(low.y, p.y), MIN(low.z, p.z) };
		high = i == 0 ? p : Vec3d{ MAX(high.x, p.x), MAX(high.y, p.y), MAX(high.z, p.z) };
	}
	origin = low;
	inverse_cell = 1.0 / _fit_cell(high - low, p_cell, dims);

	const auto find_cell = [&](const Vec3d &p_point) {
		const Vec3d local = p_point - origin;
		const int32_t x = MIN(_coordinate(local.x, 0), dims[0] - 1);
		const int32_t y = MIN(_coordinate(local.y, 1), dims[1] - 1);
		const int32_t z = MIN(_coordinate(local.z, 2), dims[2] - 1);
		return (x * dims[1] + y) * dims[2] + z;
	};
	starts.clear();
	starts.resize_initialized(dims[0] * dims[1] * dims[2] + 1);
	for (int32_t i = 0; i < count; i++) {
		starts[find_cell(points[i])]++;
	}
	int32_t sum = 0;
	for (int32_t &start : starts) {
		sum += start;
		start = sum;
	}
	ids.resize(count);
	for (int32_t i = count - 1; i >= 0; i--) {
		ids[--starts[find_cell(points[i])]] = i;
	}
}

int32_t PointGrid::find_nearest(const Vec3d &p_place, double p_first_distance) const {
	if (count == 0) {
		return -1;
	}
	int32_t nearest = -1;
	double best = Math::INF;
	const auto compare = [&](int32_t p_id, double p_squared) {
		if (p_squared < best || (p_squared == best && p_id < nearest)) {
			best = p_squared;
			nearest = p_id;
		}
	};
	double distance = p_first_distance;
	for (int i = 0; i < 4 && nearest == -1; i++) {
		for_each_near(p_place, distance, compare);
		distance *= 2.0;
	}
	if (nearest == -1) {
		for (int32_t i = 0; i < count; i++) {
			compare(i, (points[i] - p_place).length_squared());
		}
	}
	return nearest;
}

void SurfaceGrid::set_surfaces(const LocalVector<Surface> &p_surfaces, double p_reach, double p_edge_step) {
	triangles.clear();
	edge_points.clear();
	covered = false;
	reach = p_reach;
	for (uint32_t s = 0; s < p_surfaces.size(); s++) {
		const Surface &surface = p_surfaces[s];
		LocalVector<bool> taken;
		taken.resize_initialized(surface.vertex_count);
		const uint32_t first = triangles.size();
		LocalVector<Vec3d> vertex_normals;
		vertex_normals.resize_initialized(surface.vertex_count);
		EdgeMap edges;
		edges.reset(surface.triangle_count * 3);
		for (int32_t t = 0; t < surface.triangle_count; t++) {
			const int32_t *corners = surface.triangles + t * 3;
			Triangle triangle;
			triangle.a = surface.vertices[corners[0]];
			triangle.b = surface.vertices[corners[1]];
			triangle.c = surface.vertices[corners[2]];
			triangle.normal = (triangle.b - triangle.a).cross(triangle.c - triangle.a).normalized();
			triangle.surface = s;
			triangles.push_back(triangle);
			// Weighted by the angle, the sum tells for every point nearest to the
			// vertex whether it is inside.
			const Vec3d points[3] = { triangle.a, triangle.b, triangle.c };
			for (int k = 0; k < 3; k++) {
				const Vec3d u = points[(k + 1) % 3] - points[k];
				const Vec3d v = points[(k + 2) % 3] - points[k];
				const double angle = Math::atan2(u.cross(v).length(), u.dot(v));
				vertex_normals[corners[k]] = vertex_normals[corners[k]] + triangle.normal * angle;
				edges.insert(corners[k], corners[(k + 1) % 3], t);
			}
		}
		for (int32_t t = 0; t < surface.triangle_count; t++) {
			const int32_t *corners = surface.triangles + t * 3;
			Triangle &triangle = triangles[first + t];
			for (int k = 0; k < 3; k++) {
				triangle.corner_normals[k] = vertex_normals[corners[k]];
				const int32_t *other = edges.find(corners[(k + 1) % 3], corners[k]);
				const Vec3d other_normal = other ? triangles[first + *other].normal : triangle.normal;
				triangle.edge_normals[k] = triangle.normal + other_normal;

				// Each edge once, and only if it bends outwards by 25 degrees or more.
				const Vec3d points[3] = { triangle.a, triangle.b, triangle.c };
				const Vec3d along = points[(k + 1) % 3] - points[k];
				if (p_edge_step <= 0.0 || corners[k] > corners[(k + 1) % 3] || triangle.normal.dot(other_normal) > 0.9 || triangle.normal.cross(other_normal).dot(along) <= 0.0) {
					continue;
				}
				const int32_t pieces = int32_t(CLAMP(Math::ceil(along.length() / p_edge_step), 1.0, 10000.0));
				// Both ends too, once for all the edges that meet there.
				for (int32_t i = 0; i <= pieces; i++) {
					if (i == 0 || i == pieces) {
						bool &is_taken = taken[corners[i == 0 ? k : (k + 1) % 3]];
						if (is_taken) {
							continue;
						}
						is_taken = true;
					}
					edge_points.push_back({ points[k] + along * (double(i) / pieces), triangle.edge_normals[k].normalized(), int32_t(s) });
				}
			}
		}
	}
}

bool SurfaceGrid::is_covering(const Vec3d &p_low, const Vec3d &p_high) const {
	return covered && p_low.x >= box_low.x && p_low.y >= box_low.y && p_low.z >= box_low.z && p_high.x <= box_high.x && p_high.y <= box_high.y && p_high.z <= box_high.z;
}

void SurfaceGrid::cover(const Vec3d &p_low, const Vec3d &p_high) {
	covered = true;
	box_low = p_low;
	box_high = p_high;
	cell = _fit_cell(p_high - p_low, reach, dims);
	starts.clear();
	starts.resize_initialized(dims[0] * dims[1] * dims[2] + 1);

	// Each cube lists every triangle that is within reach of any point in it, so
	// that a point asks only the cube it is in.
	const double half_diagonal = cell * 0.5 * Math::sqrt(3.0);
	const auto for_each_cell = [&](const Triangle &p_triangle, auto &&p_function) {
		if (p_triangle.normal.length_squared() == 0.0) {
			return;
		}
		const Vec3d &a = p_triangle.a;
		const Vec3d &b = p_triangle.b;
		const Vec3d &c = p_triangle.c;
		const Vec3d low = Vec3d{ MIN(a.x, MIN(b.x, c.x)) - reach, MIN(a.y, MIN(b.y, c.y)) - reach, MIN(a.z, MIN(b.z, c.z)) - reach } - box_low;
		const Vec3d high = Vec3d{ MAX(a.x, MAX(b.x, c.x)) + reach, MAX(a.y, MAX(b.y, c.y)) + reach, MAX(a.z, MAX(b.z, c.z)) + reach } - box_low;
		const int32_t from[3] = { int32_t(MAX(low.x / cell, 0.0)), int32_t(MAX(low.y / cell, 0.0)), int32_t(MAX(low.z / cell, 0.0)) };
		const int32_t to[3] = { int32_t(CLAMP(Math::floor(high.x / cell), -1.0, dims[0] - 1.0)), int32_t(CLAMP(Math::floor(high.y / cell), -1.0, dims[1] - 1.0)), int32_t(CLAMP(Math::floor(high.z / cell), -1.0, dims[2] - 1.0)) };
		for (int32_t x = from[0]; x <= to[0]; x++) {
			for (int32_t y = from[1]; y <= to[1]; y++) {
				for (int32_t z = from[2]; z <= to[2]; z++) {
					const Vec3d center = box_low + Vec3d{ x + 0.5, y + 0.5, z + 0.5 } * cell;
					if (Math::abs(p_triangle.normal.dot(center - a)) <= reach + half_diagonal) {
						p_function((x * dims[1] + y) * dims[2] + z);
					}
				}
			}
		}
	};
	for (const Triangle &triangle : triangles) {
		for_each_cell(triangle, [&](int32_t p_cell) { starts[p_cell]++; });
	}
	int32_t sum = 0;
	for (int32_t &start : starts) {
		sum += start;
		start = sum;
	}
	ids.resize(sum);
	for (int32_t t = int32_t(triangles.size()) - 1; t >= 0; t--) {
		for_each_cell(triangles[t], [&](int32_t p_cell) { ids[--starts[p_cell]] = t; });
	}
}

// The nearest point of a triangle, after Ericson's Real-Time Collision
// Detection. The region is 0 for the inside, 1 to 3 for a corner and 4 to 6 for
// the edge that begins at it.
Vec3d SurfaceGrid::_find_nearest(const Triangle &p_triangle, const Vec3d &p_point, int &r_region) {
	const Vec3d ab = p_triangle.b - p_triangle.a;
	const Vec3d ac = p_triangle.c - p_triangle.a;
	const Vec3d ap = p_point - p_triangle.a;
	const double d1 = ab.dot(ap);
	const double d2 = ac.dot(ap);
	if (d1 <= 0.0 && d2 <= 0.0) {
		r_region = 1;
		return p_triangle.a;
	}
	const Vec3d bp = p_point - p_triangle.b;
	const double d3 = ab.dot(bp);
	const double d4 = ac.dot(bp);
	if (d3 >= 0.0 && d4 <= d3) {
		r_region = 2;
		return p_triangle.b;
	}
	const double vc = d1 * d4 - d3 * d2;
	if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
		r_region = 4;
		return p_triangle.a + ab * (d1 / (d1 - d3));
	}
	const Vec3d cp = p_point - p_triangle.c;
	const double d5 = ab.dot(cp);
	const double d6 = ac.dot(cp);
	if (d6 >= 0.0 && d5 <= d6) {
		r_region = 3;
		return p_triangle.c;
	}
	const double vb = d5 * d2 - d1 * d6;
	if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
		r_region = 6;
		return p_triangle.a + ac * (d2 / (d2 - d6));
	}
	const double va = d3 * d6 - d5 * d4;
	if (va <= 0.0 && d4 - d3 >= 0.0 && d5 - d6 >= 0.0) {
		r_region = 5;
		return p_triangle.b + (p_triangle.c - p_triangle.b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
	}
	r_region = 0;
	const double scale = 1.0 / (va + vb + vc);
	return p_triangle.a + ab * (vb * scale) + ac * (vc * scale);
}

SurfaceGrid::Contact SurfaceGrid::_get_contact(const Hit &p_hit, const Vec3d &p_point) {
	Contact contact;
	contact.surface = p_hit.triangle->surface;
	contact.is_edge = false;
	const Vec3d away = p_point - p_hit.nearest;
	if (p_hit.region == 0) {
		contact.normal = p_hit.triangle->normal;
		contact.distance = away.dot(contact.normal);
		return contact;
	}
	const Vec3d outward = (p_hit.region <= 3 ? p_hit.triangle->corner_normals[p_hit.region - 1] : p_hit.triangle->edge_normals[p_hit.region - 4]).normalized();
	const double length = away.length();
	const double side = away.dot(outward) < 0.0 ? -1.0 : 1.0;
	// Too near, the way to the point says nothing.
	contact.normal = length > 1e-7 ? away * (side / length) : outward;
	contact.distance = side * length;
	return contact;
}

// Of the triangles that meet where a point outside is nearest, finds the one that
// faces it most and the one that turns away from that most.
bool SurfaceGrid::_find_edge(const Hit &p_hit, const Vec3d &p_point, int32_t p_from, int32_t p_to, Contact &r_contact) const {
	const Vec3d away = p_point - p_hit.nearest;
	const Triangle *sides[2] = {};
	for (int side = 0; side < 2; side++) {
		double best = side == 0 ? -Math::INF : 0.9;
		for (int32_t i = p_from; i < p_to; i++) {
			const Triangle &triangle = triangles[ids[i]];
			int region;
			if (Math::abs(triangle.normal.dot(p_hit.nearest - triangle.a)) > 1e-7 || (_find_nearest(triangle, p_hit.nearest, region) - p_hit.nearest).length_squared() > 1e-14) {
				continue;
			}
			const double value = triangle.normal.dot(side == 0 ? away : sides[0]->normal);
			if (side == 0 ? value > best : value < best) {
				best = value;
				sides[side] = &triangle;
			}
		}
		if (!sides[side]) {
			return false;
		}
	}
	r_contact.is_edge = true;
	r_contact.normal = sides[0]->normal;
	r_contact.distance = away.dot(r_contact.normal);
	r_contact.edge_normal = sides[1]->normal;
	r_contact.edge_distance = away.dot(r_contact.edge_normal);
	return true;
}

int32_t SurfaceGrid::_find_cell(const Vec3d &p_point) const {
	const Vec3d local = p_point - box_low;
	if (!covered || !(local.x >= 0.0 && local.y >= 0.0 && local.z >= 0.0)) {
		return -1;
	}
	const double x = Math::floor(local.x / cell);
	const double y = Math::floor(local.y / cell);
	const double z = Math::floor(local.z / cell);
	if (x >= dims[0] || y >= dims[1] || z >= dims[2]) {
		return -1;
	}
	return (int32_t(x) * dims[1] + int32_t(y)) * dims[2] + int32_t(z);
}

bool SurfaceGrid::is_near(const Vec3d &p_point) const {
	const int32_t row = _find_cell(p_point);
	return row != -1 && starts[row + 1] > starts[row];
}

int SurfaceGrid::find_contacts(const Vec3d &p_point, Contact r_contacts[MAX_CONTACTS]) const {
	const int32_t row = _find_cell(p_point);
	if (row == -1) {
		return 0;
	}

	int count = 0;
	// The triangles of one surface are next to each other.
	int32_t i = starts[row];
	const int32_t end = starts[row + 1];
	while (i < end && count < MAX_CONTACTS) {
		const int32_t surface = triangles[ids[i]].surface;
		const int32_t first = i;
		Hit best = { nullptr, {}, reach * reach, 0 };
		for (; i < end && triangles[ids[i]].surface == surface; i++) {
			const Triangle &triangle = triangles[ids[i]];
			const double height = triangle.normal.dot(p_point - triangle.a);
			if (height * height > best.squared) {
				continue;
			}
			int region;
			const Vec3d nearest = _find_nearest(triangle, p_point, region);
			const double squared = (p_point - nearest).length_squared();
			// Inside a triangle its own normal is right, so prefer that.
			if (squared < best.squared || (squared == best.squared && best.triangle && region == 0 && best.region != 0)) {
				best = { &triangle, nearest, squared, region };
			}
		}
		if (!best.triangle) {
			continue;
		}
		const int own_first = count;
		Contact &nearest_contact = r_contacts[count++];
		nearest_contact = _get_contact(best, p_point);
		if (best.region != 0 && nearest_contact.distance > 0.0) {
			_find_edge(best, p_point, first, i, nearest_contact);
		}
		const Contact &main = r_contacts[own_first];

		// At an inner corner another side rises in front of the plane found.
		const double rise = reach * 0.05;
		while (count < MAX_CONTACTS) {
			Hit next = { nullptr, {}, reach * reach, 0 };
			for (int32_t k = first; k < i; k++) {
				const Triangle &triangle = triangles[ids[k]];
				const double height = triangle.normal.dot(p_point - triangle.a);
				if (height * height > next.squared || height < -0.25 * reach) {
					continue;
				}
				if (MAX(MAX(main.normal.dot(triangle.a - best.nearest), main.normal.dot(triangle.b - best.nearest)), main.normal.dot(triangle.c - best.nearest)) < rise) {
					continue;
				}
				bool is_new = true;
				for (int c = own_first; c < count; c++) {
					is_new = is_new && r_contacts[c].normal.dot(triangle.normal) < 0.9;
				}
				if (!is_new) {
					continue;
				}
				int region;
				const Vec3d nearest = _find_nearest(triangle, p_point, region);
				const Vec3d away = p_point - nearest;
				// Beyond the end of the corner there is nothing to touch.
				if (region != 0 && Math::abs(away.dot(main.normal.cross(triangle.normal).normalized())) > rise) {
					continue;
				}
				const double squared = away.length_squared();
				if (squared < next.squared) {
					next = { &triangle, nearest, squared, region };
				}
			}
			if (!next.triangle) {
				break;
			}
			// The side itself is what holds the point, not the way to its edge.
			Contact contact;
			contact.surface = surface;
			contact.is_edge = false;
			contact.normal = next.triangle->normal;
			contact.distance = contact.normal.dot(p_point - next.triangle->a);
			r_contacts[count++] = contact;
		}
	}
	return count;
}
