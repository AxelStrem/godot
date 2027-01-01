/**************************************************************************/
/*  granule_solver.cpp                                                    */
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

#include "granule_solver.h"

#include "core/templates/pair.h"

using namespace ClosedMeshInternal;

// The step in time as a multiple of what follows from the stiffness and the
// spacing. A tenth more, and granules begin to shake where a body is pressed or
// folded. It is fixed, as the shape a body settles to must not depend on how much
// time there was for it.
static constexpr double STEP_FACTOR = 0.5;
// The steps are stable as long as their square times the stiffest mode of a body,
// by its mass, is below four, less some for what slows it. Thick bodies are at 1.5
// and slabs of two layers at 2.7 with the step above, but sticks of two by two
// granules at 5. The step is made shorter for bodies that are over this.
static constexpr double MAX_STEP_STIFFNESS = 2.75;
static constexpr int STIFFNESS_ROUNDS = 12;
// How hard it is to change the volume, as a multiple of the shear modulus.
// A third more is still stable, twice as much is not.
static constexpr float BULK_FACTOR = 12.0f;
// The part of that which each granule answers for alone. The rest is shared with
// its neighbors, and without this part granules would bunch up in pairs.
static constexpr float OWN_BULK = 0.05f;
// A change of its volume beyond this a granule answers for alone and in full, so
// that none collapses where the body folds and the others around make up for it.
static constexpr float SHARED_GAIN = 0.2f;
// How much less stiff the volume is where material is pressed flat, and the time
// in seconds in which that wears off.
static constexpr float SOFTENING = 1.4f;
static constexpr double SOFTENING_TIME = 0.05;
// Young's modulus as a multiple of the shear modulus.
static constexpr float YOUNG_FACTOR = 2.8f;
// Resists the bonds' motion, for bodies to come to rest instead of ringing.
static constexpr float BOND_DAMPING = 0.12f;
static constexpr float AIR_DAMPING = 30.0f;
static constexpr float CONTACT_DAMPING = 0.2f;
// Of a contact, as a multiple of the largest Young's modulus times the spacing.
// Twice this would need shorter steps.
static constexpr float CONTACT_STIFFNESS = 2.0f;
// The least Young's modulus of a granule, as a multiple of the pressure that the
// weight of the body makes at its foot. Softer material sinks into what it rests
// on until its contacts are lost, and does not keep its volume. What flows needs
// more, and hardly shows it, as the yield stress decides how far it spreads.
static constexpr float MIN_STIFFNESS = 2.0f;
static constexpr float MIN_FLOWING_STIFFNESS = 4.0f;
// All as parts of the spacing: how far from a surface a point is told of it, how
// far from it a point can sink in and still find the way back, and how far a
// point may go before the search is done again.
static constexpr double CONTACT_REACH = 0.5;
static constexpr double SEARCH_REACH = 0.8;
static constexpr float SEARCH_TRAVEL = 0.25f;
static constexpr uint32_t MAX_SEARCH_INTERVAL = 64;
// Where only some granules are fast, a point that has moved less than this keeps
// what it was found to touch. Together with the travel it is less than the reach.
static constexpr double KEEP_TRAVEL = 0.2;
// Points of the surface nearer to each other than this many spacings touch things
// as one.
static constexpr double PROBE_DISTANCE = 0.7;
// The time in seconds in which a contact that is pressed on builds up the force
// that lets it sink in no more. It has to be longer than one part in AIR_DAMPING,
// or contacts shake themselves loose.
static constexpr double CONTACT_TIME = 0.06;
// No granule's middle gets nearer to a plate than this part of a cell, or than
// this part of the gap between the plates where that is less.
static constexpr float PLATE_MARGIN = 0.2f;
static constexpr float PLATE_GAP_MARGIN = 0.1f;
// How far in front of a profile a point is told how far it is, in spacings.
static constexpr float PROFILE_REACH = 0.05f;
// Within how many spacings of a place it is looked up beforehand whether a profile
// is flat. A little more than granules and points are asked for.
static constexpr double PROFILE_RANGE = 0.25;
// Of a cell's side, how much a point on the edge of something else stands for.
static constexpr float EDGE_SHARE = 0.8f;
// The time in seconds in which a pressure builds up that keeps the volume under a
// lasting load, and in which it evens out between neighbors. It is done once in
// a few steps. The first time has to be longer than one part in AIR_DAMPING, or
// waves of pressure grow instead of dying down, and the second one not much
// shorter than 24 times those steps.
static constexpr double PRESSURE_TIME = 0.05;
static constexpr double PRESSURE_SPREAD_TIME = 0.1;
static constexpr uint32_t PRESSURE_INTERVAL = 4;
// How often the volume within the surface is measured for it.
static constexpr double MEASURE_TIME = 0.04;
// A granule that goes further than this part of the spacing in one step has been
// thrown out by steps that are not stable.
static constexpr float MAX_STEP_TRAVEL = 0.9f;
// A body is at rest once it has been slow for this many steps.
static constexpr uint32_t CALM_STEPS = 100;
static constexpr double MIN_SETTLE_TIME = 0.05;
// Material that has grown is let out over this time, in seconds, not at once.
static constexpr double GROWING_TIME = 0.15;
// Within this many spacings a granule moves a point of the surface.
static constexpr double SKIN_REACH = 2.2;
// Granules deformed so that the inverse is larger than this, where it is 1.7 for
// one that is not deformed, move the surface tied to them by their rotation only.
static constexpr double MAX_INVERSE = 6.0;
static constexpr double MAX_LATTICE_CELLS = 1 << 24;
static constexpr int32_t MAX_GRANULES = 1 << 21;
// Of 64 points in a cell, how many have to be inside for it to be filled where the
// body is thin: about a tenth.
static constexpr int MIN_POINTS_INSIDE = 7;

const int32_t ClosedMeshInternal::BOND_DIRECTIONS[BOND_COUNT][3] = {
	{ 1, 0, 0 },
	{ -1, 0, 0 },
	{ 0, 1, 0 },
	{ 0, -1, 0 },
	{ 0, 0, 1 },
	{ 0, 0, -1 },
	{ 1, 1, 0 },
	{ -1, -1, 0 },
	{ 1, -1, 0 },
	{ -1, 1, 0 },
	{ 1, 0, 1 },
	{ -1, 0, -1 },
	{ 1, 0, -1 },
	{ -1, 0, 1 },
	{ 0, 1, 1 },
	{ 0, -1, -1 },
	{ 0, 1, -1 },
	{ 0, -1, 1 },
};

// How much longer everything is in material whose volume has grown.
static double _get_scale(double p_growth) {
	return p_growth == 1.0 ? 1.0 : Math::pow(p_growth, 1.0 / 3.0);
}

static const Matrix3f IDENTITY = { { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f } };

float ClosedMeshInternal::interpolate_table(const float *p_places, const float *p_values, int32_t p_count, float p_place) {
	if (p_place <= p_places[0]) {
		return p_values[0];
	}
	for (int32_t i = 1; i < p_count; i++) {
		if (p_place < p_places[i]) {
			const float ratio = (p_place - p_places[i - 1]) / (p_places[i] - p_places[i - 1]);
			return p_values[i - 1] + (p_values[i] - p_values[i - 1]) * ratio;
		}
	}
	return p_values[p_count - 1];
}

// GranuleState

void GranuleState::reset_values() {
	const int32_t count = cells.size();
	rotations.resize_uninitialized(count);
	rotations.fill(IDENTITY);
	flows.resize_uninitialized(count);
	flows.fill(IDENTITY);
	temperatures.resize_uninitialized(count);
	temperatures.fill(20.0f);
	doneness.resize_uninitialized(count);
	doneness.fill(0.0f);
	growth.resize_uninitialized(count);
	growth.fill(1.0f);
	settled_growth = growth;
	pressures.resize_uninitialized(count);
	pressures.fill(0.0f);
}

bool GranuleState::fill(const Vec3d *p_vertices, int32_t p_vertex_count, const int32_t *p_triangles, int32_t p_triangle_count, double p_spacing) {
	Vec3d low = p_vertices[0];
	Vec3d high = low;
	for (int32_t i = 1; i < p_vertex_count; i++) {
		const Vec3d &v = p_vertices[i];
		low = { MIN(low.x, v.x), MIN(low.y, v.y), MIN(low.z, v.z) };
		high = { MAX(high.x, v.x), MAX(high.y, v.y), MAX(high.z, v.z) };
	}
	const Vec3d size = high - low;
	const double numbers[3] = { MAX(Math::round(size.x / p_spacing), 1.0), MAX(Math::round(size.y / p_spacing), 1.0), MAX(Math::round(size.z / p_spacing), 1.0) };
	if (!(numbers[0] * numbers[1] * numbers[2] <= MAX_LATTICE_CELLS)) {
		return false;
	}
	for (int i = 0; i < 3; i++) {
		dims[i] = int32_t(numbers[i]);
	}
	cell_size = { size.x / dims[0], size.y / dims[1], size.z / dims[2] };
	lattice_origin = low;

	// Upright lines through the cells, one through the center of each or more, and
	// where they leave the mesh or enter it. Edges are decided in one direction,
	// and as if the line were a little to the side of a vertex, so that no line
	// slips through between two triangles.
	struct Crossing {
		int32_t next;
		int32_t change;
		int32_t triangle;
		double height;
	};
	struct Lines {
		LocalVector<Crossing> crossings;
		LocalVector<int32_t> columns;

		bool is_inside(int32_t p_column, double p_height) const {
			int32_t winding = 0;
			for (int32_t i = columns[p_column]; i != -1; i = crossings[i].next) {
				winding += crossings[i].height > p_height ? crossings[i].change : 0;
			}
			return winding > 0;
		}
	};
	const auto is_left = [&](int32_t p_from, int32_t p_to, double p_x, double p_z) {
		const bool turned = p_from > p_to;
		const Vec3d &a = p_vertices[turned ? p_to : p_from];
		const Vec3d &b = p_vertices[turned ? p_from : p_to];
		const double dx = b.x - a.x;
		const double dz = b.z - a.z;
		const double side = dx * (p_z - a.z) - dz * (p_x - a.x);
		return (side != 0.0 ? side > 0.0 : (dz != 0.0 ? dz < 0.0 : dx > 0.0)) != turned;
	};
	// So many to a side of a cell.
	const auto find_crossings = [&](int32_t p_per_side, Lines &r_lines) {
		const int32_t count_x = dims[0] * p_per_side;
		const int32_t count_z = dims[2] * p_per_side;
		const double side_x = cell_size.x / p_per_side;
		const double side_z = cell_size.z / p_per_side;
		r_lines.columns.resize(count_x * count_z);
		for (int32_t &column : r_lines.columns) {
			column = -1;
		}
		for (int32_t t = 0; t < p_triangle_count; t++) {
			const int32_t *corners = p_triangles + t * 3;
			const Vec3d &a = p_vertices[corners[0]];
			const Vec3d &b = p_vertices[corners[1]];
			const Vec3d &c = p_vertices[corners[2]];
			const int32_t from_x = MAX(int32_t((MIN(a.x, MIN(b.x, c.x)) - low.x) / side_x - 0.5), 0);
			const int32_t to_x = MIN(int32_t((MAX(a.x, MAX(b.x, c.x)) - low.x) / side_x + 0.5), count_x - 1);
			const int32_t from_z = MAX(int32_t((MIN(a.z, MIN(b.z, c.z)) - low.z) / side_z - 0.5), 0);
			const int32_t to_z = MIN(int32_t((MAX(a.z, MAX(b.z, c.z)) - low.z) / side_z + 0.5), count_z - 1);
			const Vec3d normal = (b - a).cross(c - a);
			for (int32_t x = from_x; x <= to_x; x++) {
				for (int32_t z = from_z; z <= to_z; z++) {
					const double px = low.x + (x + 0.5) * side_x;
					const double pz = low.z + (z + 0.5) * side_z;
					const bool side = is_left(corners[0], corners[1], px, pz);
					if (is_left(corners[1], corners[2], px, pz) != side || is_left(corners[2], corners[0], px, pz) != side) {
						continue;
					}
					double height = a.y;
					if (normal.y != 0.0) {
						height -= (normal.x * (px - a.x) + normal.z * (pz - a.z)) / normal.y;
						height = CLAMP(height, MIN(a.y, MIN(b.y, c.y)), MAX(a.y, MAX(b.y, c.y)));
					}
					// Seen from above, a triangle facing up runs clockwise in x and z.
					int32_t &column = r_lines.columns[x * count_z + z];
					r_lines.crossings.push_back({ column, side ? -1 : 1, t, height });
					column = r_lines.crossings.size() - 1;
				}
			}
		}
	};
	Lines centers;
	find_crossings(1, centers);
	LocalVector<bool> filled;
	filled.resize_initialized(dims[0] * dims[1] * dims[2]);
	for (int32_t column = 0; column < int32_t(centers.columns.size()); column++) {
		for (int32_t y = 0; y < dims[1]; y++) {
			filled[get_cell_number(column / dims[2], y, column % dims[2])] = centers.is_inside(column, low.y + (y + 0.5) * cell_size.y);
		}
	}
	const auto is_cell = [&](int32_t p_x, int32_t p_y, int32_t p_z) {
		return p_x >= 0 && p_y >= 0 && p_z >= 0 && p_x < dims[0] && p_y < dims[1] && p_z < dims[2];
	};
	const auto is_filled = [&](int32_t p_x, int32_t p_y, int32_t p_z) {
		return is_cell(p_x, p_y, p_z) && filled[get_cell_number(p_x, p_y, p_z)];
	};

	// A limb about as thin as a cell that runs at a slant has few centers in it,
	// and these make rows that hang together by an edge or not at all, which
	// scatter as the body settles. There, cells that are partly inside are taken as
	// well. A place is thick where a block of two cells each way is filled, or one
	// cell along an axis that has only one.
	LocalVector<bool> thick;
	thick.resize_initialized(filled.size());
	const int32_t block[3] = { MIN(dims[0], 2), MIN(dims[1], 2), MIN(dims[2], 2) };
	for (int32_t z = 0; z <= dims[2] - block[2]; z++) {
		for (int32_t y = 0; y <= dims[1] - block[1]; y++) {
			for (int32_t x = 0; x <= dims[0] - block[0]; x++) {
				bool is_full = true;
				for (int i = 0; i < 8 && is_full; i++) {
					is_full = filled[get_cell_number(x + (i & 1) % block[0], y + (i >> 1 & 1) % block[1], z + (i >> 2) % block[2])];
				}
				for (int i = 0; i < 8 && is_full; i++) {
					thick[get_cell_number(x + (i & 1) % block[0], y + (i >> 1 & 1) % block[1], z + (i >> 2) % block[2])] = true;
				}
			}
		}
	}
	// Which of 4 by 4 by 4 points in a cell are inside: y goes up by one bit, z by
	// 4 and x by 16.
	Lines fine_lines;
	find_crossings(4, fine_lines);
	const auto get_points_inside = [&](int32_t p_x, int32_t p_y, int32_t p_z) {
		uint64_t points = 0;
		for (int i = 0; i < 16; i++) {
			const int32_t column = (p_x * 4 + i / 4) * dims[2] * 4 + p_z * 4 + i % 4;
			for (int k = 0; k < 4 && fine_lines.columns[column] != -1; k++) {
				if (fine_lines.is_inside(column, low.y + (p_y + (k + 0.5) * 0.25) * cell_size.y)) {
					points |= uint64_t(1) << (i * 4 + k);
				}
			}
		}
		return points;
	};
	// Whether the material goes on through the side between two cells, the second
	// of which is further along the axis.
	const auto is_open_between = [](uint64_t p_points, uint64_t p_next_points, int p_axis) {
		switch (p_axis) {
			case 0:
				return (p_points >> 48 & p_next_points) != 0;
			case 1:
				return (p_points >> 3 & p_next_points & 0x1111111111111111) != 0;
			default:
				return (p_points >> 12 & p_next_points & 0x000f000f000f000f) != 0;
		}
	};
	// Which of the 27 cells around one the material leads to from it without leaving
	// them, as bits: x goes up fastest and z slowest, and the cell itself is 13.
	const auto get_reached = [&](const int32_t *p_cell) {
		uint64_t points[27];
		for (int i = 0; i < 27; i++) {
			const int32_t x = p_cell[0] + i % 3 - 1;
			const int32_t y = p_cell[1] + i / 3 % 3 - 1;
			const int32_t z = p_cell[2] + i / 9 - 1;
			points[i] = is_cell(x, y, z) ? get_points_inside(x, y, z) : 0;
		}
		uint32_t reached = 1 << 13;
		int open[27] = { 13 };
		for (int from = 0, to = 1; from < to; from++) {
			const int i = open[from];
			const int places[3] = { i % 3, i / 3 % 3, i / 9 };
			const int strides[3] = { 1, 3, 9 };
			for (int d = 0; d < 6; d++) {
				const int axis = d / 2;
				const bool is_up = d % 2 == 0;
				if (places[axis] == (is_up ? 2 : 0)) {
					continue;
				}
				const int next = i + (is_up ? strides[axis] : -strides[axis]);
				if (!(reached >> next & 1) && is_open_between(points[is_up ? i : next], points[is_up ? next : i], axis)) {
					reached |= 1 << next;
					open[to++] = next;
				}
			}
		}
		return reached;
	};
	struct Candidate {
		int32_t cell[3];
	};
	// By how many points are inside.
	LocalVector<Candidate> candidates[65];
	for (int32_t z = 0; z < dims[2]; z++) {
		for (int32_t y = 0; y < dims[1]; y++) {
			for (int32_t x = 0; x < dims[0]; x++) {
				bool is_thin = !filled[get_cell_number(x, y, z)];
				for (int i = 0; i < 6 && is_thin; i++) {
					const int32_t *direction = BOND_DIRECTIONS[i];
					is_thin = !is_cell(x + direction[0], y + direction[1], z + direction[2]) || !thick[get_cell_number(x + direction[0], y + direction[1], z + direction[2])];
				}
				if (!is_thin) {
					continue;
				}
				int inside = 0;
				for (uint64_t points = get_points_inside(x, y, z); points != 0; points &= points - 1) {
					inside++;
				}
				if (inside >= MIN_POINTS_INSIDE) {
					candidates[inside].push_back({ { x, y, z } });
				}
			}
		}
	}
	// The fullest first. One that would be bonded to a filled cell which the
	// material does not lead to nearby is left out, as it would tie two limbs
	// together across the gap between them.
	for (int inside = 64; inside >= MIN_POINTS_INSIDE; inside--) {
		for (const Candidate &candidate : candidates[inside]) {
			const int32_t *cell = candidate.cell;
			const uint32_t reached = get_reached(cell);
			bool is_joined = true;
			for (int d = 0; d < BOND_COUNT && is_joined; d++) {
				const int32_t *direction = BOND_DIRECTIONS[d];
				is_joined = (reached >> (13 + direction[0] + direction[1] * 3 + direction[2] * 9) & 1) || !is_filled(cell[0] + direction[0], cell[1] + direction[1], cell[2] + direction[2]);
			}
			if (is_joined) {
				filled[get_cell_number(cell[0], cell[1], cell[2])] = true;
			}
		}
	}

	// Where the mesh is thinner still and nothing near is filled, the cells it
	// passes through are taken.
	const auto get_surface_cell = [&](int32_t p_triangle, double p_u, double p_v, int32_t *r_cell) {
		const Vec3d &a = p_vertices[p_triangles[p_triangle * 3]];
		const Vec3d ab = p_vertices[p_triangles[p_triangle * 3 + 1]] - a;
		const Vec3d ac = p_vertices[p_triangles[p_triangle * 3 + 2]] - a;
		const Vec3d place = a + ab * p_u + ac * p_v - ab.cross(ac).normalized() * (p_spacing * 0.05) - low;
		r_cell[0] = CLAMP(int32_t(place.x / cell_size.x), 0, dims[0] - 1);
		r_cell[1] = CLAMP(int32_t(place.y / cell_size.y), 0, dims[1] - 1);
		r_cell[2] = CLAMP(int32_t(place.z / cell_size.z), 0, dims[2] - 1);
	};
	sample_triangles<true>(p_vertices, p_triangles, p_triangle_count, p_spacing * 0.5, [&](int32_t p_triangle, double p_u, double p_v, double p_area) {
		int32_t cell[3];
		get_surface_cell(p_triangle, p_u, p_v, cell);
		const int32_t x = cell[0];
		const int32_t y = cell[1];
		const int32_t z = cell[2];
		if (is_filled(x, y, z)) {
			return;
		}
		for (int i = 0; i < 6; i++) {
			if (is_filled(x + BOND_DIRECTIONS[i][0], y + BOND_DIRECTIONS[i][1], z + BOND_DIRECTIONS[i][2])) {
				return;
			}
		}
		filled[get_cell_number(x, y, z)] = true;
	});

	// Both of these leave cells empty right under a limb, next to a thick place or
	// to a filled cell, and what is above them would fall through the body. So
	// granules that the material leads to from each other are tied together by the
	// cells between them. Parts of the mesh that are separate stay so: a cell only
	// ties what one part passes through that passes through the cell too.
	LocalVector<int32_t> part_of_vertex;
	part_of_vertex.resize_uninitialized(p_vertex_count);
	for (int32_t i = 0; i < p_vertex_count; i++) {
		part_of_vertex[i] = i;
	}
	const auto get_part = [&](int32_t p_vertex) {
		while (part_of_vertex[p_vertex] != p_vertex) {
			part_of_vertex[p_vertex] = part_of_vertex[part_of_vertex[p_vertex]];
			p_vertex = part_of_vertex[p_vertex];
		}
		return p_vertex;
	};
	for (int32_t i = 0; i < p_triangle_count * 3; i++) {
		part_of_vertex[get_part(p_triangles[i])] = get_part(p_triangles[i - i % 3]);
	}
	bool has_parts = false;
	for (int32_t i = 0; i < p_triangle_count && !has_parts; i++) {
		has_parts = get_part(p_triangles[i * 3]) != get_part(p_triangles[0]);
	}
	// Which parts pass through each cell, or have it inside if none does.
	struct Passing {
		int32_t next;
		int32_t part;
	};
	LocalVector<Passing> passing;
	LocalVector<int32_t> first_passing;
	const auto is_passing = [&](int32_t p_cell, int32_t p_part) {
		int32_t i = first_passing[p_cell];
		while (i != -1 && passing[i].part != p_part) {
			i = passing[i].next;
		}
		return i != -1;
	};
	const auto find_passing = [&]() {
		first_passing.resize_uninitialized(filled.size());
		for (int32_t &first : first_passing) {
			first = -1;
		}
		sample_triangles<true>(p_vertices, p_triangles, p_triangle_count, p_spacing * 0.25, [&](int32_t p_triangle, double p_u, double p_v, double p_area) {
			int32_t place[3];
			get_surface_cell(p_triangle, p_u, p_v, place);
			const int32_t cell = get_cell_number(place[0], place[1], place[2]);
			const int32_t part = get_part(p_triangles[p_triangle * 3]);
			if (!is_passing(cell, part)) {
				passing.push_back({ first_passing[cell], part });
				first_passing[cell] = passing.size() - 1;
			}
		});
		for (int32_t column = 0; column < int32_t(centers.columns.size()) && has_parts; column++) {
			for (int32_t y = 0; y < dims[1]; y++) {
				const int32_t cell = get_cell_number(column / dims[2], y, column % dims[2]);
				if (!filled[cell] || first_passing[cell] != -1) {
					continue;
				}
				const double height = low.y + (y + 0.5) * cell_size.y;
				for (int32_t i = centers.columns[column]; i != -1; i = centers.crossings[i].next) {
					const int32_t part = get_part(p_triangles[centers.crossings[i].triangle * 3]);
					int32_t winding = 0;
					for (int32_t j = centers.columns[column]; j != -1; j = centers.crossings[j].next) {
						const Crossing &crossing = centers.crossings[j];
						winding += crossing.height > height && get_part(p_triangles[crossing.triangle * 3]) == part ? crossing.change : 0;
					}
					if (winding > 0 && !is_passing(cell, part)) {
						passing.push_back({ first_passing[cell], part });
						first_passing[cell] = passing.size() - 1;
					}
				}
			}
		}
	};
	// Which of the 27 cells around a cell are bonded to it, and to each of them.
	uint32_t bonded[27] = {};
	for (int i = 0; i < 27; i++) {
		for (int d = 0; d < BOND_COUNT; d++) {
			const int32_t *direction = BOND_DIRECTIONS[d];
			const int32_t x = i % 3 + direction[0];
			const int32_t y = i / 3 % 3 + direction[1];
			const int32_t z = i / 9 + direction[2];
			if (x >= 0 && y >= 0 && z >= 0 && x < 3 && y < 3 && z < 3) {
				bonded[i] |= 1 << (x + y * 3 + z * 9);
			}
		}
	}
	const auto get_neighbor = [&](const int32_t *p_cell, int p_i) {
		return get_cell_number(p_cell[0] + p_i % 3 - 1, p_cell[1] + p_i / 3 % 3 - 1, p_cell[2] + p_i / 9 - 1);
	};
	// Whether the filled cells around one hold together those of them in p_ends.
	const auto are_tied = [&](uint32_t p_ends, uint32_t p_filled) {
		uint32_t tied = p_ends & (~p_ends + 1);
		uint32_t last = 0;
		while (tied != last && (p_ends & ~tied) != 0) {
			const uint32_t added = tied & ~last;
			last = tied;
			for (int i = 0; i < 27; i++) {
				if (added >> i & 1) {
					tied |= bonded[i] & p_filled;
				}
			}
		}
		return (p_ends & ~tied) == 0;
	};
	// Whether a cell is needed to tie those of p_ends that are of one part of the
	// mesh, and would not tie another part to it. All that is bonded to the cell is
	// in p_bonded, and p_are_tied says what holds together without it.
	const auto is_missing = [&](const int32_t *p_cell, uint32_t p_bonded, uint32_t p_ends, auto &&p_are_tied) {
		if (!has_parts) {
			return !p_are_tied(p_ends);
		}
		for (int32_t p = first_passing[get_cell_number(p_cell[0], p_cell[1], p_cell[2])]; p != -1; p = passing[p].next) {
			uint32_t own = 0;
			for (int i = 0; i < 27; i++) {
				if (p_bonded >> i & 1) {
					own |= uint32_t(is_passing(get_neighbor(p_cell, i), passing[p].part)) << i;
				}
			}
			if (p_are_tied(own & p_ends)) {
				continue;
			}
			bool is_apart = true;
			for (int i = 0; i < 27 && is_apart; i++) {
				if ((p_bonded & ~own) >> i & 1) {
					is_apart = false;
					for (int k = 0; k < 27 && !is_apart; k++) {
						is_apart = (own >> k & 1) && p_are_tied(uint32_t(1) << i | uint32_t(1) << k);
					}
				}
			}
			if (is_apart) {
				return true;
			}
		}
		return false;
	};
	// Fills all empty cells for which the function is true, given the cell and which
	// ones around it are filled. All at once, or a ridge would be left standing on
	// the first one filled under it.
	const auto fill_missing = [&](auto &&p_function) {
		LocalVector<int32_t> missing;
		const bool *filled_r = filled.ptr();
		int32_t offsets[27];
		for (int i = 0; i < 27; i++) {
			offsets[i] = get_cell_number(i % 3 - 1, i / 3 % 3 - 1, i / 9 - 1);
		}
		for (int32_t z = 0; z < dims[2]; z++) {
			for (int32_t y = 0; y < dims[1]; y++) {
				for (int32_t x = 0; x < dims[0]; x++) {
					const int32_t number = get_cell_number(x, y, z);
					if (filled_r[number]) {
						continue;
					}
					const bool is_within = is_cell(x - 1, y - 1, z - 1) && is_cell(x + 1, y + 1, z + 1);
					uint32_t around = 0;
					for (int i = 0; i < 27; i++) {
						around |= uint32_t(is_within ? filled_r[number + offsets[i]] : is_filled(x + i % 3 - 1, y + i / 3 % 3 - 1, z + i / 9 - 1)) << i;
					}
					const int32_t cell[3] = { x, y, z };
					if ((around & bonded[13]) != 0 && p_function(cell, around)) {
						missing.push_back(number);
					}
				}
			}
		}
		for (int32_t number : missing) {
			filled[number] = true;
		}
		return !missing.is_empty();
	};
	if (has_parts) {
		find_passing();
	}
	// Only what is near is looked at, as a ridge may be tied to the body at its far
	// end and nowhere else.
	const auto is_bridge = [&](const int32_t *p_cell, uint32_t p_around) {
		const auto are_ends_tied = [&](uint32_t p_ends) {
			return are_tied(p_ends, p_around);
		};
		return !are_ends_tied(p_around & bonded[13]) && is_missing(p_cell, p_around & bonded[13], p_around & bonded[13] & get_reached(p_cell), are_ends_tied);
	};
	while (fill_missing(is_bridge)) {
	}
	// Limbs so thin that they pass between the points in the cells are found by
	// their surface, if they are not tied to the rest at all.
	LocalVector<int32_t> groups;
	const auto find_groups = [&]() {
		groups.resize_uninitialized(filled.size());
		for (int32_t &group : groups) {
			group = -1;
		}
		int32_t group_count = 0;
		LocalVector<Candidate> open;
		for (int32_t z = 0; z < dims[2]; z++) {
			for (int32_t y = 0; y < dims[1]; y++) {
				for (int32_t x = 0; x < dims[0]; x++) {
					const int32_t number = get_cell_number(x, y, z);
					if (!filled[number] || groups[number] != -1) {
						continue;
					}
					groups[number] = group_count;
					open.push_back({ { x, y, z } });
					while (!open.is_empty()) {
						const Candidate from = open[open.size() - 1];
						open.resize(open.size() - 1);
						for (int d = 0; d < BOND_COUNT; d++) {
							const int32_t *direction = BOND_DIRECTIONS[d];
							const Candidate to = { { from.cell[0] + direction[0], from.cell[1] + direction[1], from.cell[2] + direction[2] } };
							if (!is_filled(to.cell[0], to.cell[1], to.cell[2])) {
								continue;
							}
							int32_t &group = groups[get_cell_number(to.cell[0], to.cell[1], to.cell[2])];
							if (group == -1) {
								group = group_count;
								open.push_back(to);
							}
						}
					}
					group_count++;
				}
			}
		}
		return group_count;
	};
	const auto is_between_groups = [&](const int32_t *p_cell, uint32_t p_around) {
		if (first_passing[get_cell_number(p_cell[0], p_cell[1], p_cell[2])] == -1) {
			return false;
		}
		return is_missing(p_cell, p_around & bonded[13], p_around & bonded[13], [&](uint32_t p_ends) {
			int32_t group = -1;
			for (int i = 0; i < 27; i++) {
				if (p_ends >> i & 1) {
					const int32_t other = groups[get_neighbor(p_cell, i)];
					if (group != -1 && other != group) {
						return false;
					}
					group = other;
				}
			}
			return true;
		});
	};
	while (find_groups() > 1) {
		if (first_passing.is_empty()) {
			find_passing();
		}
		if (!fill_missing(is_between_groups)) {
			break;
		}
	}

	cells.clear();
	for (uint32_t i = 0; i < filled.size(); i++) {
		if (filled[i]) {
			cells.push_back(i);
		}
	}
	const int32_t count = cells.size();
	if (count > MAX_GRANULES) {
		return false;
	}
	positions.resize_uninitialized(count);
	Vec3d *positions_w = positions.ptrw();
	for (int32_t i = 0; i < count; i++) {
		positions_w[i] = get_lattice_position(i);
	}
	bind_positions.clear();
	bind_inverses.clear();
	reset_values();
	return true;
}

template <typename T>
static Vector<T> _pick(const Vector<T> &p_from, const LocalVector<int32_t> &p_ids) {
	Vector<T> picked;
	if (p_from.is_empty()) {
		return picked;
	}
	picked.resize_uninitialized(p_ids.size());
	T *w = picked.ptrw();
	for (uint32_t i = 0; i < p_ids.size(); i++) {
		w[i] = p_from[p_ids[i]];
	}
	return picked;
}

GranuleState GranuleState::pick(const LocalVector<int32_t> &p_granules) const {
	GranuleState state;
	for (int i = 0; i < 3; i++) {
		state.dims[i] = dims[i];
	}
	state.cell_size = cell_size;
	state.lattice_origin = lattice_origin;
	state.volume = volume;
	state.mass = mass;
	state.cells = _pick(cells, p_granules);
	state.positions = _pick(positions, p_granules);
	state.rotations = _pick(rotations, p_granules);
	state.flows = _pick(flows, p_granules);
	state.temperatures = _pick(temperatures, p_granules);
	state.doneness = _pick(doneness, p_granules);
	state.growth = _pick(growth, p_granules);
	state.settled_growth = _pick(settled_growth, p_granules);
	state.pressures = _pick(pressures, p_granules);
	state.bind_positions = _pick(bind_positions, p_granules);
	state.bind_inverses = _pick(bind_inverses, p_granules);
	return state;
}

// GranuleLattice

void GranuleLattice::build(const GranuleState &p_state) {
	const int32_t count = p_state.get_count();
	// Only the box of the cells in use, which after cuts can be a small part.
	int32_t low[3] = { INT32_MAX, INT32_MAX, INT32_MAX };
	int32_t high[3] = {};
	for (int32_t i = 0; i < count; i++) {
		int32_t cell[3];
		p_state.get_cell(i, cell);
		for (int k = 0; k < 3; k++) {
			low[k] = MIN(low[k], cell[k]);
			high[k] = MAX(high[k], cell[k]);
		}
	}
	// With a border, so that all neighbors are within.
	const int32_t size[3] = { high[0] - low[0] + 3, high[1] - low[1] + 3, high[2] - low[2] + 3 };
	const auto get_place = [&](int32_t p_x, int32_t p_y, int32_t p_z) {
		return ((p_x - low[0] + 1) * size[2] + p_z - low[2] + 1) * size[1] + p_y - low[1] + 1;
	};
	LocalVector<int32_t> granules;
	granules.resize(size[0] * size[1] * size[2]);
	for (int32_t &granule : granules) {
		granule = count;
	}
	for (int32_t i = 0; i < count; i++) {
		int32_t cell[3];
		p_state.get_cell(i, cell);
		granules[get_place(cell[0], cell[1], cell[2])] = i;
	}

	const double spacing = p_state.get_spacing();
	stiffening = 0.02 * spacing * spacing;
	const Vec3d &h = p_state.cell_size;
	neighbors.resize(count);
	rest_sums.resize(count);
	shapes.resize(count);
	for (int32_t i = 0; i < count; i++) {
		int32_t cell[3];
		p_state.get_cell(i, cell);
		Vec3d sum = { 0.0, 0.0, 0.0 };
		Matrix3d moment = Matrix3d::identity() * stiffening;
		for (int d = 0; d < BOND_COUNT; d++) {
			const int32_t *direction = BOND_DIRECTIONS[d];
			const int32_t other = granules[get_place(cell[0] + direction[0], cell[1] + direction[1], cell[2] + direction[2])];
			neighbors[i].ids[d] = other;
			if (other != count) {
				const Vec3d bond = { direction[0] * h.x, direction[1] * h.y, direction[2] * h.z };
				sum = sum + bond;
				moment.c[0] = moment.c[0] + bond * bond.x;
				moment.c[1] = moment.c[1] + bond * bond.y;
				moment.c[2] = moment.c[2] + bond * bond.z;
			}
		}
		rest_sums[i] = sum;
		shapes[i] = moment.adjugate() * (1.0 / moment.determinant());
	}
}

void GranuleLattice::get_deformations(const GranuleState &p_state, LocalVector<Matrix3d> &r_deformations) const {
	const int32_t count = p_state.get_count();
	const Vec3d *positions = p_state.positions.ptr();
	const Vec3d &h = p_state.cell_size;
	r_deformations.resize(count);
	for (int32_t i = 0; i < count; i++) {
		const double scale = _get_scale(p_state.settled_growth[i]);
		const Matrix3d plastic = Matrix3d::from(p_state.flows[i]).adjugate();
		Matrix3d sum = Matrix3d::from(p_state.rotations[i]) * plastic * (stiffening * scale);
		for (int d = 0; d < BOND_COUNT; d++) {
			const int32_t other = neighbors[i].ids[d];
			if (other != count) {
				const Vec3d bond = positions[other] - positions[i];
				sum.c[0] = sum.c[0] + bond * (BOND_DIRECTIONS[d][0] * h.x);
				sum.c[1] = sum.c[1] + bond * (BOND_DIRECTIONS[d][1] * h.y);
				sum.c[2] = sum.c[2] + bond * (BOND_DIRECTIONS[d][2] * h.z);
			}
		}
		r_deformations[i] = sum * shapes[i];
	}
}

void GranuleLattice::fit_rotations(GranuleState &r_state) const {
	LocalVector<Matrix3d> deformations;
	Matrix3f *rotations = r_state.rotations.ptrw();
	// Each round also changes the deformation a little where bonds are missing.
	for (int round = 0; round < 4; round++) {
		get_deformations(r_state, deformations);
		for (int32_t i = 0; i < r_state.get_count(); i++) {
			const Matrix3d elastic = deformations[i] * Matrix3d::from(r_state.flows[i]);
			Matrix3d rotation = Matrix3d::from(rotations[i]);
			for (int k = 0; k < 8; k++) {
				Vec3d turn = { 0.0, 0.0, 0.0 };
				double along = 0.0;
				for (int c = 0; c < 3; c++) {
					turn = turn + rotation.c[c].cross(elastic.c[c]);
					along += rotation.c[c].dot(elastic.c[c]);
				}
				turn = turn * (0.5 / MAX(along, 0.1));
				const double factor = 2.0 / (1.0 + turn.length_squared());
				for (int c = 0; c < 3; c++) {
					const Vec3d u = turn.cross(rotation.c[c]);
					rotation.c[c] = rotation.c[c] + (u + turn.cross(u)) * factor;
				}
			}
			rotations[i] = rotation.orthonormalized().to_float();
		}
	}
}

// GranuleSkin

void GranuleSkin::bind(const GranuleState &p_state, const GranuleLattice &p_lattice, const Vec3d *p_points, uint32_t p_count) {
	const int32_t count = p_state.get_count();
	Vector<Vec3d> places = p_state.bind_positions;
	if (places.is_empty()) {
		places.resize_uninitialized(count);
		Vec3d *w = places.ptrw();
		for (int32_t i = 0; i < count; i++) {
			w[i] = p_state.get_lattice_position(i);
		}
	}
	const double reach = p_state.get_spacing() * SKIN_REACH;
	PointGrid grid;
	grid.build(places.ptr(), count, reach * 0.5);

	starts.resize(p_count + 1);
	nearest.resize(p_count);
	ids.clear();
	weights.clear();
	ids.reserve(p_count * 24);
	weights.reserve(p_count * 24);
	// Which granules are near the point, by the number of the point plus one, and
	// which of them hang together with the nearest.
	LocalVector<uint32_t> near_marks;
	LocalVector<uint32_t> joined_marks;
	near_marks.resize_initialized(count + 1);
	joined_marks.resize_initialized(count + 1);
	LocalVector<int32_t> open;
	for (uint32_t i = 0; i < p_count; i++) {
		const uint32_t first = ids.size();
		const uint32_t mark = i + 1;
		starts[i] = first;
		int32_t closest = -1;
		double best = Math::INF;
		double sum = 0.0;
		grid.for_each_near(p_points[i], reach, [&](int32_t p_id, double p_squared) {
			const double a = 1.0 - p_squared / (reach * reach);
			const double weight = a * a * a;
			ids.push_back(p_id);
			weights.push_back(weight);
			near_marks[p_id] = mark;
			sum += weight;
			if (p_squared < best) {
				best = p_squared;
				closest = p_id;
			}
		});
		if (closest == -1 || !(sum > 0.0)) {
			ids.resize(first);
			weights.resize(first);
			closest = grid.find_nearest(p_points[i], reach * 2.0);
			ids.push_back(closest);
			weights.push_back(1.0f);
			nearest[i] = closest;
			continue;
		}
		nearest[i] = closest;

		// Not the granules across a gap, which are of another limb.
		uint32_t joined = 1;
		joined_marks[closest] = mark;
		open.push_back(closest);
		while (!open.is_empty()) {
			const int32_t granule = open[open.size() - 1];
			open.resize(open.size() - 1);
			for (int32_t other : p_lattice.neighbors[granule].ids) {
				if (near_marks[other] == mark && joined_marks[other] != mark) {
					joined_marks[other] = mark;
					joined++;
					open.push_back(other);
				}
			}
		}
		if (joined != ids.size() - first) {
			uint32_t kept = first;
			sum = 0.0;
			for (uint32_t k = first; k < ids.size(); k++) {
				if (joined_marks[ids[k]] == mark) {
					ids[kept] = ids[k];
					weights[kept] = weights[k];
					sum += weights[k];
					kept++;
				}
			}
			ids.resize(kept);
			weights.resize(kept);
		}
		for (uint32_t k = first; k < weights.size(); k++) {
			weights[k] = weights[k] / sum;
		}
	}
	starts[p_count] = ids.size();
}

GranuleSkin::Motion GranuleSkin::get_motion(const Matrix3d &p_deformation, const Matrix3f &p_rotation, const Matrix3f &p_bind_inverse, const Vec3d &p_bind_position, const Vec3d &p_position) {
	const Matrix3d inverse = Matrix3d::from(p_bind_inverse);
	Motion motion;
	motion.matrix = inverse.determinant() < 0.0 ? Matrix3d::from(p_rotation) * (inverse * -1.0) : p_deformation * inverse;
	motion.offset = p_position - motion.matrix * p_bind_position;
	return motion;
}

Matrix3f GranuleSkin::get_bind_inverse(const Matrix3d &p_deformation, const Matrix3f &p_rotation) {
	const double determinant = p_deformation.determinant();
	if (determinant > 0.1) {
		const Matrix3d inverse = p_deformation.adjugate() * (1.0 / determinant);
		const double size = inverse.c[0].length_squared() + inverse.c[1].length_squared() + inverse.c[2].length_squared();
		if (size < MAX_INVERSE * MAX_INVERSE) {
			return inverse.to_float();
		}
	}
	return (Matrix3d::from(p_rotation).transposed() * -1.0).to_float();
}

void GranuleSkin::get_motions(const GranuleState &p_state, const GranuleLattice &p_lattice, LocalVector<Motion> &r_motions) {
	LocalVector<Matrix3d> deformations;
	p_lattice.get_deformations(p_state, deformations);
	r_motions.resize(deformations.size());
	const bool is_bound = !p_state.bind_positions.is_empty();
	for (uint32_t i = 0; i < deformations.size(); i++) {
		r_motions[i] = get_motion(deformations[i], p_state.rotations[i], is_bound ? p_state.bind_inverses[i] : IDENTITY, is_bound ? p_state.bind_positions[i] : p_state.get_lattice_position(i), p_state.positions[i]);
	}
}

void GranuleSkin::pose(const LocalVector<Motion> &p_motions, const Vec3d *p_points, Vec3d *r_points) const {
	for (uint32_t i = 0; i + 1 < starts.size(); i++) {
		Vec3d sum = { 0.0, 0.0, 0.0 };
		double total = 0.0;
		for (uint32_t k = starts[i]; k < starts[i + 1]; k++) {
			const Motion &motion = p_motions[ids[k]];
			const double weight = weights[k];
			sum = sum + (motion.matrix * p_points[i] + motion.offset) * weight;
			total += weight;
		}
		// Single precision weights do not add up to exactly one.
		r_points[i] = sum * (1.0 / total);
	}
}

// GranuleSettler

static void _set_lane(Float4x9 &r_lanes, int p_lane, const Matrix3f &p_matrix) {
	for (int k = 0; k < 9; k++) {
		r_lanes.m[k].v[p_lane] = p_matrix.m[k];
	}
}

static _FORCE_INLINE_ float &_at(LocalVector<Float4> &p_values, int32_t p_granule) {
	return p_values[p_granule >> 2].v[p_granule & 3];
}

static _FORCE_INLINE_ float _at(const LocalVector<Float4> &p_values, int32_t p_granule) {
	return p_values[p_granule >> 2].v[p_granule & 3];
}

static Matrix3f _get_lane(const Float4x9 &p_lanes, int p_lane) {
	Matrix3f matrix;
	for (int k = 0; k < 9; k++) {
		matrix.m[k] = p_lanes.m[k].v[p_lane];
	}
	return matrix;
}

// Whether the bonds of a granule all lie in a plane or on a line, or there are
// none. The normal is that of the plane, or else zero.
static bool _is_flat(const GranuleLattice::Neighbors &p_neighbors, int32_t p_count, const Vec3d &p_cell_size, Vec3d &r_normal) {
	r_normal = { 0.0, 0.0, 0.0 };
	Vec3d first = r_normal;
	Vec3d normal = r_normal;
	for (int d = 0; d < BOND_COUNT; d++) {
		if (p_neighbors.ids[d] == p_count) {
			continue;
		}
		// Whole numbers, so these are exact.
		const Vec3d direction = { double(BOND_DIRECTIONS[d][0]), double(BOND_DIRECTIONS[d][1]), double(BOND_DIRECTIONS[d][2]) };
		if (first.length_squared() == 0.0) {
			first = direction;
		} else if (normal.length_squared() == 0.0) {
			normal = first.cross(direction);
		} else if (normal.dot(direction) != 0.0) {
			return false;
		}
	}
	if (normal.length_squared() != 0.0) {
		r_normal = Vec3d{ normal.x / p_cell_size.x, normal.y / p_cell_size.y, normal.z / p_cell_size.z }.normalized();
	}
	return true;
}

bool GranuleSettler::_prepare(const GranuleState &p_state, double p_step_scale) {
	count = p_state.get_count();
	groups = (count + 3) / 4;
	Vec3d low = p_state.positions[0];
	Vec3d high = low;
	for (const Vec3d &v : p_state.positions) {
		low = { MIN(low.x, v.x), MIN(low.y, v.y), MIN(low.z, v.z) };
		high = { MAX(high.x, v.x), MAX(high.y, v.y), MAX(high.z, v.z) };
	}
	origin = (low + high) * 0.5;

	lattice.build(p_state);
	if (_is_cancelled()) {
		return false;
	}
	spacing = p_state.get_spacing();
	const double cells[3] = { p_state.cell_size.x, p_state.cell_size.y, p_state.cell_size.z };
	// Along an axis with a single layer there are no bonds to count.
	double bonded_spacing = 0.0;
	double squares = 0.0;
	int bonded_axes = 0;
	for (int i = 0; i < 3; i++) {
		cell[i] = cells[i];
		if (p_state.dims[i] > 1) {
			bonded_spacing = bonded_axes == 0 ? cells[i] : MIN(bonded_spacing, cells[i]);
			squares += cells[i] * cells[i];
			bonded_axes++;
		}
	}
	if (bonded_axes == 0) {
		bonded_spacing = spacing;
		squares = double(spacing) * spacing;
		bonded_axes = 1;
	}
	bond_norm = 10.0 * squares / bonded_axes;
	granule_mass = p_state.mass / count;
	granule_volume = p_state.volume / count;

	for (int k = 0; k < 3; k++) {
		for (Values *values : { &positions[k], &velocities[k], &place_sums[k], &carried[k], &contact_forces[k], &rest_sums[k] }) {
			values->resize_initialized(groups + 1);
		}
	}
	for (Values &values : stresses) {
		values.resize_initialized(groups + 1);
	}
	for (Values *values : { &bond_stiffness, &bond_sums, &bond_counts, &shares, &shear, &yields, &flow_rates, &scales, &volume_parts, &gains, &softening, &averages, &held_pressures, &next_held_pressures, &bulk_weights, &bond_normals[0], &bond_normals[1], &bond_normals[2] }) {
		values->resize_initialized(groups + 1);
	}
	for (LocalVector<Float4x9> *matrices : { &shapes, &rotations, &flows, &deformations, &moments, &rests }) {
		matrices->resize_initialized(groups);
	}
	first_scales.resize(count);
	last_scales.resize(count);
	// What is left over of the last four does no harm as long as it is finite.
	for (int32_t i = count; i < groups * 4; i++) {
		_set_lane(shapes[i / 4], i % 4, IDENTITY);
		_set_lane(moments[i / 4], i % 4, IDENTITY);
		_set_lane(rotations[i / 4], i % 4, IDENTITY);
		_set_lane(flows[i / 4], i % 4, IDENTITY);
		_at(yields, i) = 1e30f;
		_at(scales, i) = 1.0f;
	}

	const double foot_pressure = p_state.mass / p_state.volume * options.gravity * (high.y - low.y + spacing);
	double max_stiffness = 0.0;
	double shear_sum = 0.0;
	double min_scale = 1.0;
	flowing = false;
	growing = false;
	for (int32_t i = 0; i < count; i++) {
		const Vec3d place = p_state.positions[i] - origin;
		_at(positions[0], i) = place.x;
		_at(positions[1], i) = place.y;
		_at(positions[2], i) = place.z;
		// As a multiple of the sides of a cell.
		const Vec3d &sum = lattice.rest_sums[i];
		_at(rest_sums[0], i) = sum.x / cells[0];
		_at(rest_sums[1], i) = sum.y / cells[1];
		_at(rest_sums[2], i) = sum.z / cells[2];
		int bonds = 0;
		for (int32_t other : lattice.neighbors[i].ids) {
			bonds += other != count ? 1 : 0;
		}
		_at(bond_counts, i) = bonds;
		_at(shares, i) = 1.0 / (1.0 + bonds);
		Vec3d normal;
		const bool is_flat = _is_flat(lattice.neighbors[i], count, p_state.cell_size, normal);
		_at(bond_normals[0], i) = normal.x;
		_at(bond_normals[1], i) = normal.y;
		_at(bond_normals[2], i) = normal.z;
		_at(bulk_weights, i) = is_flat && normal.length_squared() == 0.0 ? 0.0f : 1.0f;
		const Matrix3d &shape = lattice.shapes[i];
		_set_lane(shapes[i / 4], i % 4, shape.to_float());
		_set_lane(moments[i / 4], i % 4, (shape.adjugate() * (1.0 / shape.determinant())).to_float());
		_set_lane(rotations[i / 4], i % 4, p_state.rotations[i]);
		_set_lane(flows[i / 4], i % 4, p_state.flows[i]);
		const float young = MAX(stiffness[i], float(foot_pressure * (yield_stress[i] < foot_pressure ? MIN_FLOWING_STIFFNESS : MIN_STIFFNESS)));
		max_stiffness = MAX(max_stiffness, double(young));
		_at(shear, i) = young / YOUNG_FACTOR;
		shear_sum += young / YOUNG_FACTOR;
		_at(yields, i) = yield_stress[i];
		// The most the shear stress of a granule can be is far below this.
		flowing = flowing || yield_stress[i] < young * 10.0f;
		first_scales[i] = _get_scale(p_state.settled_growth[i]);
		last_scales[i] = _get_scale(p_state.growth[i]);
		growing = growing || p_state.growth[i] != p_state.settled_growth[i];
		min_scale = MIN(min_scale, 1.0 / Math::sqrt(double(MAX(first_scales[i], last_scales[i]))));
	}
	mean_shear = shear_sum / count;
	// A body goes on with the pressure that carries its own weight. What a lid
	// pressed it with before is gone if the lid is, and would throw it apart.
	const float weight_pressure = foot_pressure / (BULK_FACTOR * mean_shear);
	for (int32_t i = 0; i < count; i++) {
		_at(held_pressures, i) = CLAMP(p_state.pressures[i], -weight_pressure, weight_pressure);
	}
	const double max_shear = max_stiffness / YOUNG_FACTOR;
	const double density = p_state.mass / p_state.volume;
	// Where bonds are missing, the same pressure pulls harder at those left.
	const double step_stiffness = _get_pressure_stiffness() * STEP_FACTOR * STEP_FACTOR * bonded_spacing * bonded_spacing / 6.0;
	const double thin_scale = step_stiffness > MAX_STEP_STIFFNESS ? Math::sqrt(MAX_STEP_STIFFNESS / step_stiffness) : 1.0;
	step_time = STEP_FACTOR * p_step_scale * thin_scale * bonded_spacing * min_scale / Math::sqrt(6.0 * max_shear / density);
	for (int32_t i = 0; i < count; i++) {
		_at(flow_rates, i) = MIN(1.0f, step_time / MAX(flow_time[i], 1e-9f));
	}
	for (int32_t i = 0; i < groups; i++) {
		(Mat3x4::load(rotations[i]) * Mat3x4::load(flows[i]).unit_inverse()).store(rests[i]);
	}
	_link_groups();
	contact_stiffness = CONTACT_STIFFNESS * max_stiffness * spacing;
	_set_scales(growing ? 0.0f : 1.0f);
	return _make_probes(p_state);
}

// How stiff the pressure makes the stiffest mode of the undeformed lattice, as a
// multiple of the shear modulus times the volume of a granule. It is found by
// letting the forces of a motion be the next motion, over and over, which ends at
// the stiffest one. It comes out a few percent low.
double GranuleSettler::_get_pressure_stiffness() const {
	LocalVector<Vec3d> motion;
	LocalVector<double> gain;
	LocalVector<double> average;
	// With one more at the end that stands for a missing neighbor.
	motion.resize_initialized(count + 1);
	gain.resize_initialized(count + 1);
	average.resize_initialized(count + 1);
	uint32_t random = 1;
	const auto get_random = [&]() {
		random = random * 1664525 + 1013904223;
		return double(random >> 8) / (1 << 23) - 1.0;
	};
	for (int32_t i = 0; i < count; i++) {
		motion[i].x = get_random();
		motion[i].y = get_random();
		motion[i].z = get_random();
	}
	const auto average_gain = [&](int32_t p_granule, const LocalVector<double> &p_values) {
		double sum = p_values[p_granule];
		for (int32_t other : lattice.neighbors[p_granule].ids) {
			sum += p_values[other];
		}
		return sum;
	};
	Vec3d bonds[BOND_COUNT];
	for (int d = 0; d < BOND_COUNT; d++) {
		bonds[d] = { BOND_DIRECTIONS[d][0] * double(cell[0]), BOND_DIRECTIONS[d][1] * double(cell[1]), BOND_DIRECTIONS[d][2] * double(cell[2]) };
	}
	double result = 0.0;
	for (int round = 0; round < STIFFNESS_ROUNDS; round++) {
		double squares = 0.0;
		for (int32_t i = 0; i < count; i++) {
			squares += motion[i].length_squared();
		}
		if (!(squares > 0.0)) {
			return 0.0;
		}
		// The change of volume, and its average over neighbors.
		const double factor = 1.0 / Math::sqrt(squares);
		for (int32_t i = 0; i < count; i++) {
			motion[i] = motion[i] * factor;
		}
		for (int32_t i = 0; i < count; i++) {
			Matrix3d sum = {};
			for (int d = 0; d < BOND_COUNT; d++) {
				const int32_t other = lattice.neighbors[i].ids[d];
				if (other != count) {
					const Vec3d change = motion[other] - motion[i];
					sum.c[0] = sum.c[0] + change * bonds[d].x;
					sum.c[1] = sum.c[1] + change * bonds[d].y;
					sum.c[2] = sum.c[2] + change * bonds[d].z;
				}
			}
			// The shapes are symmetric.
			const Matrix3d &shape = lattice.shapes[i];
			gain[i] = (sum.c[0].dot(shape.c[0]) + sum.c[1].dot(shape.c[1]) + sum.c[2].dot(shape.c[2])) * _at(bulk_weights, i);
		}
		// Twice the energy, for a motion of the length one.
		result = 0.0;
		for (int32_t i = 0; i < count; i++) {
			const double mean = average_gain(i, gain) * _at(shares, i);
			result += mean * mean * (1.0 - OWN_BULK) + gain[i] * gain[i] * OWN_BULK;
			average[i] = mean * _at(shares, i) * (1.0 - OWN_BULK);
		}
		// The force that goes with it.
		for (int32_t i = 0; i < count; i++) {
			motion[i] = { 0.0, 0.0, 0.0 };
		}
		for (int32_t i = 0; i < count; i++) {
			const double pressure = (average_gain(i, average) + gain[i] * OWN_BULK) * _at(bulk_weights, i);
			const Matrix3d stress = lattice.shapes[i] * pressure;
			for (int d = 0; d < BOND_COUNT; d++) {
				const int32_t other = lattice.neighbors[i].ids[d];
				if (other != count) {
					const Vec3d force = stress * bonds[d];
					motion[other] = motion[other] + force;
					motion[i] = motion[i] - force;
				}
			}
		}
	}
	return result * BULK_FACTOR;
}

void GranuleSettler::_link_groups() {
	links.resize(groups);
	scattered_ids.clear();
	const int32_t none = groups * 4;
	for (int32_t g = 0; g < groups; g++) {
		GroupLinks &link = links[g];
		link.straight = true;
		link.flat = false;
		for (int lane = 0; lane < 4 && g * 4 + lane < count; lane++) {
			const int32_t i = g * 4 + lane;
			link.flat = link.flat || _at(bulk_weights, i) == 0.0f || _at(bond_normals[0], i) != 0.0f || _at(bond_normals[1], i) != 0.0f || _at(bond_normals[2], i) != 0.0f;
		}
		for (int k = 0; k < 9; k++) {
			for (int lane = 0; lane < 4 && k % 4 != 0; lane++) {
				link.straight = link.straight && shapes[g].m[k].v[lane] == 0.0f;
			}
		}
		int32_t ids[BOND_COUNT][4];
		link.kind = GroupLinks::KIND_RUNS;
		for (int d = 0; d < BOND_COUNT; d++) {
			int32_t start = none;
			int mask = 0;
			bool is_run = true;
			for (int lane = 0; lane < 4; lane++) {
				const int32_t i = g * 4 + lane;
				const int32_t other = i < count ? lattice.neighbors[i].ids[d] : count;
				ids[d][lane] = other == count ? none : other;
				if (other != count) {
					is_run = is_run && (mask == 0 || start == other - lane);
					start = other - lane;
					mask |= 1 << lane;
				}
			}
			link.starts[d] = start;
			link.masks[d] = mask;
			if (!is_run || start < 0) {
				link.kind = GroupLinks::KIND_SCATTERED;
			} else if (mask != 0 && mask != 15 && link.kind == GroupLinks::KIND_RUNS) {
				link.kind = GroupLinks::KIND_PARTIAL_RUNS;
			}
		}
		if (link.kind == GroupLinks::KIND_SCATTERED) {
			for (int d = 0; d < BOND_COUNT; d++) {
				link.starts[d] = scattered_ids.size();
				for (int32_t id : ids[d]) {
					scattered_ids.push_back(id);
				}
			}
		}
	}
}

// The values of the neighbors of four granules in a direction, zero for those
// that are missing.
template <int KIND>
struct GranuleSettler::GroupFetch {
	const GroupLinks &link;
	const int32_t *scattered;

	_FORCE_INLINE_ Lanes operator()(const Float4 *p_values, int p_direction) const {
		alignas(16) static constexpr uint32_t MASKS[16][4] = {
#define GRANULE_MASK(m_bits) { m_bits & 1 ? 0xffffffff : 0, m_bits & 2 ? 0xffffffff : 0, m_bits & 4 ? 0xffffffff : 0, m_bits & 8 ? 0xffffffff : 0 }
			GRANULE_MASK(0), GRANULE_MASK(1), GRANULE_MASK(2), GRANULE_MASK(3),
			GRANULE_MASK(4), GRANULE_MASK(5), GRANULE_MASK(6), GRANULE_MASK(7),
			GRANULE_MASK(8), GRANULE_MASK(9), GRANULE_MASK(10), GRANULE_MASK(11),
			GRANULE_MASK(12), GRANULE_MASK(13), GRANULE_MASK(14), GRANULE_MASK(15)
#undef GRANULE_MASK
		};
		const float *values = p_values->v;
		const int32_t start = link.starts[p_direction];
		if constexpr (KIND == GroupLinks::KIND_SCATTERED) {
			const int32_t *ids = scattered + start;
			return Lanes::of(values[ids[0]], values[ids[1]], values[ids[2]], values[ids[3]]);
		} else if constexpr (KIND == GroupLinks::KIND_PARTIAL_RUNS) {
			return Lanes::load_loose(reinterpret_cast<const float *>(MASKS[link.masks[p_direction]])).keep(Lanes::load_loose(values + start));
		} else {
			return Lanes::load_loose(values + start);
		}
	}

	// All of them, and the granules' own.
	_FORCE_INLINE_ Lanes add_up(const Float4 *p_values, int32_t p_group) const {
		const GroupFetch &at = *this;
		Lanes sum = Lanes::load(p_values[p_group]);
		for (int d = 0; d < BOND_COUNT; d += 2) {
			sum = sum + (at(p_values, d) + at(p_values, d + 1));
		}
		return sum;
	}
};

// Calls with the number of each group of four, and what gets its neighbors.
template <typename F>
void GranuleSettler::_for_each_group(F &&p_function) const {
	const int32_t *scattered = scattered_ids.ptr();
	const GroupLinks *all_links = links.ptr();
	const int32_t group_count = groups;
	for (int32_t g = 0; g < group_count; g++) {
		const GroupLinks &link = all_links[g];
		switch (link.kind) {
			case GroupLinks::KIND_RUNS:
				p_function(g, GroupFetch<GroupLinks::KIND_RUNS>{ link, scattered });
				break;
			case GroupLinks::KIND_PARTIAL_RUNS:
				p_function(g, GroupFetch<GroupLinks::KIND_PARTIAL_RUNS>{ link, scattered });
				break;
			case GroupLinks::KIND_SCATTERED:
				p_function(g, GroupFetch<GroupLinks::KIND_SCATTERED>{ link, scattered });
				break;
		}
	}
}

// The rest lengths while material that has grown is let out.
void GranuleSettler::_set_scales(float p_ratio) {
	const float factor = 2.0f * granule_volume / bond_norm;
	double volumes = 0.0;
	for (int32_t i = 0; i < count; i++) {
		const float scale = first_scales[i] + (last_scales[i] - first_scales[i]) * p_ratio;
		_at(scales, i) = scale;
		_at(bond_stiffness, i) = factor * _at(shear, i) * scale;
		volumes += double(scale) * scale * scale;
	}
	wanted_volume = granule_volume * volumes;
	for (int32_t i = 0; i < count; i++) {
		const double scale = _at(scales, i);
		_at(volume_parts, i) = scale * scale * scale / volumes;
		float sum = 0.0f;
		for (int32_t other : lattice.neighbors[i].ids) {
			sum += other != count ? _at(bond_stiffness, i) + _at(bond_stiffness, other) : 0.0f;
		}
		_at(bond_sums, i) = sum;
	}
}

// How each granule moves what is tied to it, about the origin of the solver.
void GranuleSettler::_get_motions() {
	motions.resize(count);
	for (int32_t i = 0; i < count; i++) {
		const Vec3d position = { _at(positions[0], i), _at(positions[1], i), _at(positions[2], i) };
		motions[i] = GranuleSkin::get_motion(Matrix3d::from(_get_lane(deformations[i >> 2], i & 3)), _get_lane(rotations[i >> 2], i & 3), bind_inverses[i], bind_positions[i], position);
	}
}

// How much more volume the surface has than the granules, as a part of it.
void GranuleSettler::_measure_volume() {
	_get_motions();
	surface_skin.pose(motions, surface_points, posed_points.ptr());
	double sixfold = 0.0;
	for (int32_t t = 0; t < triangle_count; t++) {
		const int32_t *corners = triangles + t * 3;
		sixfold += posed_points[corners[0]].dot(posed_points[corners[1]].cross(posed_points[corners[2]]));
	}
	surface_gain = CLAMP(sixfold / 6.0 / wanted_volume - 1.0 - volume_gain, -0.05, 0.05);
}

// Ties a point of the surface, given where it was when the surface was tied, to
// the granule of the probe.
void GranuleSettler::_tie_probe(Probe &r_probe, const Vec3d &p_point) const {
	const Matrix3d inverse = Matrix3d::from(bind_inverses[r_probe.granule]);
	const Vec3d away = p_point - bind_positions[r_probe.granule];
	Vec3d offset = inverse * away * (inverse.determinant() < 0.0 ? -1.0 : 1.0);
	// In a granule that was badly deformed the point can seem to be far off, and a
	// force on it would turn the material as if with a long lever. What it touches
	// is found for the point where this has it.
	const double length = offset.length();
	const double longest = MAX(double(spacing), away.length());
	if (length > longest) {
		offset = offset * (longest / length);
	}
	const Vec3d lever = lattice.shapes[r_probe.granule] * offset;
	r_probe.offset[0] = offset.x;
	r_probe.offset[1] = offset.y;
	r_probe.offset[2] = offset.z;
	r_probe.lever[0] = lever.x * cell[0];
	r_probe.lever[1] = lever.y * cell[1];
	r_probe.lever[2] = lever.z * cell[2];
}

Vec3d GranuleSettler::_get_probe_place(const Probe &p_probe) const {
	const int32_t granule = p_probe.granule;
	const Vec3d center = { _at(positions[0], granule), _at(positions[1], granule), _at(positions[2], granule) };
	return center + Matrix3d::from(_get_lane(deformations[granule >> 2], granule & 3)) * Vec3d{ p_probe.offset[0], p_probe.offset[1], p_probe.offset[2] };
}

bool GranuleSettler::_make_probes(const GranuleState &p_state) {
	// Triangles larger than the granules get points of their own in between.
	LocalVector<Vec3d> points;
	LocalVector<Vec3d> normals;
	LocalVector<double> point_areas;
	points.resize(surface_point_count);
	memcpy(points.ptr(), surface_points, surface_point_count * sizeof(Vec3d));
	normals.resize_initialized(surface_point_count);
	point_areas.resize_initialized(surface_point_count);
	sample_triangles<false>(surface_points, triangles, triangle_count, spacing * 1.5, [&](int32_t p_triangle, double p_u, double p_v, double p_area) {
		const int32_t *corners = triangles + p_triangle * 3;
		const Vec3d &a = surface_points[corners[0]];
		const Vec3d ab = surface_points[corners[1]] - a;
		const Vec3d ac = surface_points[corners[2]] - a;
		const Vec3d normal = ab.cross(ac).normalized() * p_area;
		const int32_t corner = p_u + p_v < 1e-9 ? 0 : (p_u > 1.0 - 1e-9 ? 1 : (p_v > 1.0 - 1e-9 ? 2 : -1));
		if (corner != -1) {
			normals[corners[corner]] = normals[corners[corner]] + normal;
			point_areas[corners[corner]] += p_area;
		} else {
			points.push_back(a + ab * p_u + ac * p_v);
			normals.push_back(normal);
			point_areas.push_back(p_area);
		}
	});

	// However fine the mesh is, about one point for each granule under it is
	// enough. It stands for those around it that face the same way. Points on
	// edges and corners go first, as they are what touches.
	PointGrid point_grid;
	point_grid.build(points.ptr(), points.size(), spacing * PROBE_DISTANCE);
	LocalVector<bool> taken;
	taken.resize_initialized(points.size());
	LocalVector<double> areas;
	probe_points.clear();
	probe_normals.clear();
	for (bool sharp : { true, false }) {
		for (uint32_t i = 0; i < points.size(); i++) {
			if (taken[i] || (sharp && normals[i].length() > point_areas[i] * 0.95)) {
				continue;
			}
			double area = 0.0;
			point_grid.for_each_near(points[i], spacing * PROBE_DISTANCE, [&](int32_t p_id, double p_squared) {
				if (!taken[p_id] && normals[p_id].dot(normals[i]) >= 0.0) {
					taken[p_id] = true;
					area += point_areas[p_id];
				}
			});
			taken[i] = true;
			probe_points.push_back(points[i]);
			areas.push_back(area);
			// None for an edge, which faces no one way.
			probe_normals.push_back(sharp ? Vec3d{ 0.0, 0.0, 0.0 } : normals[i].normalized());
		}
	}
	searched_places.resize(probe_points.size());
	for (Vec3d &place : searched_places) {
		place = { Math::INF, 0.0, 0.0 };
	}
	if (_is_cancelled()) {
		return false;
	}
	probe_skin.bind(p_state, lattice, probe_points.ptr(), probe_points.size());
	if (_is_cancelled()) {
		return false;
	}
	surface_skin.bind(p_state, lattice, surface_points, surface_point_count);
	posed_points.resize(surface_point_count);

	bind_positions.resize(count);
	bind_inverses.resize(count);
	const bool is_bound = !p_state.bind_positions.is_empty();
	for (int32_t i = 0; i < count; i++) {
		bind_positions[i] = is_bound ? p_state.bind_positions[i] : p_state.get_lattice_position(i);
		bind_inverses[i] = is_bound ? p_state.bind_inverses[i] : IDENTITY;
	}

	// However many points a granule has, together they must not be so stiff that
	// the steps are too long for them.
	LocalVector<double> point_shares;
	point_shares.resize_initialized(count);
	const double side = double(spacing) * spacing;
	for (uint32_t i = 0; i < probe_points.size(); i++) {
		point_shares[probe_skin.nearest[i]] += areas[i] / side;
	}
	// The edges of the obstacles have points of their own, which are given their
	// place on this body when they come near.
	probes.resize(probe_points.size() + grid.get_edge_points().size() * EDGE_TIES);
	for (uint32_t i = 0; i < probe_points.size(); i++) {
		Probe &probe = probes[i];
		probe.granule = probe_skin.nearest[i];
		_tie_probe(probe, probe_points[i]);
		probe.share = areas[i] / side * MIN(1.0, 2.0 / MAX(point_shares[probe.granule], 1e-9));
	}
	return !_is_cancelled();
}

void GranuleSettler::_move_plates(double p_time) {
	const PlateMotion *plates[MOVER_MAX] = { nullptr, &options.floor, &options.lid };
	for (int m = MOVER_FLOOR; m < MOVER_MAX; m++) {
		const PlateMotion &motion = *plates[m];
		if (motion.is_empty()) {
			continue;
		}
		double height = motion[motion.size() - 1].y;
		double speed = 0.0;
		if (p_time < motion[0].x) {
			height = motion[0].y;
		} else {
			for (uint32_t i = 1; i < motion.size(); i++) {
				if (p_time < motion[i].x) {
					speed = (motion[i].y - motion[i - 1].y) / (motion[i].x - motion[i - 1].x);
					height = motion[i - 1].y + speed * (p_time - motion[i - 1].x);
					break;
				}
			}
		}
		// Along the way the plate faces, up for the floor and down for the lid.
		const double facing = m == MOVER_FLOOR ? 1.0 : -1.0;
		mover_offsets[m] = (height - origin.y) * facing;
		mover_speeds[m] = speed * facing;
	}
}

// How far a place is in front of a plate with its profile, and the way out.
double GranuleSettler::_get_plate_distance(int p_mover, const Vec3d &p_place, double p_reach, Vec3d &r_normal) const {
	const double facing = p_mover == MOVER_FLOOR ? 1.0 : -1.0;
	const Vec3d seen = { p_place.x + origin.x, p_place.y * facing - mover_offsets[p_mover], p_place.z + origin.z };
	const double distance = _get_profile(p_mover).get_distance(seen, p_reach, r_normal);
	r_normal.y *= facing;
	return distance;
}

// The deformation, but across a plane that all bonds of a granule lie in, it is as
// thick as the flow alone makes it and stands upright.
//
// There the deformation goes by the rotation of the granule, for want of bonds.
// Were its volume to go by that too, the pressure would turn the granules without
// a force that answers, which feeds their motion for as long as they are apart.
_FORCE_INLINE_ Mat3x4 GranuleSettler::_fill_planes(const Mat3x4 &p_deformation, const Mat3x4 &p_rest, int32_t p_group) const {
	const Vec3x4 normal = { Lanes::load(bond_normals[0][p_group]), Lanes::load(bond_normals[1][p_group]), Lanes::load(bond_normals[2][p_group]) };
	const Vec3x4 upright = p_deformation.cofactors() * normal;
	const Vec3x4 rest_upright = p_rest.cofactors() * normal;
	const Lanes sizes = (upright.dot(upright) * rest_upright.dot(rest_upright)).sqrt();
	// All of this is zero for a granule without such a plane.
	const Vec3x4 change = upright * (Lanes::load(scales[p_group]) / sizes.max(Lanes::all(1e-6f))) - p_deformation * normal;
	return { { p_deformation.c[0] + change * normal.x, p_deformation.c[1] + change * normal.y, p_deformation.c[2] + change * normal.z } };
}

// Adds up the bonds of each granule, each times its rest direction, and gets the
// deformation and the change of volume from that. A missing neighbor is one at
// zero, so nothing has to be asked.
void GranuleSettler::_update_deformations() {
	Float4 *gains_p = gains.ptr();
	Float4 *softening_p = softening.ptr();
	Float4x9 *deformations_p = deformations.ptr();
	const Float4x9 *shapes_p = shapes.ptr();
	const Float4x9 *rests_p = rests.ptr();
	const Float4 *scales_p = scales.ptr();
	const Float4 *volume_parts_p = volume_parts.ptr();
	const float softening_rate = steps == 0 ? 1.0f : MIN(1.0f, float(step_time / SOFTENING_TIME));
	Lanes gain_sum = Lanes::zero();
	// One direction after the other, so that fewer arrays are read at a time.
	for (int k = 0; k < 3; k++) {
		const Float4 *places = positions[k].ptr();
		const Float4 *rest_x = rest_sums[0].ptr();
		const Float4 *rest_y = rest_sums[1].ptr();
		const Float4 *rest_z = rest_sums[2].ptr();
		Float4 *places_around = place_sums[k].ptr();
		const Lanes side_x = Lanes::all(cell[0]);
		const Lanes side_y = Lanes::all(cell[1]);
		const Lanes side_z = Lanes::all(cell[2]);
		_for_each_group([&](int32_t p_group, const auto &p_fetch) {
			Lanes all = Lanes::zero();
			// Of a pair of opposites.
			const auto between = [&](int p_direction) {
				const Lanes a = p_fetch(places, p_direction);
				const Lanes b = p_fetch(places, p_direction + 1);
				all = all + (a + b);
				return a - b;
			};
			Lanes x = between(0);
			Lanes y = between(2);
			Lanes z = between(4);
			const Lanes xy = between(6);
			x = x + xy;
			y = y + xy;
			const Lanes xy2 = between(8);
			x = x + xy2;
			y = y - xy2;
			const Lanes xz = between(10);
			x = x + xz;
			z = z + xz;
			const Lanes xz2 = between(12);
			x = x + xz2;
			z = z - xz2;
			const Lanes yz = between(14);
			y = y + yz;
			z = z + yz;
			const Lanes yz2 = between(16);
			y = y + yz2;
			z = z - yz2;
			all.store(places_around[p_group]);
			const Lanes own = Lanes::load(places[p_group]);
			// The deformation is made from these below.
			Float4x9 &sums = deformations_p[p_group];
			((x - own * Lanes::load(rest_x[p_group])) * side_x).store(sums.m[k]);
			((y - own * Lanes::load(rest_y[p_group])) * side_y).store(sums.m[3 + k]);
			((z - own * Lanes::load(rest_z[p_group])) * side_z).store(sums.m[6 + k]);
		});
	}
	const GroupLinks *links_p = links.ptr();
	for (int32_t i = 0; i < groups; i++) {
		const Lanes one = Lanes::all(1.0f);
		const Lanes scale = Lanes::load(scales_p[i]);
		const Lanes stiffening = Lanes::all(lattice.stiffening) * scale;
		const Mat3x4 rest = Mat3x4::load(rests_p[i]);
		Mat3x4 sum = Mat3x4::load(deformations_p[i]);
		for (int c = 0; c < 3; c++) {
			sum.c[c] = sum.c[c] + rest.c[c] * stiffening;
		}
		const Mat3x4 deformation = links_p[i].straight ? sum.stretched(shapes_p[i]) : sum * Mat3x4::load(shapes_p[i]);
		deformation.store(deformations_p[i]);
		const Mat3x4 filled = links_p[i].flat ? _fill_planes(deformation, rest, i) : deformation;
		const Mat3x4 area = filled.cofactors();
		// Flowing does not change the volume, so this need not look at it.
		const Lanes inverse_scale = one / scale;
		const Lanes inverse_cube = inverse_scale * inverse_scale * inverse_scale;
		Lanes gain = filled.c[0].dot(area.c[0]) * inverse_cube - one;
		if (links_p[i].flat) {
			gain = gain * Lanes::load(bulk_weights[i]);
		}
		gain_sum = gain_sum + gain * Lanes::load(volume_parts_p[i]);
		gain.store(gains_p[i]);
		// Along a direction in which material is pressed flat, each bit further
		// takes more off the volume. For the steps to stay stable the pressure has
		// to answer by that much less, squared. This comes to nothing where the
		// material is not deformed, and near to it where it is flat or drawn out.
		const Lanes faces = (area.c[0].dot(area.c[0]) + area.c[1].dot(area.c[1]) + area.c[2].dot(area.c[2])) * inverse_cube * inverse_scale;
		//
		// It comes back slowly. If it went by the moment both ways, a granule could
		// be pushed apart by more than it took to press it, which feeds a motion.
		const Lanes soft = one / (one + (faces - Lanes::all(3.0f)).max(Lanes::zero()) * Lanes::all(SOFTENING));
		const Lanes last = Lanes::load(softening_p[i]);
		soft.min(last + (soft - last) * Lanes::all(softening_rate)).store(softening_p[i]);
	}
	// Those left over of the last four have no part in it.
	Float4 parts;
	gain_sum.store(parts);
	volume_gain = (parts.v[0] + parts.v[1]) + (parts.v[2] + parts.v[3]);
}

// The first half of the pressure that follows from the change of volume.
//
// The change is averaged over neighbors, and the pressure likewise, which is
// what makes it the force that goes with the averaged volume. Without this a
// slab of two layers would hardly bend: both would have to keep their volume,
// and there is only one distance between them to do it by.
//
// The material's own pressure lets go of some volume under a load. More of it
// builds up until the volume is back, and evens out between neighbors. This
// makes it as good as the same through a thin body, which can go on bending, but
// not all over a wide one, whose rim would be blown out by what the middle needs.
void GranuleSettler::_update_pressures(bool p_hold) {
	Float4 *averages_p = averages.ptr();
	Float4 *next_held_pressures_p = next_held_pressures.ptr();
	const Float4 *held_pressures_p = held_pressures.ptr();
	const Float4 *gains_p = gains.ptr();
	const Float4 *shares_p = shares.ptr();
	const Float4 *bond_counts_p = bond_counts.ptr();
	const Float4 *shear_p = shear.ptr();
	const Float4 *softening_p = softening.ptr();
	const float duration = step_time * PRESSURE_INTERVAL;
	_for_each_group([&](int32_t p_group, const auto &p_fetch) {
		const Lanes share = Lanes::load(shares_p[p_group]);
		const Lanes average = p_fetch.add_up(gains_p, p_group) * share;
		Lanes held = Lanes::load(held_pressures_p[p_group]);
		if (p_hold) {
			const Lanes build = Lanes::all(duration / PRESSURE_TIME);
			const Lanes spread = Lanes::all(MIN(duration / PRESSURE_SPREAD_TIME, 1.0 / 24.0));
			const Lanes around = p_fetch.add_up(held_pressures_p, p_group);
			const Lanes gone = held * (Lanes::all(1.0f) + Lanes::load(bond_counts_p[p_group]));
			held = held + (average + Lanes::all(surface_gain)) * build + (around - gone) * spread;
			held = held.max(Lanes::all(-1.0f)).min(Lanes::all(1.0f));
			held.store(next_held_pressures_p[p_group]);
		}
		const Lanes bulk = Lanes::all((1.0f - OWN_BULK) * BULK_FACTOR * granule_volume) * Lanes::load(shear_p[p_group]);
		const Lanes held_bulk = Lanes::all(BULK_FACTOR * granule_volume * mean_shear);
		((average * bulk * Lanes::load(softening_p[p_group]) + held * held_bulk) * share).store(averages_p[p_group]);
	});
	for (int32_t i = count; i < groups * 4; i++) {
		_at(averages, i) = 0.0f;
	}
	if (p_hold) {
		SWAP(held_pressures, next_held_pressures);
	}
}

// The rotation of each granule, its flow, and the stress it puts on its bonds.
void GranuleSettler::_update_stresses() {
	Float4x9 *rotations_p = rotations.ptr();
	Float4x9 *flows_p = flows.ptr();
	Float4x9 *rests_p = rests.ptr();
	const Float4x9 *deformations_p = deformations.ptr();
	const Float4x9 *moments_p = moments.ptr();
	const Float4x9 *shapes_p = shapes.ptr();
	const Float4 *shear_p = shear.ptr();
	const Float4 *softening_p = softening.ptr();
	const Float4 *averages_p = averages.ptr();
	const Float4 *gains_p = gains.ptr();
	const Float4 *scales_p = scales.ptr();
	const Float4 *yields_p = yields.ptr();
	const Float4 *flow_rates_p = flow_rates.ptr();
	Float4 *stresses_p[9];
	for (int k = 0; k < 9; k++) {
		stresses_p[k] = stresses[k].ptr();
	}
	_for_each_group([&](int32_t p_group, const auto &p_fetch) {
		const Lanes one = Lanes::all(1.0f);
		const Lanes half = Lanes::all(0.5f);
		const Lanes third = Lanes::all(1.0f / 3.0f);
		const Lanes modulus = Lanes::load(shear_p[p_group]);
		const Lanes gain = Lanes::load(gains_p[p_group]);
		const Lanes beyond = gain - gain.max(Lanes::all(-SHARED_GAIN)).min(Lanes::all(SHARED_GAIN));
		const Lanes own_bulk = Lanes::all(BULK_FACTOR * granule_volume) * modulus * Lanes::load(softening_p[p_group]);
		Lanes pressure = p_fetch.add_up(averages_p, p_group) + own_bulk * (gain * Lanes::all(OWN_BULK) + beyond);

		Mat3x4 rotation = Mat3x4::load(rotations_p[p_group]);
		Mat3x4 flow = Mat3x4::load(flows_p[p_group]);
		const Lanes scale = Lanes::load(scales_p[p_group]);
		const Lanes inverse_scale = one / scale;

		// Turns the rest shape, as it has flowed, to where the bonds pull at it the
		// least. One step from the last rotation is enough, as it changes little.
		// It has to be this rotation and not the one of the deformation, or the
		// bonds would turn the material by themselves where it has flowed far, and
		// feed its motion.
		const Mat3x4 deformation = Mat3x4::load(deformations_p[p_group]);
		const Mat3x4 sum = p_fetch.link.straight ? deformation.stretched(moments_p[p_group]) : deformation * Mat3x4::load(moments_p[p_group]);
		const Mat3x4 old_rest = Mat3x4::load(rests_p[p_group]);
		const Mat3x4 fit = sum * old_rest.transposed();
		const Vec3x4 torque = { fit.c[1].z - fit.c[2].y, fit.c[2].x - fit.c[0].z, fit.c[0].y - fit.c[1].x };
		const Lanes trace = (fit.c[0].x + fit.c[1].y + fit.c[2].z) * Lanes::all(1.01f);
		const Lanes xx = trace - fit.c[0].x;
		const Lanes yy = trace - fit.c[1].y;
		const Lanes zz = trace - fit.c[2].z;
		const Lanes xy = (fit.c[0].y + fit.c[1].x) * Lanes::all(-0.5f);
		const Lanes xz = (fit.c[0].z + fit.c[2].x) * Lanes::all(-0.5f);
		const Lanes yz = (fit.c[1].z + fit.c[2].y) * Lanes::all(-0.5f);
		const Vec3x4 row_x = { yy * zz - yz * yz, xz * yz - xy * zz, xy * yz - xz * yy };
		const Vec3x4 row_y = { row_x.y, xx * zz - xz * xz, xy * xz - xx * yz };
		const Vec3x4 row_z = { row_x.z, row_y.z, xx * yy - xy * xy };
		const Lanes determinant = xx * row_x.x + xy * row_x.y + xz * row_x.z;
		const Lanes size_factor = half / determinant.max(Lanes::all(1e-3f * bond_norm * bond_norm * bond_norm));
		Vec3x4 turn = { row_x.dot(torque) * size_factor, row_y.dot(torque) * size_factor, row_z.dot(torque) * size_factor };
		turn = turn * (one / (one + turn.dot(turn)));
		const Lanes factor = Lanes::all(2.0f) / (one + turn.dot(turn));
		for (int c = 0; c < 3; c++) {
			const Vec3x4 u = turn.cross(rotation.c[c]);
			rotation.c[c] = rotation.c[c] + (u + turn.cross(u)) * factor;
		}
		rotation.store(rotations_p[p_group]);

		if (flowing) {
			// The strain since it last flowed, which does not depend on a rotation.
			Mat3x4 elastic = deformation * flow;
			for (int c = 0; c < 3; c++) {
				elastic.c[c] = elastic.c[c] * inverse_scale;
			}
			const Lanes strain_xx = elastic.c[0].dot(elastic.c[0]) * half;
			const Lanes strain_yy = elastic.c[1].dot(elastic.c[1]) * half;
			const Lanes strain_zz = elastic.c[2].dot(elastic.c[2]) * half;
			const Lanes strain_xy = elastic.c[0].dot(elastic.c[1]) * half;
			const Lanes strain_xz = elastic.c[0].dot(elastic.c[2]) * half;
			const Lanes strain_yz = elastic.c[1].dot(elastic.c[2]) * half;
			const Lanes mean = (strain_xx + strain_yy + strain_zz) * third;
			Mat3x4 strain = { { { strain_xx - mean, strain_xy, strain_xz }, { strain_xy, strain_yy - mean, strain_yz }, { strain_xz, strain_yz, strain_zz - mean } } };
			const Lanes size = (strain.c[0].dot(strain.c[0]) + strain.c[1].dot(strain.c[1]) + strain.c[2].dot(strain.c[2])).sqrt();
			// By the measure of von Mises.
			const Lanes stress = Lanes::all(2.0f * 1.2247449f) * modulus * size;
			const Lanes yield = Lanes::load(yields_p[p_group]);
			const Lanes over = stress.above(yield);
			if (over.any()) {
				// Not more at once than leaves some of every length.
				const Lanes amount = over.keep(((one - yield / stress.max(yield)) * Lanes::load(flow_rates_p[p_group])).min(half / size.max(half)));
				for (int c = 0; c < 3; c++) {
					strain.c[c] = strain.c[c] * amount;
				}
				const Mat3x4 change = flow * strain;
				for (int c = 0; c < 3; c++) {
					flow.c[c] = flow.c[c] - change.c[c];
				}
				const Lanes correction = one - (flow.determinant() - one) * third;
				for (int c = 0; c < 3; c++) {
					flow.c[c] = flow.c[c] * correction;
				}
				flow.store(flows_p[p_group]);
			}
		}

		const Mat3x4 rest = rotation * flow.unit_inverse();
		rest.store(rests_p[p_group]);
		// The pressure pushes the way the volume grows. That has to be exact: the
		// forces of an even pressure add up to nothing for any deformation only
		// then, and what was left over would pull the granules out of line under a
		// high one.
		Mat3x4 area;
		if (p_fetch.link.flat) {
			area = _fill_planes(deformation, old_rest, p_group).cofactors();
			pressure = pressure * Lanes::load(bulk_weights[p_group]);
		} else {
			area = deformation.cofactors();
		}
		const Mat3x4 growth = p_fetch.link.straight ? area.stretched(shapes_p[p_group]) : area * Mat3x4::load(shapes_p[p_group]);
		const Lanes bond = Lanes::all(-2.0f / bond_norm * granule_volume) * modulus * scale * scale;
		for (int c = 0; c < 3; c++) {
			const Lanes side = Lanes::all(cell[c]);
			const Vec3x4 column = (growth.c[c] * pressure + rest.c[c] * bond) * side;
			column.x.store(stresses_p[c * 3][p_group]);
			column.y.store(stresses_p[c * 3 + 1][p_group]);
			column.z.store(stresses_p[c * 3 + 2][p_group]);
		}
	});
}

GranuleSettler::Contact &GranuleSettler::_add_contact(int32_t p_probe, int32_t p_surface, int32_t p_mover, const Vec3d &p_normal, double p_distance, float p_friction, uint32_t p_old) {
	Contact contact = {};
	contact.probe = p_probe;
	contact.surface = p_surface;
	contact.mover = p_mover;
	contact.normal[0] = p_normal.x;
	contact.normal[1] = p_normal.y;
	contact.normal[2] = p_normal.z;
	contact.distance = p_distance;
	contact.friction = p_friction;
	contact.is_edge = false;
	contact.held = 0.0f;
	contact.stuck = false;
	// What the point presses on and sticks to, it goes on doing.
	for (uint32_t i = p_old; i < contacts.size() && contacts[i].probe == p_probe; i++) {
		const Contact &old = contacts[i];
		if (old.surface == p_surface && old.normal[0] * contact.normal[0] + old.normal[1] * contact.normal[1] + old.normal[2] * contact.normal[2] > 0.8f) {
			contact.held = old.held;
			contact.stuck = old.stuck;
			for (int k = 0; k < 3; k++) {
				contact.anchor[k] = old.anchor[k];
			}
			break;
		}
	}
	new_contacts.push_back(contact);
	return new_contacts[new_contacts.size() - 1];
}

// Takes over all that the point was found to touch before, but for the plates.
void GranuleSettler::_keep_contacts(int32_t p_probe, uint32_t p_old) {
	for (uint32_t i = p_old; i < contacts.size() && contacts[i].probe == p_probe; i++) {
		if (contacts[i].mover == MOVER_NONE) {
			new_contacts.push_back(contacts[i]);
		}
	}
}

// Finds what each point of the surface could touch before the next search, and
// takes a plane for it. Unless all are to be searched, points that have hardly
// moved keep theirs.
void GranuleSettler::_find_contacts(bool p_all) {
	_get_motions();
	Vec3d low = { Math::INF, Math::INF, Math::INF };
	Vec3d high = low * -1.0;
	LocalVector<Vec3d> places;
	places.resize(probe_points.size());
	for (uint32_t i = 0; i < probe_points.size(); i++) {
		const Probe &probe = probes[i];
		const Vec3d p = _get_probe_place(probe);
		places[i] = p;
		low = { MIN(low.x, p.x), MIN(low.y, p.y), MIN(low.z, p.z) };
		high = { MAX(high.x, p.x), MAX(high.y, p.y), MAX(high.z, p.z) };
	}
	if (!low.is_finite() || !high.is_finite()) {
		return; // The next step says that it failed.
	}
	const double reach = spacing * CONTACT_REACH;
	if (!grid.is_empty()) {
		const Vec3d margin = Vec3d{ reach, reach, reach };
		if (!grid.is_covering(low + origin - margin, high + origin + margin)) {
			const Vec3d room = (high - low) * 0.25 + margin * 4.0;
			grid.cover(low + origin - room, high + origin + room);
		}
	}

	new_contacts.clear();
	uint32_t old = 0;
	const double keep_squared = spacing * KEEP_TRAVEL * spacing * KEEP_TRAVEL;
	LocalVector<int32_t> near_probes;
	LocalVector<Vec3d> near_places;
	LocalVector<bool> near_kept;
	for (uint32_t i = 0; i < probe_points.size(); i++) {
		while (old < contacts.size() && contacts[old].probe < int32_t(i)) {
			old++;
		}
		const bool near_floor = !options.floor.is_empty() && places[i].y - mover_offsets[MOVER_FLOOR] < reach * 2.0;
		const bool near_lid = !options.lid.is_empty() && -places[i].y - mover_offsets[MOVER_LID] < reach * 2.0;
		const bool near_surface = grid.is_near(places[i] + origin);
		if (!near_surface) {
			searched_places[i].x = Math::INF;
		}
		if (!near_floor && !near_lid && !near_surface) {
			continue;
		}
		// Where the surface really is, between all the granules that move it. The
		// planes are moved by the difference to where the one granule has it.
		Vec3d true_place = { 0.0, 0.0, 0.0 };
		double total = 0.0;
		for (uint32_t k = probe_skin.starts[i]; k < probe_skin.starts[i + 1]; k++) {
			const GranuleSkin::Motion &motion = motions[probe_skin.ids[k]];
			const double weight = probe_skin.weights[k];
			true_place = true_place + (motion.matrix * probe_points[i] + motion.offset) * weight;
			total += weight;
		}
		true_place = true_place * (1.0 / total);
		const Vec3d difference = true_place - places[i];

		const Vec3d up = { 0.0, 1.0, 0.0 };
		const auto add_profile_contact = [&](int p_mover) {
			// Only to tell whether it still touches the same side. Points further away
			// do not press on anything.
			Vec3d normal;
			_get_plate_distance(p_mover, true_place, spacing * PROFILE_RANGE, normal);
			Contact &contact = _add_contact(i, -p_mover, p_mover, normal, 0.0, options.plate_friction, old);
			contact.shift[0] = difference.x;
			contact.shift[1] = difference.y;
			contact.shift[2] = difference.z;
		};
		// Whatever is in front of a profile is also in front of its deepest groove,
		// so none that could touch it is missed by its tips.
		if (near_floor && true_place.y - mover_offsets[MOVER_FLOOR] < reach) {
			if (options.floor_profile.is_empty()) {
				_add_contact(i, -1, MOVER_FLOOR, up, -difference.y, options.plate_friction, old);
			} else {
				add_profile_contact(MOVER_FLOOR);
			}
		}
		if (near_lid && -true_place.y - mover_offsets[MOVER_LID] < reach) {
			if (options.lid_profile.is_empty()) {
				_add_contact(i, -2, MOVER_LID, up * -1.0, difference.y, options.plate_friction, old);
			} else {
				add_profile_contact(MOVER_LID);
			}
		}
		if (near_surface) {
			near_probes.push_back(i);
			near_places.push_back(true_place);
			const bool is_kept = !p_all && (places[i] - searched_places[i]).length_squared() < keep_squared;
			near_kept.push_back(is_kept);
			if (is_kept) {
				_keep_contacts(i, old);
				continue;
			}
			searched_places[i] = places[i];
			SurfaceGrid::Contact found[SurfaceGrid::MAX_CONTACTS];
			const int found_count = grid.find_contacts(true_place + origin, found);
			for (int k = 0; k < found_count; k++) {
				if (found[k].distance < reach) {
					Contact &contact = _add_contact(i, found[k].surface, MOVER_NONE, found[k].normal, found[k].normal.dot(places[i]) - found[k].distance, obstacle_friction[found[k].surface], old);
					if (found[k].is_edge) {
						const Vec3d &normal = found[k].edge_normal;
						contact.is_edge = true;
						contact.edge_normal[0] = normal.x;
						contact.edge_normal[1] = normal.y;
						contact.edge_normal[2] = normal.z;
						contact.edge_distance = normal.dot(places[i]) - found[k].edge_distance;
					}
				}
			}
		}
	}
	_find_edge_contacts(near_probes, near_places, near_kept);
	SWAP(contacts, new_contacts);
}

// Lets the edges of obstacles touch this body between the points it has. `p_near`
// are the points that are near anything, `p_places` where they are, and `p_kept`
// tells which of them have hardly moved.
void GranuleSettler::_find_edge_contacts(const LocalVector<int32_t> &p_near, const LocalVector<Vec3d> &p_places, const LocalVector<bool> &p_kept) {
	const LocalVector<SurfaceGrid::EdgePoint> &edge_points = grid.get_edge_points();
	if (edge_points.is_empty() || p_near.is_empty()) {
		return;
	}
	Vec3d low = p_places[0];
	Vec3d high = low;
	for (const Vec3d &p : p_places) {
		low = { MIN(low.x, p.x), MIN(low.y, p.y), MIN(low.z, p.z) };
		high = { MAX(high.x, p.x), MAX(high.y, p.y), MAX(high.z, p.z) };
	}
	const double reach = spacing * CONTACT_REACH;
	const double around = spacing;
	PointGrid near_points;
	near_points.build(p_places.ptr(), p_places.size(), around);
	near_edges.clear();
	// Each with how many of the others go before it.
	LocalVector<Pair<int32_t, int32_t>> kept_edges;
	for (uint32_t i = 0; i < edge_points.size(); i++) {
		const Vec3d point = edge_points[i].position - origin;
		if (point.x < low.x - reach || point.y < low.y - reach || point.z < low.z - reach || point.x > high.x + reach || point.y > high.y + reach || point.z > high.z + reach) {
			continue;
		}
		// The surface there, from the points around as they are turned now.
		Vec3d normal = { 0.0, 0.0, 0.0 };
		double total = 0.0;
		double nearest_squared = Math::INF;
		int32_t nearest = -1;
		bool is_kept = true;
		near_points.for_each_near(point, around, [&](int32_t p_id, double p_squared) {
			const int32_t probe = p_near[p_id];
			is_kept = is_kept && p_kept[p_id];
			if (p_squared < nearest_squared) {
				nearest_squared = p_squared;
				nearest = probe;
			}
			if (probe_normals[probe].length_squared() == 0.0) {
				return;
			}
			const Vec3d turned = (motions[probes[probe].granule].matrix.adjugate().transposed() * probe_normals[probe]).normalized();
			if (turned.dot(edge_points[i].normal) > -0.3) {
				return;
			}
			const double part = 1.0 - p_squared / (around * around);
			const double weight = part * part;
			normal = normal + turned * weight;
			total += weight;
		});
		// An edge of this body touches the other surface by itself.
		if (is_kept) {
			if (nearest != -1) {
				kept_edges.push_back({ int32_t(near_edges.size()), int32_t(i) });
			}
		} else if (total > 0.0 && probe_normals[nearest].length_squared() != 0.0) {
			near_edges.push_back({ point, normal.normalized(), Math::INF, int32_t(i), 0, {} });
		}
	}
	_measure_edge_heights();

	uint32_t old = 0;
	uint32_t next_kept = 0;
	const auto find_old = [&](int32_t p_id) {
		while (old < contacts.size() && contacts[old].probe < p_id) {
			old++;
		}
	};
	// The contacts stay in the order of their points.
	const auto keep_before = [&](int32_t p_place) {
		for (; next_kept < kept_edges.size() && kept_edges[next_kept].first <= p_place; next_kept++) {
			const int32_t id = probe_points.size() + kept_edges[next_kept].second;
			find_old(id);
			_keep_contacts(id, old);
		}
	};
	for (uint32_t i = 0; i < near_edges.size(); i++) {
		keep_before(i);
		const NearEdge &edge = near_edges[i];
		const double height = edge.height;
		if (height > reach || height < -spacing * SEARCH_REACH) {
			continue;
		}
		const Vec3d &normal = edge.normal;
		const SurfaceGrid::EdgePoint &edge_point = edge_points[edge.id];
		const int32_t id = probe_points.size() + edge.id;
		const Vec3d place = _tie_edge(edge, probes.ptr() + probe_points.size() + edge.id * EDGE_TIES);
		find_old(id);
		const Vec3d away = normal * -1.0;
		_add_contact(id, edge_point.surface, MOVER_NONE, away, away.dot(place + normal * height), obstacle_friction[edge_point.surface], old);
	}
	keep_before(near_edges.size());
}

// Ties the point that an edge presses on to the granules that carry the surface
// there, and returns where they have it. A single granule would have to be pushed
// in far to move the surface, which shakes soft bodies.
Vec3d GranuleSettler::_tie_edge(const NearEdge &p_edge, Probe *r_ties) const {
	const int32_t *corners = triangles + p_edge.triangle * 3;
	const double *parts = p_edge.parts;
	const int corner = parts[0] >= parts[1] && parts[0] >= parts[2] ? 0 : (parts[1] >= parts[2] ? 1 : 2);
	const Vec3d point = surface_points[corners[0]] * parts[0] + surface_points[corners[1]] * parts[1] + surface_points[corners[2]] * parts[2];
	// The largest first.
	uint32_t chosen[EDGE_TIES];
	int chosen_count = 0;
	for (uint32_t k = surface_skin.starts[corners[corner]]; k < surface_skin.starts[corners[corner] + 1]; k++) {
		int place = chosen_count;
		while (place > 0 && surface_skin.weights[k] > surface_skin.weights[chosen[place - 1]]) {
			place--;
		}
		if (place == EDGE_TIES) {
			continue;
		}
		chosen_count = MIN(chosen_count + 1, EDGE_TIES);
		for (int i = chosen_count - 1; i > place; i--) {
			chosen[i] = chosen[i - 1];
		}
		chosen[place] = k;
	}
	double total = 0.0;
	for (int i = 0; i < chosen_count; i++) {
		total += surface_skin.weights[chosen[i]];
	}
	Vec3d sum = { 0.0, 0.0, 0.0 };
	for (int i = 0; i < EDGE_TIES; i++) {
		Probe &tie = r_ties[i];
		if (i >= chosen_count) {
			tie = r_ties[0];
			tie.share = 0.0f;
			continue;
		}
		const int32_t granule = surface_skin.ids[chosen[i]];
		tie.granule = granule;
		tie.share = surface_skin.weights[chosen[i]] / total;
		_tie_probe(tie, point);
		sum = sum + _get_probe_place(tie) * tie.share;
	}
	return sum;
}

// How far each of the points in `near_edges` is above the surface as it is now,
// along the normal. Where the surface bends around an edge, the points of this
// body nearby would not tell.
void GranuleSettler::_measure_edge_heights() {
	if (near_edges.is_empty()) {
		return;
	}
	surface_skin.pose(motions, surface_points, posed_points.ptr());
	const double reach = spacing * SEARCH_REACH;
	LocalVector<Vec3d> points;
	points.resize(near_edges.size());
	Vec3d low = near_edges[0].point;
	Vec3d high = low;
	for (uint32_t i = 0; i < near_edges.size(); i++) {
		const Vec3d &p = near_edges[i].point;
		points[i] = p;
		low = { MIN(low.x, p.x), MIN(low.y, p.y), MIN(low.z, p.z) };
		high = { MAX(high.x, p.x), MAX(high.y, p.y), MAX(high.z, p.z) };
	}
	PointGrid point_grid;
	point_grid.build(points.ptr(), points.size(), spacing);
	for (int32_t t = 0; t < triangle_count; t++) {
		const int32_t *corners = triangles + t * 3;
		const Vec3d &a = posed_points[corners[0]];
		const Vec3d &b = posed_points[corners[1]];
		const Vec3d &c = posed_points[corners[2]];
		const Vec3d center = (a + b + c) * (1.0 / 3.0);
		const double size = Math::sqrt(MAX(MAX((a - center).length_squared(), (b - center).length_squared()), (c - center).length_squared())) + reach;
		if (center.x < low.x - size || center.y < low.y - size || center.z < low.z - size || center.x > high.x + size || center.y > high.y + size || center.z > high.z + size) {
			continue;
		}
		const Vec3d normal = (b - a).cross(c - a);
		point_grid.for_each_near(center, size, [&](int32_t p_id, double p_squared) {
			NearEdge &edge = near_edges[p_id];
			const double facing = normal.dot(edge.normal);
			if (!(facing > 0.0)) {
				return;
			}
			const double height = normal.dot(edge.point - a) / facing;
			if (Math::abs(height) >= Math::abs(edge.height)) {
				return;
			}
			const Vec3d place = edge.point - edge.normal * height;
			// A little over, so that no point falls between two triangles.
			const double margin = facing * -1e-6;
			if ((b - a).cross(place - a).dot(edge.normal) >= margin && (c - b).cross(place - b).dot(edge.normal) >= margin && (a - c).cross(place - c).dot(edge.normal) >= margin) {
				edge.height = height;
				edge.triangle = t;
				edge.parts[0] = (c - b).cross(place - b).dot(edge.normal) / facing;
				edge.parts[1] = (a - c).cross(place - c).dot(edge.normal) / facing;
				edge.parts[2] = 1.0 - edge.parts[0] - edge.parts[1];
			}
		});
	}
}

void GranuleSettler::_apply_contacts() {
	for (Values &values : contact_forces) {
		memset(values.ptr(), 0, values.size() * sizeof(Float4));
	}
	const float damping = CONTACT_DAMPING * granule_mass / step_time;
	const float hold_rate = MIN(step_time / CONTACT_TIME, 0.1);
	float *place_values[3];
	float *speed_values[3];
	float *force_values[3];
	float *stress_values[9];
	for (int k = 0; k < 3; k++) {
		place_values[k] = positions[k].ptr()->v;
		speed_values[k] = velocities[k].ptr()->v;
		force_values[k] = contact_forces[k].ptr()->v;
	}
	for (int k = 0; k < 9; k++) {
		stress_values[k] = stresses[k].ptr()->v;
	}
	const Probe *all_probes = probes.ptr();
	const Float4x9 *all_deformations = deformations.ptr();
	Contact *all_contacts = contacts.ptr();
	const uint32_t contact_count = contacts.size();
	const int32_t own_count = probe_points.size();
	const bool has_profile[MOVER_MAX] = { false, !options.floor_profile.is_empty(), !options.lid_profile.is_empty() };
	for (uint32_t i = 0; i < contact_count; i++) {
		Contact &contact = all_contacts[i];
		const int32_t edge = contact.probe - own_count;
		const Probe *ties = all_probes + (edge < 0 ? contact.probe : own_count + edge * EDGE_TIES);
		const int tie_count = edge < 0 ? 1 : EDGE_TIES;
		const float share = edge < 0 ? ties[0].share : EDGE_SHARE;
		const float *n = contact.normal;
		float place[3] = {};
		float v[3] = {};
		for (int t = 0; t < tie_count; t++) {
			const Probe &probe = ties[t];
			const int32_t granule = probe.granule;
			const Float4x9 &f = all_deformations[granule >> 2];
			const int lane = granule & 3;
			const float weight = edge < 0 ? 1.0f : probe.share;
			for (int k = 0; k < 3; k++) {
				place[k] += weight * (place_values[k][granule] + f.m[k].v[lane] * probe.offset[0] + f.m[3 + k].v[lane] * probe.offset[1] + f.m[6 + k].v[lane] * probe.offset[2]);
				v[k] += weight * speed_values[k][granule];
			}
		}
		float depth;
		float mover_speed = mover_speeds[contact.mover];
		if (has_profile[contact.mover]) {
			// A point can slide over a flank between two searches. Further out than
			// what is held it does not press, so there the distance does not matter.
			Vec3d normal;
			depth = -_get_plate_distance(contact.mover, Vec3d{ place[0] + contact.shift[0], place[1] + contact.shift[1], place[2] + contact.shift[2] }, contact.held + spacing * PROFILE_REACH, normal);
			contact.normal[0] = normal.x;
			contact.normal[1] = normal.y;
			contact.normal[2] = normal.z;
			mover_speed *= Math::abs(contact.normal[1]);
		} else {
			depth = contact.distance + mover_offsets[contact.mover] - (n[0] * place[0] + n[1] * place[1] + n[2] * place[2]);
		}
		if (contact.is_edge) {
			const float *other = contact.edge_normal;
			const float other_depth = contact.edge_distance - (other[0] * place[0] + other[1] * place[1] + other[2] * place[2]);
			if (other_depth < depth) {
				depth = other_depth;
				n = other;
			}
		}
		contact.held = MAX(contact.held + depth * hold_rate, 0.0f);
		if (!(depth + contact.held > 0.0f)) {
			contact.stuck = false;
			continue;
		}
		const float along = n[0] * v[0] + n[1] * v[1] + n[2] * v[2];
		const float c = damping * share;
		const float press = contact_stiffness * share * (depth + contact.held) - c * (along - mover_speed);
		if (!(press > 0.0f)) {
			contact.stuck = false;
			continue;
		}
		if (!contact.stuck) {
			contact.stuck = true;
			for (int k = 0; k < 3; k++) {
				contact.anchor[k] = place[k];
			}
		}
		// A spring to where the point sticks, which gives way at the limit.
		const float k_side = contact_stiffness * share * 0.5f;
		const float drift[3] = { place[0] - contact.anchor[0], place[1] - contact.anchor[1], place[2] - contact.anchor[2] };
		const float drift_along = n[0] * drift[0] + n[1] * drift[1] + n[2] * drift[2];
		float side[3];
		for (int k = 0; k < 3; k++) {
			side[k] = -k_side * (drift[k] - n[k] * drift_along) - c * (v[k] - n[k] * along);
		}
		const float limit = contact.friction * press;
		const float squared = side[0] * side[0] + side[1] * side[1] + side[2] * side[2];
		if (squared > limit * limit) {
			const float size = Math::sqrt(squared);
			for (int k = 0; k < 3; k++) {
				side[k] *= limit / size;
				contact.anchor[k] = place[k] + (k_side > 0.0f ? side[k] / k_side : 0.0f);
			}
		}
		// The force acts on the point, not on the middle of the granule, so it
		// turns the material as well.
		for (int t = 0; t < tie_count; t++) {
			const Probe &probe = ties[t];
			const int32_t granule = probe.granule;
			const float weight = edge < 0 ? 1.0f : probe.share;
			for (int k = 0; k < 3; k++) {
				const float force = (n[k] * press + side[k]) * weight;
				force_values[k][granule] += force;
				stress_values[k][granule] -= force * probe.lever[0];
				stress_values[3 + k][granule] -= force * probe.lever[1];
				stress_values[6 + k][granule] -= force * probe.lever[2];
			}
		}
	}
}

// Moves the granules on by a step, and returns the square of the largest speed.
float GranuleSettler::_move(bool &r_failed) {
	const Float4 *bond_stiffness_p = bond_stiffness.ptr();
	const Float4 *bond_sums_p = bond_sums.ptr();
	const Float4 *bond_counts_p = bond_counts.ptr();
	const Lanes damping = Lanes::all(BOND_DAMPING * granule_mass / step_time / BOND_COUNT);
	const float max_speed = MAX_STEP_TRAVEL * spacing / step_time;
	const Lanes limit = Lanes::all(max_speed * max_speed);
	Lanes fastest = Lanes::zero();
	Lanes sound = limit.above(Lanes::zero());
	// All that a neighbor has to know of a granule for the bond between them, but
	// for the stress.
	for (int32_t i = 0; i < groups; i++) {
		const Lanes stiff = Lanes::load(bond_stiffness_p[i]);
		for (int k = 0; k < 3; k++) {
			(stiff * Lanes::load(positions[k][i]) + damping * Lanes::load(velocities[k][i])).store(carried[k][i]);
		}
	}
	// Those left over of the last four stay where they are.
	Float4 weights[2];
	for (int lane = 0; lane < 4; lane++) {
		weights[0].v[lane] = -options.gravity * granule_mass;
		weights[1].v[lane] = (groups - 1) * 4 + lane < count ? weights[0].v[lane] : 0.0f;
	}
	// One direction after the other, so that fewer arrays are read at a time.
	for (int k = 0; k < 3; k++) {
		const Float4 *from = carried[k].ptr();
		const Float4 *stress_x = stresses[k].ptr();
		const Float4 *stress_y = stresses[3 + k].ptr();
		const Float4 *stress_z = stresses[6 + k].ptr();
		const Float4 *rest_x = rest_sums[0].ptr();
		const Float4 *rest_y = rest_sums[1].ptr();
		const Float4 *rest_z = rest_sums[2].ptr();
		const Float4 *places_around = place_sums[k].ptr();
		const Float4 *touching = contact_forces[k].ptr();
		Float4 *places = positions[k].ptr();
		Float4 *speeds = velocities[k].ptr();
		const Lanes acceleration = Lanes::all(step_time / granule_mass);
		const Lanes slowing = Lanes::all(MAX(0.0f, 1.0f - AIR_DAMPING * step_time));
		const Lanes duration = Lanes::all(step_time);
		_for_each_group([&](int32_t p_group, const auto &p_fetch) {
			const auto pair = [&](int p_direction) { return p_fetch(from, p_direction) + p_fetch(from, p_direction + 1); };
			const auto x = [&](int p_direction) { return p_fetch(stress_x, p_direction) - p_fetch(stress_x, p_direction + 1); };
			const auto y = [&](int p_direction) { return p_fetch(stress_y, p_direction) - p_fetch(stress_y, p_direction + 1); };
			const auto z = [&](int p_direction) { return p_fetch(stress_z, p_direction) - p_fetch(stress_z, p_direction + 1); };
			const Lanes own = Lanes::load(places[p_group]);
			const Lanes speed = Lanes::load(speeds[p_group]);
			// Added up in small sums, which the processor can do side by side.
			const Lanes pulls = ((pair(0) + pair(2)) + (pair(4) + pair(6))) + ((pair(8) + pair(10)) + (pair(12) + pair(14))) + pair(16);
			const Lanes held_back = own * Lanes::load(bond_sums_p[p_group]) + speed * damping * Lanes::load(bond_counts_p[p_group]);
			const Lanes pull = (pulls + Lanes::load(bond_stiffness_p[p_group]) * Lanes::load(places_around[p_group])) - held_back;
			const Lanes along_x = ((x(0) + x(6)) + (x(8) + x(10))) + (x(12) + Lanes::load(stress_x[p_group]) * Lanes::load(rest_x[p_group]));
			const Lanes along_y = ((y(2) + y(6)) + (y(14) - y(8))) + (y(16) + Lanes::load(stress_y[p_group]) * Lanes::load(rest_y[p_group]));
			const Lanes along_z = ((z(4) + z(10)) + (z(14) - z(12))) - (z(16) - Lanes::load(stress_z[p_group]) * Lanes::load(rest_z[p_group]));
			Lanes force = (pull + Lanes::load(touching[p_group])) + (along_x + (along_y + along_z));
			if (k == 1) {
				force = force + Lanes::load(weights[p_group == groups - 1]);
			}
			// Neighbors go by what was carried over, so these can move already.
			const Lanes next_speed = (speed + force * acceleration) * slowing;
			next_speed.store(speeds[p_group]);
			(own + next_speed * duration).store(places[p_group]);
		});
	}
	for (int32_t i = 0; i < groups; i++) {
		const Lanes x = Lanes::load(velocities[0][i]);
		const Lanes y = Lanes::load(velocities[1][i]);
		const Lanes z = Lanes::load(velocities[2][i]);
		const Lanes squared = x * x + y * y + z * z;
		// False for what is not a number, too.
		sound = sound.keep(limit.above(squared));
		fastest = fastest.max(squared);
	}
	r_failed = !sound.every();
	Float4 result;
	fastest.store(result);
	return MAX(MAX(result.v[0], result.v[1]), MAX(result.v[2], result.v[3]));
}

// Puts granules that are pushed into a plate back in front of it.
//
// Only the surface touches the plates, by contacts that give way a little. In the
// middle of a wide body that is pressed with friction the pressure gets so high
// that granules would be squeezed out past them, and never find the way back.
void GranuleSettler::_hold_between_plates() {
	float margin = PLATE_MARGIN * cell[1];
	if (!options.floor.is_empty() && !options.lid.is_empty()) {
		const float gap = -mover_offsets[MOVER_LID] - mover_offsets[MOVER_FLOOR];
		if (!(gap > 0.0f)) {
			return; // There is no room to hold anything in.
		}
		margin = MIN(margin, PLATE_GAP_MARGIN * gap);
	}
	float *places = positions[1].ptr()->v;
	float *speeds = velocities[1].ptr()->v;
	if (!options.floor.is_empty()) {
		const float lowest = mover_offsets[MOVER_FLOOR] + margin;
		const float speed = mover_speeds[MOVER_FLOOR];
		for (int32_t i = 0; i < count; i++) {
			if (places[i] < lowest) {
				places[i] = lowest;
				speeds[i] = MAX(speeds[i], speed);
			}
		}
	}
	if (!options.lid.is_empty()) {
		const float highest = -mover_offsets[MOVER_LID] - margin;
		const float speed = -mover_speeds[MOVER_LID];
		for (int32_t i = 0; i < count; i++) {
			if (places[i] > highest) {
				places[i] = highest;
				speeds[i] = MIN(speeds[i], speed);
			}
		}
	}
}

// The same for plates with a profile, or one of them. A granule goes the shortest
// way out, and the gap is as wide as it is where the granule is. Returns the square
// of the largest speed that is left.
float GranuleSettler::_hold_between_profiles() {
	const float cell_margin = PLATE_MARGIN * cell[1];
	const bool exists[MOVER_MAX] = { false, !options.floor.is_empty(), !options.lid.is_empty() };
	const bool has_gap = exists[MOVER_FLOOR] && exists[MOVER_LID];
	const double tip_gap = -mover_offsets[MOVER_LID] - mover_offsets[MOVER_FLOOR];
	// In front of the tips of both there is nothing to hold.
	const float lowest = exists[MOVER_FLOOR] ? mover_offsets[MOVER_FLOOR] + cell_margin : -INFINITY;
	const float highest = exists[MOVER_LID] ? -mover_offsets[MOVER_LID] - cell_margin : INFINITY;
	for (int32_t i = 0; i < count; i++) {
		const float height = _at(positions[1], i);
		if (height >= lowest && height <= highest) {
			continue;
		}
		Vec3d place = { _at(positions[0], i), height, _at(positions[2], i) };
		double margin = cell_margin;
		if (has_gap && tip_gap * PLATE_GAP_MARGIN < margin) {
			const double x = place.x + origin.x;
			const double z = place.z + origin.z;
			const double gap = tip_gap - options.floor_profile.get_height(x, z) - options.lid_profile.get_height(x, z);
			if (!(gap > 0.0)) {
				continue;
			}
			margin = MIN(margin, PLATE_GAP_MARGIN * gap);
		}
		for (int m = MOVER_FLOOR; m < MOVER_MAX; m++) {
			if (!exists[m]) {
				continue;
			}
			Vec3d normal;
			const double distance = _get_plate_distance(m, place, margin, normal);
			if (!(distance < margin)) {
				continue;
			}
			place = place + normal * (margin - distance);
			const Vec3d speed = { _at(velocities[0], i), _at(velocities[1], i), _at(velocities[2], i) };
			// Of the plate as well as of the granule, along the way out.
			const double push = mover_speeds[m] * Math::abs(normal.y) - normal.dot(speed);
			_at(positions[0], i) = place.x;
			_at(positions[1], i) = place.y;
			_at(positions[2], i) = place.z;
			if (push > 0.0) {
				_at(velocities[0], i) = speed.x + normal.x * push;
				_at(velocities[1], i) = speed.y + normal.y * push;
				_at(velocities[2], i) = speed.z + normal.z * push;
			}
		}
	}
	float fastest = 0.0f;
	for (int32_t i = 0; i < count; i++) {
		const float x = _at(velocities[0], i);
		const float y = _at(velocities[1], i);
		const float z = _at(velocities[2], i);
		fastest = MAX(fastest, x * x + y * y + z * z);
	}
	return fastest;
}

void GranuleSettler::get_plate_heights(double &r_floor, double &r_lid) const {
	r_floor = options.floor.is_empty() ? -Math::INF : origin.y + mover_offsets[MOVER_FLOOR];
	r_lid = options.lid.is_empty() ? Math::INF : origin.y - mover_offsets[MOVER_LID];
}

void GranuleSettler::_finish(GranuleState &r_state) const {
	Vec3d *positions_w = r_state.positions.ptrw();
	Matrix3f *rotations_w = r_state.rotations.ptrw();
	Matrix3f *flows_w = r_state.flows.ptrw();
	for (int32_t i = 0; i < count; i++) {
		positions_w[i] = origin + Vec3d{ _at(positions[0], i), _at(positions[1], i), _at(positions[2], i) };
		rotations_w[i] = Matrix3d::from(_get_lane(rotations[i >> 2], i & 3)).orthonormalized().to_float();
		flows_w[i] = _get_lane(flows[i >> 2], i & 3);
	}
	r_state.settled_growth = r_state.growth;
	float *pressures_w = r_state.pressures.ptrw();
	for (int32_t i = 0; i < count; i++) {
		pressures_w[i] = _at(held_pressures, i);
	}
}

GranuleSettler::Status GranuleSettler::settle(GranuleState &r_state) {
	Status status = _try_settle(r_state, 1.0);
	if (status == STATUS_FAILED) {
		// The step is right for all but the wildest motion. Half of it is slow, but
		// better than nothing.
		status = _try_settle(r_state, 0.5);
	}
	return status;
}

GranuleSettler::Status GranuleSettler::_try_settle(GranuleState &r_state, double p_step_scale) {
	steps = 0;
	time = 0.0;
	if (_is_cancelled()) {
		return STATUS_CANCELLED;
	}
	const FlushTinyFloats flush;
	grid.set_surfaces(obstacles, r_state.get_spacing() * SEARCH_REACH, r_state.get_spacing() * PROBE_DISTANCE);
	contacts.clear();
	if (_is_cancelled() || !_prepare(r_state, p_step_scale)) {
		return STATUS_CANCELLED;
	}

	const bool has_profiles = !options.floor_profile.is_empty() || !options.lid_profile.is_empty();
	options.floor_profile.prepare(spacing * PROFILE_RANGE);
	options.lid_profile.prepare(spacing * PROFILE_RANGE);
	double busy_time = MIN_SETTLE_TIME;
	for (const PlateMotion *motion : { &options.floor, &options.lid }) {
		if (!motion->is_empty()) {
			busy_time = MAX(busy_time, (*motion)[motion->size() - 1].x);
		}
	}
	if (growing) {
		busy_time = MAX(busy_time, GROWING_TIME);
	}
	const uint32_t max_steps = uint32_t(CLAMP(Math::ceil(options.max_time / step_time), 1.0, 4e9));
	const float calm = options.calm_speed * options.calm_speed;
	const uint32_t measure_interval = uint32_t(MAX(MEASURE_TIME / step_time, 1.0));
	uint32_t calm_steps = 0;
	uint32_t next_search = 0;
	float travel = 0.0f;
	float speed = 0.0f;
	Status status = STATUS_OUT_OF_TIME;
	while (steps < max_steps) {
		if (_is_cancelled()) {
			return STATUS_CANCELLED;
		}
		time = double(steps) * step_time;
		if (growing && time <= GROWING_TIME + step_time) {
			_set_scales(MIN(1.0, time / GROWING_TIME));
		}
		_move_plates(time);
		_update_deformations();
		_update_pressures(steps % PRESSURE_INTERVAL == 0);
		_update_stresses();
		if (steps % measure_interval == 0) {
			_measure_volume();
		}
		const float next_travel = (speed + MAX(Math::abs(mover_speeds[MOVER_FLOOR]), Math::abs(mover_speeds[MOVER_LID]))) * step_time;
		travel += next_travel;
		if (steps == next_search || travel + next_travel > spacing * SEARCH_TRAVEL) {
			const bool all = steps == next_search;
			_find_contacts(all);
			travel = 0.0f;
			next_search = all ? steps + MAX_SEARCH_INTERVAL : next_search;
		}
		_apply_contacts();
		bool failed;
		float squared = _move(failed);
		if (failed) {
			return STATUS_FAILED;
		}
		if (has_profiles) {
			// A granule that is pressed against a bar is thrown at it anew in each
			// step. How fast it is only counts once it has been held back, or none of
			// this would ever be at rest.
			squared = _hold_between_profiles();
		} else {
			_hold_between_plates();
		}
		speed = Math::sqrt(squared);
		steps++;
		if (progress && steps % 16 == 0) {
			progress->set(uint32_t(uint64_t(steps) * 1000 / max_steps));
		}
		calm_steps = squared < calm && time > busy_time ? calm_steps + 1 : 0;
		if (calm_steps > CALM_STEPS) {
			status = STATUS_CALM;
			break;
		}
	}
	time = double(steps) * step_time;
	_finish(r_state);
	return status;
}

// GranuleHeater

bool GranuleHeater::exchange(double p_seconds) {
	struct Link {
		int32_t from;
		int32_t to;
		double conductance; // W/K
	};
	struct Prepared {
		int32_t first;
		double conductivity;
		double spacing;
		Vec3d low;
		Vec3d high;
		PointGrid granules;
		SurfaceGrid surface;
	};
	const auto is_cancelled = [&]() { return cancel_flag && cancel_flag->is_set(); };
	LocalVector<Prepared> prepared;
	prepared.resize(bodies.size());
	LocalVector<Link> links;
	LocalVector<double> temperatures;
	LocalVector<double> capacities;
	// To the plates and the medium, added up for each granule.
	LocalVector<double> outer;
	LocalVector<double> outer_temperatures;
	double touch = 0.0;

	for (uint32_t b = 0; b < bodies.size(); b++) {
		if (is_cancelled()) {
			return false;
		}
		const Body &body = bodies[b];
		const GranuleState &state = *body.state;
		Prepared &own = prepared[b];
		const int32_t count = state.get_count();
		const double capacity = state.mass * body.specific_heat / count;
		own.first = temperatures.size();
		own.conductivity = body.diffusivity * body.specific_heat * state.mass / state.volume;
		own.spacing = state.get_spacing();
		touch = MAX(touch, own.spacing * 0.25);
		own.granules.build(state.positions.ptr(), count, own.spacing);
		own.low = own.high = body.vertices[0];
		for (int32_t i = 0; i < body.vertex_count; i++) {
			const Vec3d &v = body.vertices[i];
			own.low = { MIN(own.low.x, v.x), MIN(own.low.y, v.y), MIN(own.low.z, v.z) };
			own.high = { MAX(own.high.x, v.x), MAX(own.high.y, v.y), MAX(own.high.z, v.z) };
		}

		// Mostly along the axes, with a part across the edges to join cells that
		// meet only there. Together they conduct the same whatever the sides of
		// a cell are.
		const Vec3d &h = state.cell_size;
		const double diagonal = 0.05 / (own.spacing * own.spacing);
		const double axes[3] = { 1.0 / (h.x * h.x) - 4.0 * diagonal, 1.0 / (h.y * h.y) - 4.0 * diagonal, 1.0 / (h.z * h.z) - 4.0 * diagonal };
		GranuleLattice lattice;
		lattice.build(state);
		for (int32_t i = 0; i < count; i++) {
			temperatures.push_back(state.temperatures[i]);
			capacities.push_back(capacity);
			for (int d = 0; d < BOND_COUNT; d += 2) {
				const int32_t other = lattice.neighbors[i].ids[d];
				if (other == count) {
					continue;
				}
				// Where the material is pressed together heat has less far to go.
				const int32_t *direction = BOND_DIRECTIONS[d];
				const double rest = Vec3d{ direction[0] * h.x, direction[1] * h.y, direction[2] * h.z }.length_squared();
				const double now = (state.positions[other] - state.positions[i]).length_squared();
				const double nearer = CLAMP(rest / MAX(now, rest * 0.01), 0.25, 4.0);
				links.push_back({ own.first + i, own.first + other, capacity * body.diffusivity * nearer * (d < 6 ? axes[d / 2] : diagonal) });
			}
		}
	}
	outer.resize_initialized(temperatures.size());
	outer_temperatures.resize_initialized(temperatures.size());

	const Vec3d margin = { touch, touch, touch };
	const auto is_near = [&](uint32_t p_a, uint32_t p_b) {
		const Prepared &a = prepared[p_a];
		const Prepared &b = prepared[p_b];
		return a.low.x - touch <= b.high.x && a.low.y - touch <= b.high.y && a.low.z - touch <= b.high.z && b.low.x - touch <= a.high.x && b.low.y - touch <= a.high.y && b.low.z - touch <= a.high.z;
	};
	for (uint32_t b = 0; b < bodies.size(); b++) {
		if (is_cancelled()) {
			return false;
		}
		bool is_asked = false;
		for (uint32_t a = 0; a < bodies.size(); a++) {
			is_asked = is_asked || (a != b && is_near(a, b));
		}
		if (is_asked) {
			LocalVector<SurfaceGrid::Surface> surfaces;
			surfaces.push_back({ bodies[b].vertices, bodies[b].vertex_count, bodies[b].triangles, bodies[b].triangle_count });
			prepared[b].surface.set_surfaces(surfaces, MAX(touch, prepared[b].spacing), 0.0);
			if (is_cancelled()) {
				return false;
			}
			prepared[b].surface.cover(prepared[b].low - margin, prepared[b].high + margin);
		}
	}

	// Each piece of a surface passes heat between the granule under it and what
	// it touches: another body, a plate, or else the medium.
	for (uint32_t b = 0; b < bodies.size(); b++) {
		const Body &body = bodies[b];
		const Prepared &own = prepared[b];
		sample_triangles<true>(body.vertices, body.triangles, body.triangle_count, own.spacing * 0.5, [&](int32_t p_triangle, double p_u, double p_v, double p_area) {
			if (is_cancelled()) {
				return;
			}
			const int32_t *corners = body.triangles + p_triangle * 3;
			const Vec3d &a = body.vertices[corners[0]];
			const Vec3d ab = body.vertices[corners[1]] - a;
			const Vec3d ac = body.vertices[corners[2]] - a;
			const Vec3d place = a + ab * p_u + ac * p_v;
			const Vec3d normal = ab.cross(ac).normalized();
			const int32_t granule = own.granules.find_nearest(place, own.spacing);
			const double depth = CLAMP(Math::abs(normal.dot(place - body.state->positions[granule])), own.spacing * 0.25, own.spacing);
			const double resistance = depth / own.conductivity;

			for (uint32_t other = 0; other < bodies.size(); other++) {
				if (other == b || !is_near(b, other)) {
					continue;
				}
				SurfaceGrid::Contact found[SurfaceGrid::MAX_CONTACTS];
				if (prepared[other].surface.find_contacts(place, found) == 0 || Math::abs(found[0].distance) > touch) {
					continue;
				}
				const double other_spacing = prepared[other].spacing;
				const int32_t partner = prepared[other].granules.find_nearest(place, other_spacing);
				const double other_depth = CLAMP(Math::abs(found[0].normal.dot(place - bodies[other].state->positions[partner])), other_spacing * 0.25, other_spacing);
				// Half, as the other surface counts the same place again.
				links.push_back({ own.first + granule, prepared[other].first + partner, 0.5 * p_area / (resistance + other_depth / prepared[other].conductivity) });
				return;
			}
			double coefficient = medium_coefficient;
			double temperature = medium_temperature;
			for (const Plate &plate : plates) {
				bool is_touching = plate.exists;
				if (is_touching && plate.profile.is_empty()) {
					is_touching = Math::abs(place.y - plate.height) <= touch;
				} else if (is_touching) {
					// A triangle that goes around a tip cuts through it, so a place can
					// be behind the profile by more than the surface is.
					const double facing = &plate == &plates[0] ? 1.0 : -1.0;
					Vec3d out;
					const double distance = plate.profile.get_distance({ place.x, (place.y - plate.height) * facing, place.z }, touch * 1.001, out);
					is_touching = distance <= touch && distance >= -own.spacing;
				}
				if (is_touching) {
					coefficient = plate.coefficient;
					temperature = plate.temperature;
				}
			}
			if (coefficient > 0.0) {
				const double conductance = p_area / (resistance + 1.0 / coefficient);
				outer[own.first + granule] += conductance;
				outer_temperatures[own.first + granule] += conductance * temperature;
			}
		});
	}

	if (is_cancelled()) {
		return false;
	}

	LocalVector<double> flows;
	flows.resize(temperatures.size());
	double fastest = 0.0;
	for (uint32_t i = 0; i < flows.size(); i++) {
		flows[i] = outer[i];
	}
	for (const Link &link : links) {
		flows[link.from] += link.conductance;
		flows[link.to] += link.conductance;
	}
	for (uint32_t i = 0; i < flows.size(); i++) {
		fastest = MAX(fastest, flows[i] / capacities[i]);
	}
	// Well below the longest step that is stable, for the first moments to be
	// right too.
	const uint32_t steps = uint32_t(CLAMP(Math::ceil(p_seconds * fastest / 0.25), 1.0, 4e9));
	const double step_time = p_seconds / steps;
	LocalVector<Vector<float>> doneness;
	for (const Body &body : bodies) {
		doneness.push_back(body.state->doneness);
	}
	for (uint32_t step = 0; step < steps; step++) {
		if (is_cancelled()) {
			return false;
		}
		if (progress) {
			progress->set(uint32_t(uint64_t(step) * 1000 / steps));
		}
		for (uint32_t i = 0; i < flows.size(); i++) {
			flows[i] = outer_temperatures[i] - outer[i] * temperatures[i];
		}
		for (const Link &link : links) {
			const double flow = link.conductance * (temperatures[link.to] - temperatures[link.from]);
			flows[link.from] += flow;
			flows[link.to] -= flow;
		}
		for (uint32_t i = 0; i < flows.size(); i++) {
			temperatures[i] += flows[i] * step_time / capacities[i];
		}
		for (uint32_t b = 0; b < bodies.size(); b++) {
			const Body &body = bodies[b];
			if (body.rate_count == 0) {
				continue;
			}
			float *w = doneness[b].ptrw();
			for (int32_t i = 0; i < body.state->get_count(); i++) {
				w[i] += interpolate_table(body.rate_temperatures, body.rates, body.rate_count, temperatures[prepared[b].first + i]) * step_time;
			}
		}
	}
	for (uint32_t b = 0; b < bodies.size(); b++) {
		GranuleState &state = *bodies[b].state;
		float *w = state.temperatures.ptrw();
		for (int32_t i = 0; i < state.get_count(); i++) {
			w[i] = temperatures[prepared[b].first + i];
		}
		state.doneness = doneness[b];
	}
	return true;
}
