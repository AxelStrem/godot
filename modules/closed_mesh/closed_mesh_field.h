/**************************************************************************/
/*  closed_mesh_field.h                                                   */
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

#include "closed_mesh.h"

#include "core/variant/dictionary.h"

// A solid given by a field, made of segments that flow into each other or of
// samples on a grid. It makes a ClosedMesh of its surface, and tells normals and
// the nearest segments at any point.
//
// The field is kept apart from the mesh because a mesh has nothing of its own at
// its vertices, and a cut makes new ones: asked for afterwards, the normals and
// weights of cut pieces are as good as those of the whole. It never changes once
// it is made, so any number of threads can use one.
class ClosedMeshField : public RefCounted {
	GDCLASS(ClosedMeshField, RefCounted);

	using Vec3d = ClosedMeshInternal::Vec3d;

	struct Segment {
		Vec3d start;
		// Unit vectors: along the segment, and the way it is thin.
		Vec3d axis;
		Vec3d flat;
		double length;
		double flatness;
		double blend;
		double max_radius;
		int32_t id;
	};

	// The value at a point, below zero inside, and which way it grows.
	struct Value {
		double value;
		Vec3d gradient;
		int32_t nearest;
	};

	// Between what the distance to a segment is at all points of a ball.
	struct Bounds {
		int32_t segment;
		double low;
		double high;
	};

	bool is_grid = false;

	LocalVector<Segment> segments;
	// As many for each segment, by how far along it they are.
	int radius_count = 0;
	LocalVector<double> offsets;
	LocalVector<double> radii;
	double max_blend = 0.0;
	// The greatest but for one segment. No join reaches further, as it takes two.
	double second_blend = 0.0;

	PackedFloat32Array samples;
	Vector3i dimensions;
	double grid_cell_size = 0.0;
	double level = 0.0;

	double _get_radius(int32_t p_segment, double p_along, double &r_slope) const;
	double _get_segment_distance(int32_t p_segment, const Vec3d &p_point, double p_min_radius, Vec3d &r_gradient) const;
	Value _get_segments_value(const Vec3d &p_point, const int32_t *p_near, uint32_t p_near_count, double p_min_radius) const;
	Bounds _get_bounds(int32_t p_segment, const Vec3d &p_center, double p_spread, double p_min_radius, double p_rounding) const;
	void _leave_out_idle(LocalVector<Bounds> &r_bounds) const;
	void _find_near(const Vec3d *p_points, uint32_t p_count, bool p_for_weights, LocalVector<int32_t> &r_near) const;
	void _sample_block(const Vec3d &p_first, double p_cell_size, const int32_t *p_near, uint32_t p_near_count, double p_limit, float *r_values) const;

	double _get_sample(int p_x, int p_y, int p_z) const;
	Value _get_grid_value(const Vec3d &p_point) const;

	Vec3d _get_normal(const Value &p_value, const Vec3d &p_point) const;
	void _get_normals(const Vec3d *p_points, uint32_t p_count, Vector3 *r_normals) const;
	void _get_weights(const Vec3d *p_points, uint32_t p_count, int p_weight_count, int32_t *r_ids, float *r_weights) const;

	Ref<ClosedMesh> _create_segments_mesh(double p_cell_size) const;
	Ref<ClosedMesh> _create_grid_mesh() const;

protected:
	static void _bind_methods();

public:
	static Ref<ClosedMeshField> create_from_segments(const PackedVector3Array &p_starts, const PackedVector3Array &p_ends, const PackedFloat32Array &p_radii, const PackedFloat32Array &p_blends = PackedFloat32Array(), const PackedInt32Array &p_ids = PackedInt32Array(), const PackedFloat32Array &p_flatness = PackedFloat32Array(), const PackedVector3Array &p_flat_directions = PackedVector3Array(), const PackedFloat32Array &p_radius_positions = PackedFloat32Array());
	static Ref<ClosedMeshField> create_from_grid(const PackedFloat32Array &p_samples, const Vector3i &p_dimensions, double p_cell_size, double p_level = 0.0);

	Ref<ClosedMesh> create_mesh(double p_cell_size = 0.0) const;
	PackedFloat64Array get_distances(const PackedVector3Array &p_points) const;
	PackedVector3Array get_normals(const PackedVector3Array &p_points) const;
	Dictionary get_weights(const PackedVector3Array &p_points, int p_count = 4) const;
	Array get_render_arrays(const Ref<ClosedMesh> &p_mesh, const PackedInt32Array &p_flat_kinds = PackedInt32Array(), int p_weight_count = 0) const;
};
