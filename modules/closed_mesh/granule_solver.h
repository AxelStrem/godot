/**************************************************************************/
/*  granule_solver.h                                                      */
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

#include "granule_simd.h"
#include "granule_surface.h"
#include "plate_profile.h"

#include "core/math/vector2.h"
#include "core/templates/safe_refcount.h"

namespace ClosedMeshInternal {

// Three columns.
struct Matrix3f {
	float m[9];
};

struct Matrix3d {
	Vec3d c[3];

	static Matrix3d identity() { return { { { 1.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 }, { 0.0, 0.0, 1.0 } } }; }
	static Matrix3d from(const Matrix3f &p_m) {
		return { { { p_m.m[0], p_m.m[1], p_m.m[2] }, { p_m.m[3], p_m.m[4], p_m.m[5] }, { p_m.m[6], p_m.m[7], p_m.m[8] } } };
	}
	Matrix3f to_float() const {
		return { { float(c[0].x), float(c[0].y), float(c[0].z), float(c[1].x), float(c[1].y), float(c[1].z), float(c[2].x), float(c[2].y), float(c[2].z) } };
	}
	Vec3d operator*(const Vec3d &p_v) const { return c[0] * p_v.x + c[1] * p_v.y + c[2] * p_v.z; }
	Matrix3d operator*(const Matrix3d &p_m) const { return { { *this * p_m.c[0], *this * p_m.c[1], *this * p_m.c[2] } }; }
	Matrix3d operator*(double p_s) const { return { { c[0] * p_s, c[1] * p_s, c[2] * p_s } }; }
	Matrix3d transposed() const { return { { { c[0].x, c[1].x, c[2].x }, { c[0].y, c[1].y, c[2].y }, { c[0].z, c[1].z, c[2].z } } }; }
	double determinant() const { return c[0].dot(c[1].cross(c[2])); }
	// The inverse times the determinant.
	Matrix3d adjugate() const { return Matrix3d{ { c[1].cross(c[2]), c[2].cross(c[0]), c[0].cross(c[1]) } }.transposed(); }
	// The nearest rotation, for a matrix close to one.
	Matrix3d orthonormalized() const {
		const Vec3d x = c[0].normalized();
		const Vec3d y = (c[1] - x * x.dot(c[1])).normalized();
		return { { x, y, x.cross(y) } };
	}
};

// All that the granules of a body are. They fill cells of a lattice, which is
// how they lie where nothing pulls at them, and those in cells next to each
// other, across a face or an edge, are bonded.
//
// The arrays are shared by copies until one of them changes.
struct GranuleState {
	int32_t dims[3] = {};
	Vec3d cell_size = { 0.0, 0.0, 0.0 };
	Vec3d lattice_origin = { 0.0, 0.0, 0.0 };
	// Of the material as it was made, before it grew.
	double volume = 0.0;
	double mass = 0.0;

	// The number of each granule's cell, going up. Rows along x come first, so
	// that neighbors in a row are next to each other.
	Vector<int32_t> cells;
	Vector<Vec3d> positions;
	Vector<Matrix3f> rotations;
	// How the material has flowed, as the inverse of the deformation it has
	// forgotten. The determinant is one.
	Vector<Matrix3f> flows;
	Vector<float> temperatures;
	Vector<float> doneness;
	// The volume as a part of what it was at first: what it should be, and what
	// it was the last time the body settled.
	Vector<float> growth;
	Vector<float> settled_growth;
	// What keeps the volume under a lasting load, on top of the pressure of the
	// material that is pressed together, and measured like it as a part of the
	// volume.
	Vector<float> pressures;

	// Where the granules were as the surface was tied to them, and the inverse of
	// how they were deformed. Empty while that is the undeformed lattice.
	Vector<Vec3d> bind_positions;
	Vector<Matrix3f> bind_inverses;

	int32_t get_count() const { return cells.size(); }
	double get_spacing() const { return MAX(cell_size.x, MAX(cell_size.y, cell_size.z)); }
	void get_cell(int32_t p_granule, int32_t r_cell[3]) const {
		const int32_t cell = cells[p_granule];
		r_cell[0] = cell % dims[0];
		r_cell[1] = cell / dims[0] % dims[1];
		r_cell[2] = cell / (dims[0] * dims[1]);
	}
	int32_t get_cell_number(int32_t p_x, int32_t p_y, int32_t p_z) const { return (p_z * dims[1] + p_y) * dims[0] + p_x; }
	Vec3d get_lattice_position(int32_t p_granule) const {
		int32_t cell[3];
		get_cell(p_granule, cell);
		return lattice_origin + Vec3d{ (cell[0] + 0.5) * cell_size.x, (cell[1] + 0.5) * cell_size.y, (cell[2] + 0.5) * cell_size.z };
	}

	// Fills the lattice with granules inside a closed mesh, and at least one
	// layer of them where it is thin. False if there would be too many.
	bool fill(const Vec3d *p_vertices, int32_t p_vertex_count, const int32_t *p_triangles, int32_t p_triangle_count, double p_spacing);
	// Gives the granules their neutral values, for `fill` and for reading.
	void reset_values();
	// Keeps the granules of these numbers, going up.
	GranuleState pick(const LocalVector<int32_t> &p_granules) const;
};

static constexpr int BOND_COUNT = 18;
// Along the axes, then in the planes xy, xz and yz. Pairs are opposites.
extern const int32_t BOND_DIRECTIONS[BOND_COUNT][3];

// What follows from which cells are filled.
struct GranuleLattice {
	struct Neighbors {
		// The count of granules stands for a missing one.
		int32_t ids[BOND_COUNT];
	};
	LocalVector<Neighbors> neighbors;
	// The sum of the bonds of a granule, and the matrix that turns the bonds as
	// they are into its deformation.
	LocalVector<Vec3d> rest_sums;
	LocalVector<Matrix3d> shapes;
	// Holds a granule's direction where it has no bonds.
	double stiffening = 0.0;

	void build(const GranuleState &p_state);
	// How each granule is deformed against the undeformed lattice.
	void get_deformations(const GranuleState &p_state, LocalVector<Matrix3d> &r_deformations) const;
	// Turns the granules' rotations to fit their positions.
	void fit_rotations(GranuleState &r_state) const;
};

// The points of a surface tied to the granules near them. Each moves with the
// weighted mean of their motions, so edges and flat faces stay what they are as
// long as the granules under them do.
struct GranuleSkin {
	LocalVector<uint32_t> starts;
	LocalVector<int32_t> ids;
	LocalVector<float> weights;
	LocalVector<int32_t> nearest;

	void bind(const GranuleState &p_state, const GranuleLattice &p_lattice, const Vec3d *p_points, uint32_t p_count);

	// How a granule moves what is tied to it.
	struct Motion {
		Matrix3d matrix;
		Vec3d offset;
	};
	// The inverse of the deformation at the time a surface is tied to a granule. A
	// granule too badly deformed for that gets the inverse of its rotation, times
	// minus one to tell it from others.
	static Matrix3f get_bind_inverse(const Matrix3d &p_deformation, const Matrix3f &p_rotation);
	static Motion get_motion(const Matrix3d &p_deformation, const Matrix3f &p_rotation, const Matrix3f &p_bind_inverse, const Vec3d &p_bind_position, const Vec3d &p_position);
	static void get_motions(const GranuleState &p_state, const GranuleLattice &p_lattice, LocalVector<Motion> &r_motions);
	void pose(const LocalVector<Motion> &p_motions, const Vec3d *p_points, Vec3d *r_points) const;
};

// Lets a body come to rest under its weight on whatever is below it, by explicit
// steps in time that are as short as its stiffness asks for.
class GranuleSettler {
public:
	enum Status {
		STATUS_CALM,
		STATUS_OUT_OF_TIME,
		STATUS_CANCELLED,
		STATUS_FAILED,
	};

	// A flat plate that moves up and down: pairs of time and height, going up in
	// time. There is none if this is empty.
	using PlateMotion = LocalVector<Vec2d>;

	struct Options {
		PlateMotion floor;
		PlateMotion lid;
		PlateProfile floor_profile;
		PlateProfile lid_profile;
		float plate_friction = 0.0f;
		double max_time = 0.6;
		double calm_speed = 0.004;
		double gravity = 9.81;
	};

	// One for each granule.
	const float *stiffness = nullptr;
	const float *yield_stress = nullptr;
	const float *flow_time = nullptr;

	// The surface as it was tied to the granules.
	const Vec3d *surface_points = nullptr;
	int32_t surface_point_count = 0;
	const int32_t *triangles = nullptr;
	int32_t triangle_count = 0;

	LocalVector<SurfaceGrid::Surface> obstacles;
	LocalVector<float> obstacle_friction;

	Options options;
	SafeFlag *cancel_flag = nullptr;
	SafeNumeric<uint32_t> *progress = nullptr; // In thousandths.

	uint32_t steps = 0;
	double time = 0.0;

	// Changes the state only if the result is calm or out of time.
	Status settle(GranuleState &r_state);
	// The heights between which the plates were as it ended, infinite where there
	// is no plate.
	void get_plate_heights(double &r_floor, double &r_lid) const;

private:
	enum Mover {
		MOVER_NONE,
		MOVER_FLOOR,
		MOVER_LID,
		MOVER_MAX,
	};

	// A point of the body's surface that can touch something.
	struct Probe {
		// The one granule it goes by between two searches.
		int32_t granule;
		float offset[3];
		// How much a force on the point turns and bends, for the bonds.
		float lever[3];
		// How much of the side of a cell it stands for, or for one of the granules
		// that a point under an edge is tied to, how much of the point it carries.
		float share;
	};
	// How many granules carry a point under an edge.
	static constexpr int EDGE_TIES = 8;

	struct Contact {
		int32_t probe;
		// The obstacle, or below zero for the floor and the lid.
		int32_t surface;
		int32_t mover;
		float normal[3];
		float distance;
		// The other side of an outer edge, if there is one.
		bool is_edge;
		float edge_normal[3];
		float edge_distance;
		// For a plate with a profile, from where the one granule has the point to
		// where it really is. The normal and the distance are asked for every time.
		float shift[3];
		float friction;
		// How much deeper than it is the point presses, from what has built up.
		float held;
		// Where the point sticks.
		float anchor[3];
		bool stuck;
	};

	int32_t count = 0;
	int32_t groups = 0;
	Vec3d origin = { 0.0, 0.0, 0.0 };
	float spacing = 0.0f;
	float cell[3] = {};
	float granule_mass = 0.0f;
	float granule_volume = 0.0f;
	float bond_norm = 0.0f;
	float step_time = 0.0f;
	float contact_stiffness = 0.0f;
	float mean_shear = 0.0f;
	double wanted_volume = 0.0;
	double volume_gain = 0.0;
	double surface_gain = 0.0;
	bool flowing = false;
	bool growing = false;

	// Where a group of four granules finds its neighbors in each direction.
	struct GroupLinks {
		enum Kind : uint8_t {
			// Next to each other, or none for any of the four.
			KIND_RUNS,
			// The same, but some of the four may have none.
			KIND_PARTIAL_RUNS,
			// Anywhere, by a list.
			KIND_SCATTERED,
		};
		int32_t starts[BOND_COUNT];
		uint8_t masks[BOND_COUNT];
		Kind kind;
		// Whether the shapes are diagonal, as they are within a layer.
		bool straight;
		// Whether the bonds of any of the four all lie in a plane or on a line.
		bool flat;
	};
	template <int KIND>
	struct GroupFetch;

	GranuleLattice lattice;
	LocalVector<GroupLinks> links;
	LocalVector<int32_t> scattered_ids;
	// Values of the granules, four at a time. What is read of neighbors ends with
	// four zeros, which stand for a missing one.
	using Values = LocalVector<Float4>;
	Values positions[3];
	Values velocities[3];
	Values place_sums[3];
	Values carried[3];
	Values stresses[9];
	Values contact_forces[3];
	Values rest_sums[3];
	Values bond_stiffness;
	// Of all bonds of a granule, both sides together.
	Values bond_sums;
	Values bond_counts;
	Values shares;
	Values shear;
	Values yields;
	Values flow_rates;
	Values scales;
	Values volume_parts;
	Values gains;
	Values softening;
	Values averages;
	Values held_pressures;
	Values next_held_pressures;
	// Of the plane that all bonds of a granule lie in, zero where there is none.
	Values bond_normals[3];
	// Zero for a granule whose bonds lie on a line, one for the others.
	Values bulk_weights;
	LocalVector<Float4x9> shapes;
	// The inverse of the shapes: the squares of the bonds, added up.
	LocalVector<Float4x9> moments;
	LocalVector<Float4x9> rotations;
	LocalVector<Float4x9> flows;
	LocalVector<Float4x9> deformations;
	// How the bonds would be if only the flow and the rotation counted.
	LocalVector<Float4x9> rests;
	LocalVector<float> first_scales;
	LocalVector<float> last_scales;

	LocalVector<Vec3d> probe_points;
	LocalVector<Vec3d> probe_normals;
	LocalVector<Probe> probes;
	GranuleSkin probe_skin;
	GranuleSkin surface_skin;
	LocalVector<Vec3d> posed_points;
	LocalVector<GranuleSkin::Motion> motions;
	// Where each point was when it was last searched for what it touches.
	LocalVector<Vec3d> searched_places;
	// The points on edges of obstacles that could touch this body, with the normal
	// of its surface there.
	struct NearEdge {
		Vec3d point;
		Vec3d normal;
		double height;
		int32_t id;
		// The triangle of the surface that it is above, and how much each corner of
		// it counts there.
		int32_t triangle;
		double parts[3];
	};
	LocalVector<NearEdge> near_edges;
	LocalVector<Matrix3f> bind_inverses;
	LocalVector<Vec3d> bind_positions;
	LocalVector<Contact> contacts;
	LocalVector<Contact> new_contacts;
	SurfaceGrid grid;
	float mover_offsets[MOVER_MAX] = {};
	float mover_speeds[MOVER_MAX] = {};

	Status _try_settle(GranuleState &r_state, double p_step_scale);
	bool _is_cancelled() const { return cancel_flag && cancel_flag->is_set(); }
	// False if cancelled.
	bool _prepare(const GranuleState &p_state, double p_step_scale);
	void _tie_probe(Probe &r_probe, const Vec3d &p_point) const;
	Vec3d _get_probe_place(const Probe &p_probe) const;
	bool _make_probes(const GranuleState &p_state);
	void _set_scales(float p_ratio);
	void _move_plates(double p_time);
	double _get_pressure_stiffness() const;
	void _link_groups();
	template <typename F>
	void _for_each_group(F &&p_function) const;
	_FORCE_INLINE_ Mat3x4 _fill_planes(const Mat3x4 &p_deformation, const Mat3x4 &p_rest, int32_t p_group) const;
	void _update_deformations();
	void _update_pressures(bool p_hold);
	void _update_stresses();
	void _get_motions();
	void _measure_volume();
	void _keep_contacts(int32_t p_probe, uint32_t p_old);
	void _find_contacts(bool p_all);
	void _find_edge_contacts(const LocalVector<int32_t> &p_near, const LocalVector<Vec3d> &p_places, const LocalVector<bool> &p_kept);
	void _measure_edge_heights();
	Vec3d _tie_edge(const NearEdge &p_edge, Probe *r_ties) const;
	Contact &_add_contact(int32_t p_probe, int32_t p_surface, int32_t p_mover, const Vec3d &p_normal, double p_distance, float p_friction, uint32_t p_old);
	void _apply_contacts();
	float _move(bool &r_failed);
	const PlateProfile &_get_profile(int p_mover) const { return p_mover == MOVER_FLOOR ? options.floor_profile : options.lid_profile; }
	double _get_plate_distance(int p_mover, const Vec3d &p_place, double p_reach, Vec3d &r_normal) const;
	void _hold_between_plates();
	float _hold_between_profiles();
	void _finish(GranuleState &r_state) const;
};

// Heat passing through bodies and between them.
class GranuleHeater {
public:
	struct Body {
		GranuleState *state = nullptr;
		const Vec3d *vertices = nullptr;
		int32_t vertex_count = 0;
		const int32_t *triangles = nullptr;
		int32_t triangle_count = 0;
		double diffusivity = 0.0;
		double specific_heat = 0.0;
		// Doneness gained in a second, for temperatures going up.
		const float *rate_temperatures = nullptr;
		const float *rates = nullptr;
		int32_t rate_count = 0;
	};

	struct Plate {
		bool exists = false;
		double height = 0.0;
		PlateProfile profile;
		double temperature = 0.0;
		// Heat passed in W/(m² K).
		double coefficient = 0.0;
	};

	LocalVector<Body> bodies;
	Plate plates[2];
	double medium_temperature = 0.0;
	double medium_coefficient = 0.0;
	SafeFlag *cancel_flag = nullptr;
	SafeNumeric<uint32_t> *progress = nullptr;

	// False if it was cancelled, which leaves the bodies as they were.
	bool exchange(double p_seconds);
};

// Between the entries of a table whose places go up; the ends go on outside.
float interpolate_table(const float *p_places, const float *p_values, int32_t p_count, float p_place);

} // namespace ClosedMeshInternal
