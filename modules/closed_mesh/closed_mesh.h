/**************************************************************************/
/*  closed_mesh.h                                                         */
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
#include "plane_splitter.h"

#include "core/object/ref_counted.h"
#include "core/variant/typed_array.h"
#include "scene/resources/mesh.h"

// One closed triangle mesh of any shape, cut and measured from scripts.
//
// All there is to a mesh are the arrays below. Manifold, which does what the
// plane splitter does not, is given them anew by each operation that needs it,
// so a result depends on nothing but them: a mesh read back from bytes goes on
// exactly as the one written. There is no shared state and no lock either, so
// any number of meshes can be worked on at once, each by one thread.
class ClosedMesh : public RefCounted {
	GDCLASS(ClosedMesh, RefCounted);

	using Vec3d = ClosedMeshInternal::Vec3d;

	Vector<Vec3d> vertices;
	// Three vertices each, counter-clockwise as seen from outside.
	Vector<int32_t> triangles;
	// What a triangle carries is a row of a table, so that a cut copies one
	// number, and flat neighbours are known to be alike by it. Rows are distinct,
	// in the order the triangles first use them, and none is unused.
	Vector<int32_t> rows;
	Vector<int32_t> row_kinds;
	Vector<float> row_data;
	int data_size = 0;

	double snap_distance = 1e-7;
	double min_volume = 1e-12;

	int fallback_cut_count = 0;

	// Makes meshes, which are sound by the way it makes them, without the checks of
	// `create_from_arrays`.
	friend class ClosedMeshField;
	// Moves the vertices of its surface without going through single precision.
	friend class GranuleBody;

	// Triangles to make a mesh of, taking from `source` what they carry and the
	// settings. Vertices are numbered through both arrays.
	struct Parts {
		const ClosedMesh *source = nullptr;
		const Vec3d *vertices = nullptr;
		uint32_t vertex_count = 0;
		const Vec3d *points = nullptr;
		uint32_t point_count = 0;
		LocalVector<int32_t> triangles;
		LocalVector<int32_t> rows;
		// The kinds of the faces a cut makes, all different, which triangles name by
		// rows below zero: PlaneSplitter::CUT_ROW is the first, and each next one is
		// lower by one. They all carry `cut_data`.
		LocalVector<int32_t> cut_kinds;
		const float *cut_data = nullptr;
	};

	static Ref<ClosedMesh> _build(const Parts &p_parts);
	static Ref<ClosedMesh> _create_shape(const LocalVector<Vec3d> &p_vertices, const LocalVector<int32_t> &p_triangles, int p_kind, const PackedFloat32Array &p_data);
	static String _find_flaw(uint32_t p_vertex_count, const int32_t *p_triangles, uint32_t p_triangle_count);

	void _copy_from(const ClosedMesh &p_other);
	void _set_rows(const int32_t *p_kinds, const float *p_data, int p_data_size);
	bool _split_with_manifold(const PlaneSplitter &p_splitter, const Parts &p_cut, Ref<ClosedMesh> r_halves[2]) const;
	// Fills the halves, first what is outside the cutter. The cutter's rows are
	// places in the `cut_kinds` of `p_cut`, whose vertices are used for this mesh's.
	bool _divide_with_manifold(const Parts &p_cut, const LocalVector<Vec3d> &p_cutter_vertices, const Vector<int32_t> &p_cutter_triangles, const LocalVector<int32_t> &p_cutter_rows, Ref<ClosedMesh> r_halves[2]) const;
	LocalVector<bool> _find_inside(const Vector<Vec3d> &p_points) const;
	LocalVector<int32_t> _find_neighbors() const;
	uint32_t _find_bodies(LocalVector<int32_t> &r_body_of) const;
	Vec3d _get_centroid() const;

protected:
	static void _bind_methods();

public:
	static Ref<ClosedMesh> create_from_arrays(const PackedVector3Array &p_vertices, const PackedInt32Array &p_triangles, const PackedInt32Array &p_kinds = PackedInt32Array(), const PackedFloat32Array &p_data = PackedFloat32Array());
	static Ref<ClosedMesh> create_box(const Vector3 &p_size, int p_kind = 0, const PackedFloat32Array &p_data = PackedFloat32Array());
	static Ref<ClosedMesh> create_ellipsoid(const Vector3 &p_size, int p_segments = 16, int p_rings = 10, int p_kind = 0, const PackedFloat32Array &p_data = PackedFloat32Array());
	static Ref<ClosedMesh> create_cylinder(double p_diameter, double p_height, int p_segments = 32, int p_kind = 0, const PackedFloat32Array &p_data = PackedFloat32Array());
	static Ref<ClosedMesh> from_bytes(const PackedByteArray &p_bytes);
	PackedByteArray to_bytes() const;
	Ref<ClosedMesh> copy() const;

	void set_snap_distance(double p_distance);
	double get_snap_distance() const;
	void set_min_volume(double p_volume);
	double get_min_volume() const;

	TypedArray<ClosedMesh> split(const Plane &p_plane, int p_cut_kind = 0, const PackedFloat32Array &p_cut_data = PackedFloat32Array()) const;
	TypedArray<ClosedMesh> split_by_mesh(const Ref<ClosedMesh> &p_cutter, int p_cut_kind = 0, const PackedFloat32Array &p_cut_data = PackedFloat32Array()) const;
	TypedArray<ClosedMesh> separate() const;
	int get_fallback_cut_count() const;

	double get_volume() const;
	double get_surface_area() const;
	Vector3 get_centroid() const;
	PackedFloat64Array get_second_moment(const Vector3 &p_origin = Vector3()) const;
	AABB get_aabb() const;
	double get_extent(const Vector3 &p_direction) const;

	void transform(const Transform3D &p_transform);
	void refine(double p_length);
	void simplify(double p_tolerance = 0.0);

	PackedVector3Array get_convex_hull() const;
	bool is_convex(double p_tolerance = 1e-6) const;
	TypedArray<PackedVector3Array> convex_decompose(const Ref<MeshConvexDecompositionSettings> &p_settings = Ref<MeshConvexDecompositionSettings>()) const;

	int get_vertex_count() const;
	int get_triangle_count() const;
	int get_triangle_data_size() const;
	void set_vertices(const PackedVector3Array &p_vertices);
	PackedVector3Array get_vertices() const;
	PackedInt32Array get_triangles() const;
	void set_triangle_kinds(const PackedInt32Array &p_kinds);
	PackedInt32Array get_triangle_kinds() const;
	void set_triangle_data(const PackedFloat32Array &p_data);
	PackedFloat32Array get_triangle_data() const;
	PackedFloat64Array get_triangle_areas() const;
	PackedVector3Array get_triangle_normals() const;
	Array get_render_arrays() const;
};
