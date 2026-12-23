/**************************************************************************/
/*  closed_mesh.cpp                                                       */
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

#include "closed_mesh.h"

#include "core/io/marshalls.h"
#include "core/object/class_db.h"
#include "core/templates/hash_map.h"

#include <manifold/manifold.h>

using namespace ClosedMeshInternal;

// The first bytes of a mesh written by `to_bytes`, "CMSH", and the version of
// what follows.
static constexpr uint32_t BYTES_MAGIC = 0x48534d43;
static constexpr uint32_t BYTES_VERSION = 1;
static constexpr uint32_t BYTES_HEADER = 6 * 4 + 2 * 8;

// More triangles than this from `refine` is taken for a mistaken length.
static constexpr double MAX_REFINED_TRIANGLES = 2e7;

static Vector3 _to_vector3(const Vec3d &p_v) {
	return Vector3(p_v.x, p_v.y, p_v.z);
}

static Vec3d _to_vec3d(const Vector3 &p_v) {
	return { p_v.x, p_v.y, p_v.z };
}

// Kept as doubles, with a triangle's row as Manifold's face number: it keeps
// apart triangles whose numbers differ, and hands them on.
static manifold::MeshGL64 _to_manifold(const Vec3d *p_vertices, uint32_t p_vertex_count, const int32_t *p_triangles, const int32_t *p_rows, uint32_t p_triangle_count) {
	manifold::MeshGL64 mesh;
	mesh.vertProperties.resize(p_vertex_count * 3);
	for (uint32_t i = 0; i < p_vertex_count; i++) {
		mesh.vertProperties[i * 3] = p_vertices[i].x;
		mesh.vertProperties[i * 3 + 1] = p_vertices[i].y;
		mesh.vertProperties[i * 3 + 2] = p_vertices[i].z;
	}
	mesh.triVerts.assign(p_triangles, p_triangles + p_triangle_count * 3);
	mesh.faceID.assign(p_rows, p_rows + p_triangle_count);
	mesh.runIndex = { 0, p_triangle_count * 3 };
	mesh.runOriginalID = { manifold::Manifold::ReserveIDs(1) };
	return mesh;
}

static LocalVector<Vec3d> _get_manifold_vertices(const manifold::MeshGL64 &p_mesh) {
	LocalVector<Vec3d> vertices;
	vertices.reserve(p_mesh.NumVert());
	for (size_t i = 0; i < p_mesh.NumVert(); i++) {
		const manifold::vec3 v = p_mesh.GetVertPos(i);
		vertices.push_back({ v.x, v.y, v.z });
	}
	return vertices;
}

// Says why triangles do not make a closed mesh; empty when they do.
String ClosedMesh::_find_flaw(uint32_t p_vertex_count, const int32_t *p_triangles, uint32_t p_triangle_count) {
	EdgeMap edges;
	edges.reset(p_triangle_count * 3);
	for (uint32_t t = 0; t < p_triangle_count; t++) {
		const int32_t *corners = p_triangles + t * 3;
		for (int k = 0; k < 3; k++) {
			if (corners[k] < 0 || uint32_t(corners[k]) >= p_vertex_count) {
				return vformat("triangle %d uses vertex %d, and there are %d.", t, corners[k], p_vertex_count);
			}
		}
		for (int k = 0; k < 3; k++) {
			const int32_t a = corners[k];
			const int32_t b = corners[(k + 1) % 3];
			if (a == b) {
				return vformat("triangle %d uses vertex %d twice.", t, a);
			}
			if (!edges.insert(a, b, t)) {
				return vformat("triangles %d and %d both go from vertex %d to %d: they face opposite ways, or more than two triangles meet there.", *edges.find(a, b), t, a, b);
			}
		}
	}
	for (uint32_t t = 0; t < p_triangle_count; t++) {
		for (int k = 0; k < 3; k++) {
			const int32_t a = p_triangles[t * 3 + k];
			const int32_t b = p_triangles[t * 3 + (k + 1) % 3];
			if (!edges.find(b, a)) {
				return vformat("the edge of triangle %d from vertex %d to %d has no triangle on its other side. Triangles that meet have to share their vertices.", t, a, b);
			}
		}
	}
	return String();
}

Ref<ClosedMesh> ClosedMesh::_build(const Parts &p_parts) {
	const ClosedMesh &source = *p_parts.source;
	Ref<ClosedMesh> mesh;
	mesh.instantiate();
	mesh->data_size = source.data_size;
	mesh->snap_distance = source.snap_distance;
	mesh->min_volume = source.min_volume;
	mesh->fallback_cut_count = source.fallback_cut_count;

	// Vertices keep their order.
	LocalVector<int32_t> vertex_map;
	vertex_map.resize_initialized(p_parts.vertex_count + p_parts.point_count);
	for (int32_t id : p_parts.triangles) {
		vertex_map[id] = 1;
	}
	int32_t vertex_count = 0;
	for (int32_t &mapped : vertex_map) {
		mapped = mapped ? vertex_count++ : -1;
	}
	mesh->vertices.resize_uninitialized(vertex_count);
	Vec3d *vertices_w = mesh->vertices.ptrw();
	for (uint32_t i = 0; i < vertex_map.size(); i++) {
		if (vertex_map[i] != -1) {
			vertices_w[vertex_map[i]] = i < p_parts.vertex_count ? p_parts.vertices[i] : p_parts.points[i - p_parts.vertex_count];
		}
	}
	mesh->triangles.resize_uninitialized(p_parts.triangles.size());
	int32_t *triangles_w = mesh->triangles.ptrw();
	for (uint32_t i = 0; i < p_parts.triangles.size(); i++) {
		triangles_w[i] = vertex_map[p_parts.triangles[i]];
	}

	// A row of the cut may be one the mesh has.
	const int32_t row_count = source.row_kinds.size();
	const size_t data_bytes = sizeof(float) * source.data_size;
	LocalVector<int32_t> cut_rows;
	for (uint32_t k = 0; k < p_parts.cut_kinds.size(); k++) {
		int32_t cut_row = row_count + k;
		for (int32_t i = 0; i < row_count; i++) {
			if (source.row_kinds[i] == p_parts.cut_kinds[k] && (data_bytes == 0 || memcmp(source.row_data.ptr() + i * source.data_size, p_parts.cut_data, data_bytes) == 0)) {
				cut_row = i;
				break;
			}
		}
		cut_rows.push_back(cut_row);
	}
	LocalVector<int32_t> row_map;
	row_map.resize_initialized(row_count + cut_rows.size());
	LocalVector<int32_t> used_rows;
	mesh->rows.resize_uninitialized(p_parts.rows.size());
	int32_t *rows_w = mesh->rows.ptrw();
	for (uint32_t i = 0; i < p_parts.rows.size(); i++) {
		const int32_t row = p_parts.rows[i] < 0 ? cut_rows[PlaneSplitter::CUT_ROW - p_parts.rows[i]] : p_parts.rows[i];
		if (row_map[row] == 0) {
			used_rows.push_back(row);
			row_map[row] = used_rows.size();
		}
		rows_w[i] = row_map[row] - 1;
	}
	mesh->row_kinds.resize_uninitialized(used_rows.size());
	mesh->row_data.resize_uninitialized(used_rows.size() * source.data_size);
	int32_t *kinds_w = mesh->row_kinds.ptrw();
	float *data_w = mesh->row_data.ptrw();
	for (uint32_t i = 0; i < used_rows.size(); i++) {
		const int32_t row = used_rows[i];
		kinds_w[i] = row >= row_count ? p_parts.cut_kinds[row - row_count] : source.row_kinds[row];
		if (data_bytes > 0) {
			memcpy(data_w + i * source.data_size, row >= row_count ? p_parts.cut_data : source.row_data.ptr() + row * source.data_size, data_bytes);
		}
	}
	return mesh;
}

void ClosedMesh::_copy_from(const ClosedMesh &p_other) {
	vertices = p_other.vertices;
	triangles = p_other.triangles;
	rows = p_other.rows;
	row_kinds = p_other.row_kinds;
	row_data = p_other.row_data;
	data_size = p_other.data_size;
	snap_distance = p_other.snap_distance;
	min_volume = p_other.min_volume;
	fallback_cut_count = p_other.fallback_cut_count;
}

// Takes a kind and data for each triangle, and keeps equal ones once.
void ClosedMesh::_set_rows(const int32_t *p_kinds, const float *p_data, int p_data_size) {
	const uint32_t count = triangles.size() / 3;
	const size_t data_bytes = sizeof(float) * p_data_size;
	uint32_t capacity = 16;
	while (capacity < count * 2) {
		capacity *= 2;
	}
	LocalVector<int32_t> slots; // The number of a row, plus one.
	slots.resize_initialized(capacity);
	LocalVector<uint32_t> first_of; // The first triangle with each row.
	Vector<int32_t> new_rows;
	new_rows.resize_uninitialized(count);
	int32_t *rows_w = new_rows.ptrw();
	for (uint32_t t = 0; t < count; t++) {
		uint32_t hash = hash_murmur3_one_32(p_kinds[t]);
		if (data_bytes > 0) {
			hash = hash_murmur3_buffer(p_data + t * p_data_size, data_bytes, hash);
		}
		uint32_t slot = hash_fmix32(hash) & (capacity - 1);
		while (slots[slot] != 0) {
			const uint32_t other = first_of[slots[slot] - 1];
			if (p_kinds[other] == p_kinds[t] && (data_bytes == 0 || memcmp(p_data + other * p_data_size, p_data + t * p_data_size, data_bytes) == 0)) {
				break;
			}
			slot = (slot + 1) & (capacity - 1);
		}
		if (slots[slot] == 0) {
			first_of.push_back(t);
			slots[slot] = first_of.size();
		}
		rows_w[t] = slots[slot] - 1;
	}
	Vector<int32_t> new_kinds;
	Vector<float> new_data;
	new_kinds.resize_uninitialized(first_of.size());
	new_data.resize_uninitialized(first_of.size() * p_data_size);
	int32_t *kinds_w = new_kinds.ptrw();
	float *data_w = new_data.ptrw();
	for (uint32_t i = 0; i < first_of.size(); i++) {
		kinds_w[i] = p_kinds[first_of[i]];
		if (data_bytes > 0) {
			memcpy(data_w + i * p_data_size, p_data + first_of[i] * p_data_size, data_bytes);
		}
	}
	rows = new_rows;
	row_kinds = new_kinds;
	row_data = new_data;
	data_size = p_data_size;
}

Ref<ClosedMesh> ClosedMesh::create_from_arrays(const PackedVector3Array &p_vertices, const PackedInt32Array &p_triangles, const PackedInt32Array &p_kinds, const PackedFloat32Array &p_data) {
	ERR_FAIL_COND_V_MSG(p_triangles.is_empty() || p_triangles.size() % 3 != 0, Ref<ClosedMesh>(), vformat("Cannot make a ClosedMesh of %d indices: there have to be three for each triangle.", p_triangles.size()));
	const uint32_t count = p_triangles.size() / 3;
	ERR_FAIL_COND_V_MSG(!p_kinds.is_empty() && p_kinds.size() != count, Ref<ClosedMesh>(), vformat("Cannot make a ClosedMesh of %d triangles and %d kinds: there has to be one for each triangle, or none.", count, p_kinds.size()));
	ERR_FAIL_COND_V_MSG(p_data.size() % count != 0, Ref<ClosedMesh>(), vformat("Cannot make a ClosedMesh of %d triangles and %d floats of data: there have to be as many for each triangle.", count, p_data.size()));
	const String flaw = _find_flaw(p_vertices.size(), p_triangles.ptr(), count);
	ERR_FAIL_COND_V_MSG(!flaw.is_empty(), Ref<ClosedMesh>(), "The triangles do not make a closed mesh: " + flaw);

	LocalVector<Vec3d> points;
	points.reserve(p_vertices.size());
	for (int64_t i = 0; i < p_vertices.size(); i++) {
		ERR_FAIL_COND_V_MSG(!p_vertices[i].is_finite(), Ref<ClosedMesh>(), vformat("Cannot make a ClosedMesh: vertex %d is not finite.", i));
		points.push_back(_to_vec3d(p_vertices[i]));
	}
	Ref<ClosedMesh> empty;
	empty.instantiate();
	empty->row_kinds.push_back(0);
	Parts parts;
	parts.source = empty.ptr();
	parts.vertices = points.ptr();
	parts.vertex_count = points.size();
	parts.triangles = p_triangles;
	parts.rows.resize_initialized(count);
	Ref<ClosedMesh> mesh = _build(parts);
	ERR_FAIL_COND_V_MSG(!(mesh->get_volume() > 0.0), Ref<ClosedMesh>(), "Cannot make a ClosedMesh: the triangles enclose no volume, or face inwards. They have to be counter-clockwise as seen from outside.");
	if (!p_kinds.is_empty() || !p_data.is_empty()) {
		PackedInt32Array kinds = p_kinds;
		if (kinds.is_empty()) {
			kinds.resize_initialized(count);
		}
		mesh->_set_rows(kinds.ptr(), p_data.ptr(), p_data.size() / count);
	}
	return mesh;
}

Ref<ClosedMesh> ClosedMesh::_create_shape(const LocalVector<Vec3d> &p_vertices, const LocalVector<int32_t> &p_triangles, int p_kind, const PackedFloat32Array &p_data) {
	Ref<ClosedMesh> carried;
	carried.instantiate();
	carried->row_kinds.push_back(p_kind);
	carried->row_data = p_data;
	carried->data_size = p_data.size();
	Parts parts;
	parts.source = carried.ptr();
	parts.vertices = p_vertices.ptr();
	parts.vertex_count = p_vertices.size();
	parts.triangles = p_triangles;
	parts.rows.resize_initialized(p_triangles.size() / 3);
	return _build(parts);
}

static void _add_quad(LocalVector<int32_t> &r_triangles, int32_t p_a, int32_t p_b, int32_t p_c, int32_t p_d) {
	for (int32_t id : { p_a, p_b, p_c, p_a, p_c, p_d }) {
		r_triangles.push_back(id);
	}
}

Ref<ClosedMesh> ClosedMesh::create_box(const Vector3 &p_size, int p_kind, const PackedFloat32Array &p_data) {
	ERR_FAIL_COND_V_MSG(!(p_size.x > 0 && p_size.y > 0 && p_size.z > 0) || !p_size.is_finite(), Ref<ClosedMesh>(), "The size of a box has to be above zero.");
	const Vec3d h = _to_vec3d(p_size) * 0.5;
	LocalVector<Vec3d> box_vertices;
	for (int i = 0; i < 8; i++) {
		box_vertices.push_back({ i & 1 ? h.x : -h.x, i & 2 ? h.y : -h.y, i & 4 ? h.z : -h.z });
	}
	LocalVector<int32_t> box_triangles;
	_add_quad(box_triangles, 0, 4, 6, 2);
	_add_quad(box_triangles, 1, 3, 7, 5);
	_add_quad(box_triangles, 0, 1, 5, 4);
	_add_quad(box_triangles, 2, 6, 7, 3);
	_add_quad(box_triangles, 0, 2, 3, 1);
	_add_quad(box_triangles, 4, 5, 7, 6);
	return _create_shape(box_vertices, box_triangles, p_kind, p_data);
}

Ref<ClosedMesh> ClosedMesh::create_ellipsoid(const Vector3 &p_size, int p_segments, int p_rings, int p_kind, const PackedFloat32Array &p_data) {
	ERR_FAIL_COND_V_MSG(!(p_size.x > 0 && p_size.y > 0 && p_size.z > 0) || !p_size.is_finite(), Ref<ClosedMesh>(), "The size of an ellipsoid has to be above zero.");
	ERR_FAIL_COND_V_MSG(p_segments < 3 || p_rings < 2 || int64_t(p_segments) * p_rings > (1 << 24), Ref<ClosedMesh>(), "An ellipsoid needs at least 3 segments and 2 rings.");
	const Vec3d r = _to_vec3d(p_size) * 0.5;
	LocalVector<Vec3d> ball_vertices;
	ball_vertices.push_back({ 0.0, r.y, 0.0 });
	for (int ring = 1; ring < p_rings; ring++) {
		const double theta = Math::PI * ring / p_rings;
		for (int segment = 0; segment < p_segments; segment++) {
			const double phi = Math::TAU * segment / p_segments;
			ball_vertices.push_back({ r.x * Math::sin(theta) * Math::cos(phi), r.y * Math::cos(theta), r.z * Math::sin(theta) * Math::sin(phi) });
		}
	}
	const int32_t bottom = ball_vertices.size();
	ball_vertices.push_back({ 0.0, -r.y, 0.0 });
	LocalVector<int32_t> ball_triangles;
	for (int segment = 0; segment < p_segments; segment++) {
		const int next = (segment + 1) % p_segments;
		for (int32_t id : { 0, 1 + next, 1 + segment }) {
			ball_triangles.push_back(id);
		}
		for (int ring = 0; ring < p_rings - 2; ring++) {
			const int32_t a = 1 + ring * p_segments;
			const int32_t b = a + p_segments;
			_add_quad(ball_triangles, a + segment, a + next, b + next, b + segment);
		}
		const int32_t last = 1 + (p_rings - 2) * p_segments;
		for (int32_t id : { last + segment, last + next, bottom }) {
			ball_triangles.push_back(id);
		}
	}
	Ref<ClosedMesh> mesh = _create_shape(ball_vertices, ball_triangles, p_kind, p_data);
	// Flat faces lie inside the curved surface, so scale up to its volume.
	const double factor = Math::pow(4.0 / 3.0 * Math::PI * r.x * r.y * r.z / mesh->get_volume(), 1.0 / 3.0);
	for (Vec3d &v : mesh->vertices.write) {
		v = v * factor;
	}
	return mesh;
}

Ref<ClosedMesh> ClosedMesh::create_cylinder(double p_diameter, double p_height, int p_segments, int p_kind, const PackedFloat32Array &p_data) {
	ERR_FAIL_COND_V_MSG(!(p_diameter > 0.0 && p_height > 0.0) || !Math::is_finite(p_diameter) || !Math::is_finite(p_height), Ref<ClosedMesh>(), "The diameter and height of a cylinder have to be above zero.");
	ERR_FAIL_COND_V_MSG(p_segments < 3 || p_segments > (1 << 24), Ref<ClosedMesh>(), "A cylinder needs at least 3 segments.");
	// Wider than the circle by as much as gives the prism its area. The height
	// is exact.
	const double r = p_diameter * 0.5 * Math::sqrt(Math::TAU / (p_segments * Math::sin(Math::TAU / p_segments)));
	const double h = p_height * 0.5;
	LocalVector<Vec3d> prism_vertices;
	for (double y : { -h, h }) {
		for (int segment = 0; segment < p_segments; segment++) {
			const double phi = Math::TAU * segment / p_segments;
			prism_vertices.push_back({ r * Math::cos(phi), y, r * Math::sin(phi) });
		}
	}
	LocalVector<int32_t> prism_triangles;
	const int32_t n = p_segments;
	for (int32_t segment = 0; segment < n; segment++) {
		const int32_t next = (segment + 1) % n;
		_add_quad(prism_triangles, segment, n + segment, n + next, next);
	}
	// The ends are triangulated in strips, whose triangles are less thin than
	// those of a fan.
	int32_t low = 0;
	int32_t high = n - 1;
	for (bool from_low = true; low + 1 < high; from_low = !from_low) {
		const int32_t middle = from_low ? low + 1 : high - 1;
		for (int32_t id : { low, middle, high, n + low, n + high, n + middle }) {
			prism_triangles.push_back(id);
		}
		(from_low ? low : high) = middle;
	}
	return _create_shape(prism_vertices, prism_triangles, p_kind, p_data);
}

PackedByteArray ClosedMesh::to_bytes() const {
	PackedByteArray bytes;
	const int64_t size = BYTES_HEADER + int64_t(vertices.size()) * 24 + (int64_t(triangles.size()) + rows.size() + row_kinds.size() + row_data.size()) * 4;
	ERR_FAIL_COND_V(bytes.resize_uninitialized(size) != OK, PackedByteArray());
	uint8_t *w = bytes.ptrw();
	for (uint32_t value : { BYTES_MAGIC, BYTES_VERSION, uint32_t(vertices.size()), uint32_t(rows.size()), uint32_t(row_kinds.size()), uint32_t(data_size) }) {
		w += encode_uint32(value, w);
	}
	w += encode_double(snap_distance, w);
	w += encode_double(min_volume, w);
	for (const Vec3d &v : vertices) {
		w += encode_double(v.x, w);
		w += encode_double(v.y, w);
		w += encode_double(v.z, w);
	}
	for (const Vector<int32_t> *numbers : { &triangles, &rows, &row_kinds }) {
		for (int32_t value : *numbers) {
			w += encode_uint32(value, w);
		}
	}
	for (float value : row_data) {
		w += encode_float(value, w);
	}
	return bytes;
}

Ref<ClosedMesh> ClosedMesh::from_bytes(const PackedByteArray &p_bytes) {
	const uint8_t *r = p_bytes.ptr();
	ERR_FAIL_COND_V_MSG(p_bytes.size() < BYTES_HEADER || decode_uint32(r) != BYTES_MAGIC, Ref<ClosedMesh>(), "These bytes are not a ClosedMesh.");
	ERR_FAIL_COND_V_MSG(decode_uint32(r + 4) != BYTES_VERSION, Ref<ClosedMesh>(), vformat("These bytes are a ClosedMesh of version %d, and this engine reads version %d.", decode_uint32(r + 4), BYTES_VERSION));
	const uint64_t vertex_count = decode_uint32(r + 8);
	const uint64_t triangle_count = decode_uint32(r + 12);
	const uint64_t row_count = decode_uint32(r + 16);
	const uint64_t floats = decode_uint32(r + 20);
	// Compare the parts first, so that the products cannot overflow.
	const uint64_t limit = p_bytes.size();
	const bool fits = vertex_count <= limit && triangle_count <= limit && row_count <= limit && floats <= limit && row_count * floats <= limit;
	ERR_FAIL_COND_V_MSG(!fits || BYTES_HEADER + vertex_count * 24 + (triangle_count * 4 + row_count + row_count * floats) * 4 != limit, Ref<ClosedMesh>(), "These bytes are a ClosedMesh cut short or damaged.");

	Ref<ClosedMesh> mesh;
	mesh.instantiate();
	mesh->data_size = floats;
	mesh->snap_distance = decode_double(r + 24);
	mesh->min_volume = decode_double(r + 32);
	r += BYTES_HEADER;
	bool valid = mesh->snap_distance >= 0.0 && Math::is_finite(mesh->snap_distance) && mesh->min_volume >= 0.0 && Math::is_finite(mesh->min_volume);
	mesh->vertices.resize_uninitialized(vertex_count);
	for (Vec3d &v : mesh->vertices.write) {
		v = { decode_double(r), decode_double(r + 8), decode_double(r + 16) };
		valid = valid && v.is_finite();
		r += 24;
	}
	mesh->triangles.resize_uninitialized(triangle_count * 3);
	mesh->rows.resize_uninitialized(triangle_count);
	mesh->row_kinds.resize_uninitialized(row_count);
	for (Vector<int32_t> *numbers : { &mesh->triangles, &mesh->rows, &mesh->row_kinds }) {
		for (int32_t &value : numbers->write) {
			value = int32_t(decode_uint32(r));
			r += 4;
		}
	}
	mesh->row_data.resize_uninitialized(row_count * floats);
	for (float &value : mesh->row_data.write) {
		value = decode_float(r);
		r += 4;
	}
	// Rows are numbered in the order they are first used.
	int32_t used = 0;
	for (int32_t row : mesh->rows) {
		valid = valid && row >= 0 && row <= used;
		used += row == used ? 1 : 0;
	}
	valid = valid && uint64_t(used) == row_count && triangle_count > 0;
	ERR_FAIL_COND_V_MSG(!valid || !_find_flaw(vertex_count, mesh->triangles.ptr(), triangle_count).is_empty(), Ref<ClosedMesh>(), "These bytes are a damaged ClosedMesh.");
	return mesh;
}

Ref<ClosedMesh> ClosedMesh::copy() const {
	Ref<ClosedMesh> mesh;
	mesh.instantiate();
	mesh->_copy_from(*this);
	return mesh;
}

void ClosedMesh::set_snap_distance(double p_distance) {
	ERR_FAIL_COND(!(p_distance >= 0.0) || !Math::is_finite(p_distance));
	snap_distance = p_distance;
}

double ClosedMesh::get_snap_distance() const {
	return snap_distance;
}

void ClosedMesh::set_min_volume(double p_volume) {
	ERR_FAIL_COND(!(p_volume >= 0.0) || !Math::is_finite(p_volume));
	min_volume = p_volume;
}

double ClosedMesh::get_min_volume() const {
	return min_volume;
}

TypedArray<ClosedMesh> ClosedMesh::split(const Plane &p_plane, int p_cut_kind, const PackedFloat32Array &p_cut_data) const {
	TypedArray<ClosedMesh> halves;
	halves.resize(2);
	ERR_FAIL_COND_V_MSG(!p_cut_data.is_empty() && p_cut_data.size() != data_size, halves, vformat("The triangles of this mesh carry %d floats, and the cut was given %d.", data_size, p_cut_data.size()));
	const Vec3d normal = _to_vec3d(p_plane.normal);
	const double length = normal.length();
	ERR_FAIL_COND_V_MSG(!(length > 0.0) || !Math::is_finite(length) || !Math::is_finite(p_plane.d), halves, "Cannot split by a plane without a normal.");
	if (triangles.is_empty()) {
		return halves;
	}

	PlaneSplitter splitter;
	splitter.vertices = vertices.ptr();
	splitter.vertex_count = vertices.size();
	splitter.triangles = triangles.ptr();
	splitter.triangle_count = rows.size();
	splitter.rows = rows.ptr();
	// The normal of a Plane is a unit vector in single precision only.
	splitter.normal = normal * (1.0 / length);
	splitter.offset = p_plane.d / length;
	splitter.snap = snap_distance;
	const PlaneSplitter::Side side = splitter.classify();
	if (side != PlaneSplitter::SIDE_BOTH) {
		halves[side == PlaneSplitter::SIDE_BELOW ? 0 : 1] = copy();
		return halves;
	}

	PackedFloat32Array cut_data = p_cut_data;
	if (cut_data.is_empty()) {
		cut_data.resize_initialized(data_size);
	}
	Parts parts;
	parts.source = this;
	parts.cut_kinds.push_back(p_cut_kind);
	parts.cut_data = cut_data.ptr();
	Ref<ClosedMesh> made[2];
	if (splitter.divide(true) || splitter.divide(false)) {
		parts.vertices = splitter.vertices;
		parts.vertex_count = splitter.vertex_count;
		parts.points = splitter.points.ptr();
		parts.point_count = splitter.points.size();
		for (int i = 0; i < 2; i++) {
			PlaneSplitter::Half &half = i == 0 ? splitter.below : splitter.above;
			if (half.rows.is_empty()) {
				continue;
			}
			SWAP(parts.triangles, half.triangles);
			SWAP(parts.rows, half.rows);
			made[i] = _build(parts);
		}
	} else {
		ERR_FAIL_COND_V_MSG(!_split_with_manifold(splitter, parts, made), halves, "This mesh cannot be split by this plane.");
	}
	for (int i = 0; i < 2; i++) {
		if (made[i].is_valid() && made[i]->get_volume() >= min_volume) {
			halves[i] = made[i];
		}
	}
	return halves;
}

// The way of the cuts the splitter cannot do. It is several times slower.
bool ClosedMesh::_split_with_manifold(const PlaneSplitter &p_splitter, const Parts &p_cut, Ref<ClosedMesh> r_halves[2]) const {
	const Vec3d &normal = p_splitter.normal;
	// Manifold takes a vertex close to the plane as off it, and leaves slivers.
	LocalVector<Vec3d> snapped;
	snapped.reserve(vertices.size());
	Vec3d center = { 0.0, 0.0, 0.0 };
	for (int32_t i = 0; i < p_splitter.vertex_count; i++) {
		Vec3d v = vertices[i];
		if (p_splitter.is_on_plane(i)) {
			v = v - normal * (normal.dot(v) - p_splitter.offset);
		}
		snapped.push_back(v);
		center = center + v * (1.0 / p_splitter.vertex_count);
	}
	double radius = 0.0;
	for (const Vec3d &v : snapped) {
		radius = MAX(radius, (v - center).length());
	}

	// A box standing on the plane, holding all that is above it.
	const Vec3d u = normal.perpendicular() * (radius * 2.0);
	const Vec3d w = normal.cross(u);
	const Vec3d base = center - normal * (normal.dot(center) - p_splitter.offset);
	LocalVector<Vec3d> box_vertices;
	for (int i = 0; i < 8; i++) {
		box_vertices.push_back(base + u * (i & 1 ? 1.0 : -1.0) + w * (i & 2 ? 1.0 : -1.0) + normal * (i & 4 ? radius * 4.0 : 0.0));
	}
	const Ref<ClosedMesh> box = create_box(Vector3(1, 1, 1));
	LocalVector<int32_t> box_rows;
	box_rows.resize_initialized(box->rows.size());

	Parts cut;
	cut.vertices = snapped.ptr();
	cut.cut_kinds = p_cut.cut_kinds;
	cut.cut_data = p_cut.cut_data;
	if (!_divide_with_manifold(cut, box_vertices, box->triangles, box_rows, r_halves)) {
		return false;
	}
	for (int i = 0; i < 2; i++) {
		if (r_halves[i].is_valid()) {
			r_halves[i]->fallback_cut_count++;
		}
	}
	return true;
}

bool ClosedMesh::_divide_with_manifold(const Parts &p_cut, const LocalVector<Vec3d> &p_cutter_vertices, const Vector<int32_t> &p_cutter_triangles, const LocalVector<int32_t> &p_cutter_rows, Ref<ClosedMesh> r_halves[2]) const {
	const manifold::MeshGL64 mesh = _to_manifold(p_cut.vertices, vertices.size(), triangles.ptr(), rows.ptr(), rows.size());
	const uint32_t mesh_id = mesh.runOriginalID[0];
	const manifold::Manifold solid(mesh);
	const manifold::Manifold cutter(_to_manifold(p_cutter_vertices.ptr(), p_cutter_vertices.size(), p_cutter_triangles.ptr(), p_cutter_rows.ptr(), p_cutter_rows.size()));
	if (solid.Status() != manifold::Manifold::Error::NoError || cutter.Status() != manifold::Manifold::Error::NoError) {
		return false;
	}
	const std::pair<manifold::Manifold, manifold::Manifold> split = solid.Split(cutter);
	for (int i = 0; i < 2; i++) {
		const manifold::Manifold &half = i == 0 ? split.second : split.first;
		if (half.Status() != manifold::Manifold::Error::NoError) {
			return false;
		}
		if (half.IsEmpty()) {
			continue;
		}
		const manifold::MeshGL64 out = half.GetMeshGL64();
		const LocalVector<Vec3d> out_vertices = _get_manifold_vertices(out);
		Parts parts;
		parts.source = this;
		parts.cut_kinds = p_cut.cut_kinds;
		parts.cut_data = p_cut.cut_data;
		parts.vertices = out_vertices.ptr();
		parts.vertex_count = out_vertices.size();
		for (uint64_t id : out.triVerts) {
			parts.triangles.push_back(id);
		}
		for (size_t run = 0; run < out.runOriginalID.size(); run++) {
			for (uint64_t t = out.runIndex[run] / 3; t < out.runIndex[run + 1] / 3; t++) {
				const int32_t row = out.faceID[t];
				parts.rows.push_back(out.runOriginalID[run] == mesh_id ? row : PlaneSplitter::CUT_ROW - row);
			}
		}
		if (!_find_flaw(parts.vertex_count, parts.triangles.ptr(), parts.rows.size()).is_empty()) {
			return false;
		}
		r_halves[i] = _build(parts);
	}
	return true;
}

// Moves points closer than `p_snap` to the triangles onto them: to a vertex if one
// is that close, else to an edge, else to a face. Two surfaces that nearly
// coincide would otherwise enclose slivers between them.
static void _snap_to_triangles(LocalVector<Vec3d> &r_points, const LocalVector<Vec3d> &p_vertices, const Vector<int32_t> &p_triangles, double p_snap) {
	struct Entry {
		double x;
		uint32_t id;
		bool operator<(const Entry &p_other) const { return x < p_other.x || (x == p_other.x && id < p_other.id); }
	};
	struct Target {
		Vec3d place;
		double distance = Math::INF;
		int rank = 3;
	};
	LocalVector<Entry> order;
	order.reserve(r_points.size());
	for (uint32_t i = 0; i < r_points.size(); i++) {
		order.push_back({ r_points[i].x, i });
	}
	order.sort();
	LocalVector<Target> targets;
	targets.resize(r_points.size());

	for (int64_t t = 0; t < p_triangles.size(); t += 3) {
		const Vec3d corners[3] = { p_vertices[p_triangles[t]], p_vertices[p_triangles[t + 1]], p_vertices[p_triangles[t + 2]] };
		const Vec3d &a = corners[0];
		const Vec3d &b = corners[1];
		const Vec3d &c = corners[2];
		const Vec3d low = { MIN(a.x, MIN(b.x, c.x)) - p_snap, MIN(a.y, MIN(b.y, c.y)) - p_snap, MIN(a.z, MIN(b.z, c.z)) - p_snap };
		const Vec3d high = { MAX(a.x, MAX(b.x, c.x)) + p_snap, MAX(a.y, MAX(b.y, c.y)) + p_snap, MAX(a.z, MAX(b.z, c.z)) + p_snap };
		const Vec3d normal = (b - a).cross(c - a).normalized();
		uint32_t first = 0;
		uint32_t end = order.size();
		while (first < end) {
			const uint32_t middle = (first + end) / 2;
			if (order[middle].x < low.x) {
				first = middle + 1;
			} else {
				end = middle;
			}
		}
		for (uint32_t i = first; i < order.size() && order[i].x <= high.x; i++) {
			const Vec3d &p = r_points[order[i].id];
			if (p.y < low.y || p.y > high.y || p.z < low.z || p.z > high.z) {
				continue;
			}
			const double height = normal.dot(p - a);
			if (Math::abs(height) > p_snap) {
				continue;
			}
			Target &target = targets[order[i].id];
			const auto offer = [&](const Vec3d &p_place, int p_rank) {
				const double distance = (p_place - p).length();
				if (distance <= p_snap && (p_rank < target.rank || (p_rank == target.rank && distance < target.distance))) {
					target.place = p_place;
					target.distance = distance;
					target.rank = p_rank;
				}
			};
			bool within = true;
			for (int k = 0; k < 3; k++) {
				const Vec3d &from = corners[k];
				const Vec3d edge = corners[(k + 1) % 3] - from;
				offer(from, 0);
				const double along = edge.dot(p - from);
				if (along > 0.0 && along < edge.length_squared()) {
					offer(from + edge * (along / edge.length_squared()), 1);
				}
				within = within && normal.dot(edge.cross(p - from)) > 0.0;
			}
			if (within) {
				offer(p - normal * height, 2);
			}
		}
	}
	for (uint32_t i = 0; i < r_points.size(); i++) {
		if (targets[i].rank < 3) {
			r_points[i] = targets[i].place;
		}
	}
}

TypedArray<ClosedMesh> ClosedMesh::split_by_mesh(const Ref<ClosedMesh> &p_cutter, int p_cut_kind, const PackedFloat32Array &p_cut_data) const {
	TypedArray<ClosedMesh> halves;
	halves.resize(2);
	ERR_FAIL_COND_V_MSG(p_cutter.is_null(), halves, "A ClosedMesh can be split by another one only.");
	ERR_FAIL_COND_V_MSG(!p_cut_data.is_empty() && p_cut_data.size() != data_size, halves, vformat("The triangles of this mesh carry %d floats, and the cut was given %d.", data_size, p_cut_data.size()));
	if (triangles.is_empty()) {
		return halves;
	}
	if (p_cutter->triangles.is_empty() || !get_aabb().intersects_inclusive(p_cutter->get_aabb())) {
		halves[0] = copy();
		return halves;
	}

	PackedFloat32Array cut_data = p_cut_data;
	if (cut_data.is_empty()) {
		cut_data.resize_initialized(data_size);
	}
	Parts parts;
	parts.cut_data = cut_data.ptr();
	// The cutter's data is of no use here, so rows that differ by it alone are one.
	HashMap<int32_t, int32_t> places;
	LocalVector<int32_t> place_of;
	for (int32_t kind : p_cutter->row_kinds) {
		HashMap<int32_t, int32_t>::Iterator place = places.find(kind);
		if (!place) {
			place = places.insert(kind, parts.cut_kinds.size());
			parts.cut_kinds.push_back(int32_t(uint32_t(p_cut_kind) + uint32_t(kind)));
		}
		place_of.push_back(place->value);
	}
	LocalVector<int32_t> cutter_rows;
	cutter_rows.reserve(p_cutter->rows.size());
	for (int32_t row : p_cutter->rows) {
		cutter_rows.push_back(place_of[row]);
	}
	// Snapping can push a vertex over the edge of a thin triangle, and Manifold may
	// lose a part of a mesh that overlaps itself. It shows in the volumes, which
	// then differ by more than moving the surface that far can explain, and the cut
	// is made without snapping.
	const double volume = get_volume();
	const double max_error = snap_distance * get_surface_area() + volume * 1e-9;
	double error = Math::INF;
	Ref<ClosedMesh> made[2];
	for (const bool snap : { true, false }) {
		LocalVector<Vec3d> mesh_vertices(vertices.span());
		LocalVector<Vec3d> cutter_vertices(p_cutter->vertices.span());
		if (snap) {
			_snap_to_triangles(mesh_vertices, cutter_vertices, p_cutter->triangles, snap_distance);
			_snap_to_triangles(cutter_vertices, mesh_vertices, triangles, snap_distance);
		}
		parts.vertices = mesh_vertices.ptr();
		Ref<ClosedMesh> tried[2];
		if (!_divide_with_manifold(parts, cutter_vertices, p_cutter->triangles, cutter_rows, tried)) {
			continue;
		}
		double sum = 0.0;
		for (const Ref<ClosedMesh> &half : tried) {
			sum += half.is_valid() ? half->get_volume() : 0.0;
		}
		if (Math::abs(sum - volume) < error) {
			error = Math::abs(sum - volume);
			made[0] = tried[0];
			made[1] = tried[1];
		}
		if (error <= max_error) {
			break;
		}
	}
	ERR_FAIL_COND_V_MSG(error == Math::INF, halves, "This mesh cannot be split by this cutter.");
	for (int i = 0; i < 2; i++) {
		if (made[1 - i].is_null()) {
			// Not cut, so it stays exactly as it is.
			halves[i] = copy();
			return halves;
		}
	}
	for (int i = 0; i < 2; i++) {
		if (made[i]->get_volume() >= min_volume) {
			halves[i] = made[i];
		}
	}
	return halves;
}

// Says for each point whether it is inside, by the faces above it: each counts
// for one if it faces up, and against if down. Whether a face is above a point is
// put together from its edges, and both faces of an edge see it alike, so that a
// point right below an edge or a vertex is not counted twice or missed.
LocalVector<bool> ClosedMesh::_find_inside(const Vector<Vec3d> &p_points) const {
	LocalVector<bool> inside;
	inside.resize_initialized(p_points.size());
	if (triangles.is_empty()) {
		return inside;
	}
	Vec3d low = vertices[0];
	Vec3d high = vertices[0];
	for (const Vec3d &v : vertices) {
		low = { MIN(low.x, v.x), MIN(low.y, v.y), MIN(low.z, v.z) };
		high = { MAX(high.x, v.x), MAX(high.y, v.y), MAX(high.z, v.z) };
	}
	const Vec3d *v = vertices.ptr();
	const int32_t *corners = triangles.ptr();
	for (int64_t i = 0; i < p_points.size(); i++) {
		const Vec3d &p = p_points[i];
		if (p.x < low.x || p.y < low.y || p.z < low.z || p.x > high.x || p.y > high.y || p.z > high.z) {
			continue;
		}
		int winding = 0;
		for (int64_t t = 0; t < triangles.size(); t += 3) {
			int covers = 0;
			for (int k = 0; k < 3; k++) {
				const Vec3d &from = v[corners[t + k]];
				const Vec3d &to = v[corners[t + (k + 1) % 3]];
				const bool rising = from.x <= p.x;
				if (rising == (to.x <= p.x)) {
					continue;
				}
				// Always from the lower end, for the same number from both faces.
				const Vec3d &a = rising ? from : to;
				const Vec3d &b = rising ? to : from;
				if (a.z + (b.z - a.z) * ((p.x - a.x) / (b.x - a.x)) > p.z) {
					covers += rising ? 1 : -1;
				}
			}
			if (covers == 0) {
				continue;
			}
			const Vec3d &a = v[corners[t]];
			const Vec3d &b = v[corners[t + 1]];
			const Vec3d &c = v[corners[t + 2]];
			const Vec3d normal = (b - a).cross(c - a);
			// A face standing upright is above a point as far as it reaches.
			double height = MAX(a.y, MAX(b.y, c.y));
			if (normal.y != 0.0) {
				height = CLAMP(a.y - (normal.x * (p.x - a.x) + normal.z * (p.z - a.z)) / normal.y, MIN(a.y, MIN(b.y, c.y)), height);
			}
			if (height > p.y) {
				winding += covers;
			}
		}
		inside[i] = winding != 0;
	}
	return inside;
}

int ClosedMesh::get_fallback_cut_count() const {
	return fallback_cut_count;
}

// The triangle across each edge, three for each triangle.
LocalVector<int32_t> ClosedMesh::_find_neighbors() const {
	const uint32_t count = triangles.size();
	const int32_t *corners = triangles.ptr();
	EdgeMap edges;
	edges.reset(count);
	for (uint32_t i = 0; i < count; i++) {
		edges.insert(corners[i], corners[i % 3 == 2 ? i - 2 : i + 1], i / 3);
	}
	LocalVector<int32_t> neighbors;
	neighbors.reserve(count);
	for (uint32_t i = 0; i < count; i++) {
		neighbors.push_back(*edges.find(corners[i % 3 == 2 ? i - 2 : i + 1], corners[i]));
	}
	return neighbors;
}

// Numbers the surfaces that hang together by edges, in the order of their first
// triangles. Surfaces that only touch in a vertex are apart.
uint32_t ClosedMesh::_find_bodies(LocalVector<int32_t> &r_body_of) const {
	const LocalVector<int32_t> neighbors = _find_neighbors();
	const uint32_t count = rows.size();
	r_body_of.clear();
	r_body_of.resize_initialized(count);
	for (int32_t &body : r_body_of) {
		body = -1;
	}
	uint32_t bodies = 0;
	LocalVector<int32_t> open;
	for (uint32_t first = 0; first < count; first++) {
		if (r_body_of[first] != -1) {
			continue;
		}
		r_body_of[first] = bodies;
		open.push_back(first);
		while (!open.is_empty()) {
			const int32_t t = open[open.size() - 1];
			open.resize(open.size() - 1);
			for (int k = 0; k < 3; k++) {
				const int32_t neighbor = neighbors[t * 3 + k];
				if (r_body_of[neighbor] == -1) {
					r_body_of[neighbor] = bodies;
					open.push_back(neighbor);
				}
			}
		}
		bodies++;
	}
	return bodies;
}

TypedArray<ClosedMesh> ClosedMesh::separate() const {
	TypedArray<ClosedMesh> result;
	if (triangles.is_empty()) {
		return result;
	}
	LocalVector<int32_t> body_of;
	const uint32_t count = _find_bodies(body_of);
	if (count == 1) {
		result.push_back(copy());
		return result;
	}
	LocalVector<Parts> bodies;
	bodies.resize(count);
	for (Parts &parts : bodies) {
		parts.source = this;
		parts.vertices = vertices.ptr();
		parts.vertex_count = vertices.size();
	}
	const int32_t *corners = triangles.ptr();
	for (uint32_t t = 0; t < body_of.size(); t++) {
		Parts &parts = bodies[body_of[t]];
		for (int k = 0; k < 3; k++) {
			parts.triangles.push_back(corners[t * 3 + k]);
		}
		parts.rows.push_back(rows[t]);
	}

	// A surface facing inwards is a hollow, and belongs to the smallest body
	// round it.
	LocalVector<double> volumes;
	for (const Parts &parts : bodies) {
		double sixfold = 0.0;
		const Vec3d origin = vertices[parts.triangles[0]];
		for (uint32_t i = 0; i < parts.triangles.size(); i += 3) {
			sixfold += (vertices[parts.triangles[i]] - origin).dot((vertices[parts.triangles[i + 1]] - origin).cross(vertices[parts.triangles[i + 2]] - origin));
		}
		volumes.push_back(sixfold / 6.0);
	}
	for (uint32_t hollow = 0; hollow < count; hollow++) {
		if (volumes[hollow] >= 0.0) {
			continue;
		}
		const Vec3d inside = vertices[bodies[hollow].triangles[0]];
		int32_t owner = -1;
		for (uint32_t body = 0; body < count; body++) {
			if (volumes[body] < 0.0 || (owner != -1 && volumes[body] >= volumes[owner])) {
				continue;
			}
			// The solid angle the surface fills round the point: all of it from
			// inside, and none from outside.
			double angle = 0.0;
			const LocalVector<int32_t> &around = bodies[body].triangles;
			for (uint32_t i = 0; i < around.size(); i += 3) {
				const Vec3d a = vertices[around[i]] - inside;
				const Vec3d b = vertices[around[i + 1]] - inside;
				const Vec3d c = vertices[around[i + 2]] - inside;
				const double la = a.length();
				const double lb = b.length();
				const double lc = c.length();
				angle += 2.0 * Math::atan2(a.dot(b.cross(c)), la * lb * lc + a.dot(b) * lc + b.dot(c) * la + c.dot(a) * lb);
			}
			if (angle > Math::TAU) {
				owner = body;
			}
		}
		if (owner != -1) {
			for (int32_t id : bodies[hollow].triangles) {
				bodies[owner].triangles.push_back(id);
			}
			for (int32_t row : bodies[hollow].rows) {
				bodies[owner].rows.push_back(row);
			}
			bodies[hollow].rows.clear();
		}
	}
	for (const Parts &parts : bodies) {
		if (!parts.rows.is_empty()) {
			result.push_back(_build(parts));
		}
	}
	return result;
}

double ClosedMesh::get_volume() const {
	if (triangles.is_empty()) {
		return 0.0;
	}
	// From a point of the mesh, so that one far from the origin is as exact.
	const Vec3d *points = vertices.ptr();
	const int32_t *corners = triangles.ptr();
	const Vec3d origin = points[0];
	double sixfold = 0.0;
	for (int64_t i = 0; i < triangles.size(); i += 3) {
		sixfold += (points[corners[i]] - origin).dot((points[corners[i + 1]] - origin).cross(points[corners[i + 2]] - origin));
	}
	return sixfold / 6.0;
}

double ClosedMesh::get_surface_area() const {
	const Vec3d *points = vertices.ptr();
	const int32_t *corners = triangles.ptr();
	double doubled = 0.0;
	for (int64_t i = 0; i < triangles.size(); i += 3) {
		const Vec3d &a = points[corners[i]];
		doubled += (points[corners[i + 1]] - a).cross(points[corners[i + 2]] - a).length();
	}
	return doubled * 0.5;
}

Vec3d ClosedMesh::_get_centroid() const {
	if (triangles.is_empty()) {
		return { 0.0, 0.0, 0.0 };
	}
	const Vec3d *points = vertices.ptr();
	const int32_t *corners = triangles.ptr();
	const Vec3d origin = points[0];
	double sixfold = 0.0;
	Vec3d sum = { 0.0, 0.0, 0.0 };
	for (int64_t i = 0; i < triangles.size(); i += 3) {
		const Vec3d a = points[corners[i]] - origin;
		const Vec3d b = points[corners[i + 1]] - origin;
		const Vec3d c = points[corners[i + 2]] - origin;
		const double v = a.dot(b.cross(c));
		sixfold += v;
		sum = sum + (a + b + c) * v;
	}
	return sixfold != 0.0 ? origin + sum * (0.25 / sixfold) : origin;
}

Vector3 ClosedMesh::get_centroid() const {
	return _to_vector3(_get_centroid());
}

PackedFloat64Array ClosedMesh::get_second_moment(const Vector3 &p_origin) const {
	const Vec3d *points = vertices.ptr();
	const int32_t *corners = triangles.ptr();
	const Vec3d origin = _to_vec3d(p_origin);
	double sums[6] = {};
	for (int64_t i = 0; i < triangles.size(); i += 3) {
		const Vec3d a = points[corners[i]] - origin;
		const Vec3d b = points[corners[i + 1]] - origin;
		const Vec3d c = points[corners[i + 2]] - origin;
		// Over the tetrahedron from the origin to the triangle, the integral of
		// x_i x_j is a twentieth of its volume times the sum of p_i p_j over its
		// corners plus s_i s_j, where s is the sum of its corners.
		const Vec3d s = a + b + c;
		const double k = a.dot(b.cross(c)) / 120.0;
		sums[0] += k * (a.x * a.x + b.x * b.x + c.x * c.x + s.x * s.x);
		sums[1] += k * (a.y * a.y + b.y * b.y + c.y * c.y + s.y * s.y);
		sums[2] += k * (a.z * a.z + b.z * b.z + c.z * c.z + s.z * s.z);
		sums[3] += k * (a.x * a.y + b.x * b.y + c.x * c.y + s.x * s.y);
		sums[4] += k * (a.x * a.z + b.x * b.z + c.x * c.z + s.x * s.z);
		sums[5] += k * (a.y * a.z + b.y * b.z + c.y * c.z + s.y * s.z);
	}
	PackedFloat64Array moment;
	for (double sum : sums) {
		moment.push_back(sum);
	}
	return moment;
}

AABB ClosedMesh::get_aabb() const {
	if (vertices.is_empty()) {
		return AABB();
	}
	Vec3d low = vertices[0];
	Vec3d high = low;
	for (const Vec3d &v : vertices) {
		low = { MIN(low.x, v.x), MIN(low.y, v.y), MIN(low.z, v.z) };
		high = { MAX(high.x, v.x), MAX(high.y, v.y), MAX(high.z, v.z) };
	}
	return AABB(_to_vector3(low), _to_vector3(high - low));
}

double ClosedMesh::get_extent(const Vector3 &p_direction) const {
	if (vertices.is_empty()) {
		return 0.0;
	}
	const Vec3d direction = _to_vec3d(p_direction);
	double low = Math::INF;
	double high = -Math::INF;
	for (const Vec3d &v : vertices) {
		const double along = direction.dot(v);
		low = MIN(low, along);
		high = MAX(high, along);
	}
	return high - low;
}

void ClosedMesh::transform(const Transform3D &p_transform) {
	const Vec3d x = _to_vec3d(p_transform.basis.rows[0]);
	const Vec3d y = _to_vec3d(p_transform.basis.rows[1]);
	const Vec3d z = _to_vec3d(p_transform.basis.rows[2]);
	const Vec3d origin = _to_vec3d(p_transform.origin);
	const double determinant = x.dot(y.cross(z));
	ERR_FAIL_COND_MSG(determinant == 0.0 || !Math::is_finite(determinant) || !origin.is_finite(), "Cannot transform a ClosedMesh by a transform that flattens it.");
	for (Vec3d &v : vertices.write) {
		v = Vec3d{ x.dot(v), y.dot(v), z.dot(v) } + origin;
	}
	if (determinant < 0.0) {
		int32_t *corners = triangles.ptrw();
		for (int64_t i = 0; i < triangles.size(); i += 3) {
			SWAP(corners[i + 1], corners[i + 2]);
		}
	}
}

static bool _from_manifold(const manifold::Manifold &p_solid, LocalVector<Vec3d> &r_vertices, LocalVector<int32_t> &r_triangles, LocalVector<int32_t> &r_rows) {
	if (p_solid.Status() != manifold::Manifold::Error::NoError || p_solid.IsEmpty()) {
		return false;
	}
	const manifold::MeshGL64 mesh = p_solid.GetMeshGL64();
	r_vertices = _get_manifold_vertices(mesh);
	for (uint64_t id : mesh.triVerts) {
		r_triangles.push_back(id);
	}
	for (uint64_t row : mesh.faceID) {
		r_rows.push_back(row);
	}
	return true;
}

void ClosedMesh::refine(double p_length) {
	ERR_FAIL_COND_MSG(!(p_length > 0.0), "The length to refine a ClosedMesh to has to be above zero.");
	if (triangles.is_empty()) {
		return;
	}
	ERR_FAIL_COND_MSG(get_surface_area() / (p_length * p_length) > MAX_REFINED_TRIANGLES, vformat("Refining this ClosedMesh to a length of %f would make too many triangles.", p_length));
	const manifold::Manifold solid(_to_manifold(vertices.ptr(), vertices.size(), triangles.ptr(), rows.ptr(), rows.size()));
	LocalVector<Vec3d> new_vertices;
	Parts parts;
	ERR_FAIL_COND_MSG(!_from_manifold(solid.RefineToLength(p_length), new_vertices, parts.triangles, parts.rows), "This ClosedMesh cannot be refined.");
	parts.source = this;
	parts.vertices = new_vertices.ptr();
	parts.vertex_count = new_vertices.size();
	_copy_from(**_build(parts));
}

void ClosedMesh::simplify(double p_tolerance) {
	ERR_FAIL_COND_MSG(!(p_tolerance >= 0.0), "The tolerance to simplify a ClosedMesh to cannot be below zero.");
	if (triangles.is_empty()) {
		return;
	}
	const manifold::Manifold solid(_to_manifold(vertices.ptr(), vertices.size(), triangles.ptr(), rows.ptr(), rows.size()));
	LocalVector<Vec3d> new_vertices;
	Parts parts;
	ERR_FAIL_COND_MSG(!_from_manifold(solid.Simplify(p_tolerance), new_vertices, parts.triangles, parts.rows), "This ClosedMesh cannot be simplified that far.");
	parts.source = this;
	parts.vertices = new_vertices.ptr();
	parts.vertex_count = new_vertices.size();
	_copy_from(**_build(parts));
}

static manifold::Manifold _get_hull(const Vector<Vec3d> &p_vertices) {
	std::vector<manifold::vec3> points;
	points.reserve(p_vertices.size());
	for (const Vec3d &v : p_vertices) {
		points.push_back({ v.x, v.y, v.z });
	}
	return manifold::Manifold::Hull(points);
}

PackedVector3Array ClosedMesh::get_convex_hull() const {
	PackedVector3Array hull;
	if (!triangles.is_empty()) {
		for (const Vec3d &v : _get_manifold_vertices(_get_hull(vertices).GetMeshGL64())) {
			hull.push_back(_to_vector3(v));
		}
	}
	return hull;
}

bool ClosedMesh::is_convex(double p_tolerance) const {
	if (triangles.is_empty()) {
		return false;
	}
	// Most meshes that are not convex show it at an edge, which is quick to see.
	const LocalVector<int32_t> neighbors = _find_neighbors();
	const int32_t *corners = triangles.ptr();
	const Vec3d *points = vertices.ptr();
	for (uint32_t t = 0; t < neighbors.size() / 3; t++) {
		const Vec3d &a = points[corners[t * 3]];
		const Vec3d doubled = (points[corners[t * 3 + 1]] - a).cross(points[corners[t * 3 + 2]] - a);
		const Vec3d normal = doubled.normalized();
		for (int k = 0; k < 3; k++) {
			const int32_t *other = corners + neighbors[t * 3 + k] * 3;
			const Vec3d &b = points[other[0]];
			// The plane of a thin triangle is a poor one to measure from.
			if ((points[other[1]] - b).cross(points[other[2]] - b).length_squared() > doubled.length_squared()) {
				continue;
			}
			for (int i = 0; i < 3; i++) {
				if (normal.dot(points[other[i]] - a) > p_tolerance) {
					return false;
				}
			}
		}
	}
	// A surface that bends in by little at each edge can still do so by much
	// in all, and one of several bodies is not convex either.
	return _get_hull(vertices).Volume() - get_volume() <= p_tolerance * get_surface_area();
}

TypedArray<PackedVector3Array> ClosedMesh::convex_decompose(const Ref<MeshConvexDecompositionSettings> &p_settings) const {
	TypedArray<PackedVector3Array> result;
	ERR_FAIL_NULL_V_MSG(Mesh::convex_decomposition_function, result, "Convex decomposition needs the vhacd module, which this engine was built without.");
	if (triangles.is_empty()) {
		return result;
	}
	Ref<MeshConvexDecompositionSettings> settings = p_settings;
	if (settings.is_null()) {
		// The engine's own defaults never give more than one hull.
		settings.instantiate();
		settings->set_max_concavity(0.01);
		settings->set_max_convex_hulls(16);
	}
	const PackedVector3Array points = get_vertices();
	LocalVector<uint32_t> indices;
	indices.reserve(triangles.size());
	for (int32_t id : triangles) {
		indices.push_back(id);
	}
	static_assert(sizeof(Vector3) == sizeof(real_t) * 3);
	const Vector<Vector<Vector3>> hulls = Mesh::convex_decomposition_function(reinterpret_cast<const real_t *>(points.ptr()), points.size(), indices.ptr(), rows.size(), settings, nullptr);
	for (const Vector<Vector3> &hull : hulls) {
		result.push_back(hull);
	}
	return result;
}

int ClosedMesh::get_vertex_count() const {
	return vertices.size();
}

int ClosedMesh::get_triangle_count() const {
	return rows.size();
}

int ClosedMesh::get_triangle_data_size() const {
	return data_size;
}

void ClosedMesh::set_vertices(const PackedVector3Array &p_vertices) {
	ERR_FAIL_COND_MSG(p_vertices.size() != vertices.size(), vformat("This ClosedMesh has %d vertices, and was given %d.", vertices.size(), p_vertices.size()));
	for (const Vector3 &v : p_vertices) {
		ERR_FAIL_COND_MSG(!v.is_finite(), "The vertices of a ClosedMesh have to be finite.");
	}
	Vec3d *w = vertices.ptrw();
	for (int64_t i = 0; i < p_vertices.size(); i++) {
		w[i] = _to_vec3d(p_vertices[i]);
	}
}

PackedVector3Array ClosedMesh::get_vertices() const {
	PackedVector3Array result;
	result.resize_uninitialized(vertices.size());
	Vector3 *w = result.ptrw();
	for (int64_t i = 0; i < vertices.size(); i++) {
		w[i] = _to_vector3(vertices[i]);
	}
	return result;
}

PackedInt32Array ClosedMesh::get_triangles() const {
	return triangles;
}

void ClosedMesh::set_triangle_kinds(const PackedInt32Array &p_kinds) {
	ERR_FAIL_COND_MSG(p_kinds.size() != rows.size(), vformat("This ClosedMesh has %d triangles, and was given %d kinds.", rows.size(), p_kinds.size()));
	const PackedFloat32Array data = get_triangle_data();
	_set_rows(p_kinds.ptr(), data.ptr(), data_size);
}

PackedInt32Array ClosedMesh::get_triangle_kinds() const {
	PackedInt32Array result;
	result.resize_uninitialized(rows.size());
	int32_t *w = result.ptrw();
	for (int64_t i = 0; i < rows.size(); i++) {
		w[i] = row_kinds[rows[i]];
	}
	return result;
}

void ClosedMesh::set_triangle_data(const PackedFloat32Array &p_data) {
	if (rows.is_empty()) {
		return;
	}
	ERR_FAIL_COND_MSG(p_data.size() % rows.size() != 0, vformat("This ClosedMesh has %d triangles, and was given %d floats: there have to be as many for each triangle.", rows.size(), p_data.size()));
	const PackedInt32Array kinds = get_triangle_kinds();
	_set_rows(kinds.ptr(), p_data.ptr(), p_data.size() / rows.size());
}

PackedFloat32Array ClosedMesh::get_triangle_data() const {
	PackedFloat32Array result;
	result.resize_uninitialized(rows.size() * data_size);
	float *w = result.ptrw();
	for (int64_t i = 0; i < rows.size(); i++) {
		for (int k = 0; k < data_size; k++) {
			*w++ = row_data[rows[i] * data_size + k];
		}
	}
	return result;
}

PackedFloat64Array ClosedMesh::get_triangle_areas() const {
	PackedFloat64Array result;
	result.resize_uninitialized(rows.size());
	double *w = result.ptrw();
	for (int64_t i = 0; i < rows.size(); i++) {
		const Vec3d &a = vertices[triangles[i * 3]];
		w[i] = (vertices[triangles[i * 3 + 1]] - a).cross(vertices[triangles[i * 3 + 2]] - a).length() * 0.5;
	}
	return result;
}

PackedVector3Array ClosedMesh::get_triangle_normals() const {
	PackedVector3Array result;
	result.resize_uninitialized(rows.size());
	Vector3 *w = result.ptrw();
	for (int64_t i = 0; i < rows.size(); i++) {
		const Vec3d &a = vertices[triangles[i * 3]];
		w[i] = _to_vector3((vertices[triangles[i * 3 + 1]] - a).cross(vertices[triangles[i * 3 + 2]] - a).normalized());
	}
	return result;
}

Array ClosedMesh::get_render_arrays() const {
	PackedVector3Array points;
	PackedVector3Array normals;
	points.resize_uninitialized(triangles.size());
	normals.resize_uninitialized(triangles.size());
	Vector3 *points_w = points.ptrw();
	Vector3 *normals_w = normals.ptrw();
	const PackedVector3Array flat = get_triangle_normals();
	for (int64_t t = 0; t < rows.size(); t++) {
		// Front faces are clockwise in the engine.
		const int32_t corners[3] = { triangles[t * 3], triangles[t * 3 + 2], triangles[t * 3 + 1] };
		// A triangle of no area covers nothing, but its normal has to be one.
		const Vector3 normal = flat[t] == Vector3() ? Vector3(0, 1, 0) : flat[t];
		for (int k = 0; k < 3; k++) {
			points_w[t * 3 + k] = _to_vector3(vertices[corners[k]]);
			normals_w[t * 3 + k] = normal;
		}
	}
	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = points;
	arrays[Mesh::ARRAY_NORMAL] = normals;
	return arrays;
}

void ClosedMesh::_bind_methods() {
	ClassDB::bind_static_method("ClosedMesh", D_METHOD("create_from_arrays", "vertices", "triangles", "kinds", "data"), &ClosedMesh::create_from_arrays, DEFVAL(PackedInt32Array()), DEFVAL(PackedFloat32Array()));
	ClassDB::bind_static_method("ClosedMesh", D_METHOD("create_box", "size", "kind", "data"), &ClosedMesh::create_box, DEFVAL(0), DEFVAL(PackedFloat32Array()));
	ClassDB::bind_static_method("ClosedMesh", D_METHOD("create_ellipsoid", "size", "segments", "rings", "kind", "data"), &ClosedMesh::create_ellipsoid, DEFVAL(16), DEFVAL(10), DEFVAL(0), DEFVAL(PackedFloat32Array()));
	ClassDB::bind_static_method("ClosedMesh", D_METHOD("create_cylinder", "diameter", "height", "segments", "kind", "data"), &ClosedMesh::create_cylinder, DEFVAL(32), DEFVAL(0), DEFVAL(PackedFloat32Array()));
	ClassDB::bind_static_method("ClosedMesh", D_METHOD("from_bytes", "bytes"), &ClosedMesh::from_bytes);
	ClassDB::bind_method(D_METHOD("to_bytes"), &ClosedMesh::to_bytes);
	ClassDB::bind_method(D_METHOD("copy"), &ClosedMesh::copy);

	ClassDB::bind_method(D_METHOD("set_snap_distance", "distance"), &ClosedMesh::set_snap_distance);
	ClassDB::bind_method(D_METHOD("get_snap_distance"), &ClosedMesh::get_snap_distance);
	ClassDB::bind_method(D_METHOD("set_min_volume", "volume"), &ClosedMesh::set_min_volume);
	ClassDB::bind_method(D_METHOD("get_min_volume"), &ClosedMesh::get_min_volume);

	ClassDB::bind_method(D_METHOD("split", "plane", "cut_kind", "cut_data"), &ClosedMesh::split, DEFVAL(0), DEFVAL(PackedFloat32Array()));
	ClassDB::bind_method(D_METHOD("split_by_mesh", "cutter", "cut_kind", "cut_data"), &ClosedMesh::split_by_mesh, DEFVAL(0), DEFVAL(PackedFloat32Array()));
	ClassDB::bind_method(D_METHOD("separate"), &ClosedMesh::separate);
	ClassDB::bind_method(D_METHOD("get_fallback_cut_count"), &ClosedMesh::get_fallback_cut_count);

	ClassDB::bind_method(D_METHOD("get_volume"), &ClosedMesh::get_volume);
	ClassDB::bind_method(D_METHOD("get_surface_area"), &ClosedMesh::get_surface_area);
	ClassDB::bind_method(D_METHOD("get_centroid"), &ClosedMesh::get_centroid);
	ClassDB::bind_method(D_METHOD("get_second_moment", "origin"), &ClosedMesh::get_second_moment, DEFVAL(Vector3()));
	ClassDB::bind_method(D_METHOD("get_aabb"), &ClosedMesh::get_aabb);
	ClassDB::bind_method(D_METHOD("get_extent", "direction"), &ClosedMesh::get_extent);

	ClassDB::bind_method(D_METHOD("transform", "transform"), &ClosedMesh::transform);
	ClassDB::bind_method(D_METHOD("refine", "length"), &ClosedMesh::refine);
	ClassDB::bind_method(D_METHOD("simplify", "tolerance"), &ClosedMesh::simplify, DEFVAL(0.0));

	ClassDB::bind_method(D_METHOD("get_convex_hull"), &ClosedMesh::get_convex_hull);
	ClassDB::bind_method(D_METHOD("is_convex", "tolerance"), &ClosedMesh::is_convex, DEFVAL(1e-6));
	ClassDB::bind_method(D_METHOD("convex_decompose", "settings"), &ClosedMesh::convex_decompose, DEFVAL(Ref<MeshConvexDecompositionSettings>()));

	ClassDB::bind_method(D_METHOD("get_vertex_count"), &ClosedMesh::get_vertex_count);
	ClassDB::bind_method(D_METHOD("get_triangle_count"), &ClosedMesh::get_triangle_count);
	ClassDB::bind_method(D_METHOD("get_triangle_data_size"), &ClosedMesh::get_triangle_data_size);
	ClassDB::bind_method(D_METHOD("set_vertices", "vertices"), &ClosedMesh::set_vertices);
	ClassDB::bind_method(D_METHOD("get_vertices"), &ClosedMesh::get_vertices);
	ClassDB::bind_method(D_METHOD("get_triangles"), &ClosedMesh::get_triangles);
	ClassDB::bind_method(D_METHOD("set_triangle_kinds", "kinds"), &ClosedMesh::set_triangle_kinds);
	ClassDB::bind_method(D_METHOD("get_triangle_kinds"), &ClosedMesh::get_triangle_kinds);
	ClassDB::bind_method(D_METHOD("set_triangle_data", "data"), &ClosedMesh::set_triangle_data);
	ClassDB::bind_method(D_METHOD("get_triangle_data"), &ClosedMesh::get_triangle_data);
	ClassDB::bind_method(D_METHOD("get_triangle_areas"), &ClosedMesh::get_triangle_areas);
	ClassDB::bind_method(D_METHOD("get_triangle_normals"), &ClosedMesh::get_triangle_normals);
	ClassDB::bind_method(D_METHOD("get_render_arrays"), &ClosedMesh::get_render_arrays);

	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "snap_distance", PROPERTY_HINT_NONE, "suffix:m"), "set_snap_distance", "get_snap_distance");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "min_volume", PROPERTY_HINT_NONE, U"suffix:m\u00B3"), "set_min_volume", "get_min_volume");
}
