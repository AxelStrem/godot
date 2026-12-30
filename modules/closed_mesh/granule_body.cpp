/**************************************************************************/
/*  granule_body.cpp                                                      */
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

#include "granule_body.h"

#include "core/object/class_db.h"
#include "core/templates/hashfuncs.h"

using namespace ClosedMeshInternal;

// The first bytes of a body written by `to_bytes`, "GRNB", and the version of
// what follows. The last four are a hash of all before them.
static constexpr uint32_t BYTES_MAGIC = 0x424e5247;
// The first had no plates, and the third is only written for those with a profile.
static constexpr uint32_t BYTES_VERSION = 3;

static Vec3d _to_vec3d(const Vector3 &p_v) {
	return { p_v.x, p_v.y, p_v.z };
}

// Moves the surface to where the granules have it.
void GranuleBody::_pose() {
	GranuleLattice lattice;
	lattice.build(state);
	GranuleSkin skin;
	skin.bind(state, lattice, surface_points.ptr(), surface_points.size());
	LocalVector<GranuleSkin::Motion> motions;
	GranuleSkin::get_motions(state, lattice, motions);
	skin.pose(motions, surface_points.ptr(), mesh->vertices.ptrw());
	if (_has_profiles()) {
		const Vec3d side_z = plate_side.cross(plate_normal);
		Vec3d *vertices_w = mesh->vertices.ptrw();
		for (int64_t index = 0; index < mesh->vertices.size(); index++) {
			Vec3d &v = vertices_w[index];
			for (int i = 0; i < 2; i++) {
				if (i == 0 ? plate_floor == -Math::INF : plate_lid == Math::INF) {
					continue;
				}
				const double height = plate_normal.dot(v);
				const Vec3d seen = { plate_side.dot(v) - plate_shifts[0], i == 0 ? height - plate_floor : plate_lid - height, side_z.dot(v) - plate_shifts[1] };
				Vec3d out;
				const double distance = plate_profiles[i].get_distance(seen, 0.0, out);
				if (distance < 0.0) {
					v = v + (plate_side * out.x + plate_normal * (i == 0 ? out.y : -out.y) + side_z * out.z) * -distance;
				}
			}
		}
		return;
	}
	if (plate_floor == -Math::INF && plate_lid == Math::INF) {
		return;
	}
	for (Vec3d &v : mesh->vertices.write) {
		const double height = plate_normal.dot(v);
		v = v + plate_normal * (CLAMP(height, plate_floor, plate_lid) - height);
	}
}

void GranuleBody::_set_plates(double p_floor, double p_lid, const PlateProfile &p_floor_profile, const PlateProfile &p_lid_profile) {
	// Plates that have met leave nothing to be flattened to.
	const bool is_open = p_floor < p_lid;
	plate_normal = { 0.0, 1.0, 0.0 };
	plate_floor = is_open ? p_floor : -Math::INF;
	plate_lid = is_open ? p_lid : Math::INF;
	plate_profiles[0] = is_open ? p_floor_profile : PlateProfile();
	plate_profiles[1] = is_open ? p_lid_profile : PlateProfile();
	// Or a body that is read back would have a surface that is not quite the same.
	for (PlateProfile &profile : plate_profiles) {
		profile.clear_prepared();
	}
	plate_side = { 1.0, 0.0, 0.0 };
	plate_shifts[0] = 0.0;
	plate_shifts[1] = 0.0;
}

// Ties the mesh as it is to the granules as they are.
void GranuleBody::_tie_surface() {
	surface_points = mesh->vertices;
	GranuleLattice lattice;
	lattice.build(state);
	LocalVector<Matrix3d> deformations;
	lattice.get_deformations(state, deformations);
	state.bind_positions = state.positions;
	state.bind_inverses.resize_uninitialized(state.get_count());
	Matrix3f *inverses_w = state.bind_inverses.ptrw();
	for (int32_t i = 0; i < state.get_count(); i++) {
		inverses_w[i] = GranuleSkin::get_bind_inverse(deformations[i], state.rotations[i]);
	}
	_pose();
}

Ref<GranuleBody> GranuleBody::create(const Ref<ClosedMesh> &p_mesh, double p_spacing, const Ref<GranuleMaterial> &p_material) {
	ERR_FAIL_COND_V_MSG(p_mesh.is_null() || p_mesh->triangles.is_empty(), Ref<GranuleBody>(), "Cannot make a GranuleBody without a mesh.");
	ERR_FAIL_COND_V_MSG(p_material.is_null(), Ref<GranuleBody>(), "Cannot make a GranuleBody without a material.");
	ERR_FAIL_COND_V_MSG(!(p_spacing > 0.0) || !Math::is_finite(p_spacing), Ref<GranuleBody>(), "The spacing of granules has to be above zero.");
	Ref<GranuleBody> body;
	body.instantiate();
	const Vector<Vec3d> &vertices = p_mesh->vertices;
	const Vector<int32_t> &triangles = p_mesh->triangles;
	body->state.volume = p_mesh->get_volume();
	ERR_FAIL_COND_V_MSG(!(body->state.volume > 0.0), Ref<GranuleBody>(), "Cannot make a GranuleBody of a mesh without a volume.");
	ERR_FAIL_COND_V_MSG(!body->state.fill(vertices.ptr(), vertices.size(), triangles.ptr(), triangles.size() / 3, p_spacing), Ref<GranuleBody>(), vformat("Granules %f apart are too many for this mesh.", p_spacing));
	body->state.mass = body->state.volume * p_material->get_density();
	body->material = p_material;
	body->mesh = p_mesh->copy();
	body->surface_points = vertices;
	double longest = 0.0;
	for (int64_t i = 0; i < triangles.size(); i++) {
		longest = MAX(longest, (vertices[triangles[i]] - vertices[triangles[i % 3 == 2 ? i - 2 : i + 1]]).length_squared());
	}
	// With room for edges that settling has made longer.
	body->cut_refine_length = Math::sqrt(longest) * 1.5;
	return body;
}

PackedByteArray GranuleBody::to_bytes() const {
	ERR_FAIL_COND_V_MSG(!_is_ready(), PackedByteArray(), "This GranuleBody is empty. Make one with GranuleBody.create().");
	ByteWriter writer;
	writer.add_uint32(BYTES_MAGIC);
	writer.add_uint32(_has_profiles() ? BYTES_VERSION : 2);
	material->write(writer);
	writer.add_double(cut_refine_length);
	for (double value : { plate_normal.x, plate_normal.y, plate_normal.z, plate_floor, plate_lid }) {
		writer.add_double(value);
	}
	if (_has_profiles()) {
		for (double value : { plate_side.x, plate_side.y, plate_side.z, plate_shifts[0], plate_shifts[1] }) {
			writer.add_double(value);
		}
		for (const PlateProfile &profile : plate_profiles) {
			for (int i = 0; i < 2; i++) {
				writer.add_double(profile.size[i]);
				writer.add_double(profile.offset[i]);
			}
			writer.add_uint32(profile.counts[0]);
			writer.add_floats(profile.heights);
		}
	}
	for (int i = 0; i < 3; i++) {
		writer.add_uint32(state.dims[i]);
	}
	for (double value : { state.cell_size.x, state.cell_size.y, state.cell_size.z, state.lattice_origin.x, state.lattice_origin.y, state.lattice_origin.z, state.volume, state.mass }) {
		writer.add_double(value);
	}
	const bool is_bound = !state.bind_positions.is_empty();
	writer.add_uint32(state.get_count());
	writer.add_uint32(is_bound ? 1 : 0);
	for (int32_t i = 0; i < state.get_count(); i++) {
		writer.add_uint32(state.cells[i]);
		for (const Vector<Vec3d> *vectors : { &state.positions, &state.bind_positions }) {
			if (!vectors->is_empty()) {
				const Vec3d &v = (*vectors)[i];
				for (double value : { v.x, v.y, v.z }) {
					writer.add_double(value);
				}
			}
		}
		for (const Vector<Matrix3f> *matrices : { &state.rotations, &state.flows, &state.bind_inverses }) {
			if (!matrices->is_empty()) {
				for (float value : (*matrices)[i].m) {
					writer.add_float(value);
				}
			}
		}
		for (const Vector<float> *values : { &state.temperatures, &state.doneness, &state.growth, &state.settled_growth, &state.pressures }) {
			writer.add_float((*values)[i]);
		}
	}
	// The mesh as it was tied, from which the one it is now follows.
	const Ref<ClosedMesh> tied = mesh->copy();
	tied->vertices = surface_points;
	writer.add_bytes(tied->to_bytes());
	writer.add_uint32(hash_murmur3_buffer(writer.get_bytes().ptr(), writer.get_bytes().size()));

	PackedByteArray bytes;
	ERR_FAIL_COND_V(bytes.resize_uninitialized(writer.get_bytes().size()) != OK, PackedByteArray());
	memcpy(bytes.ptrw(), writer.get_bytes().ptr(), bytes.size());
	return bytes;
}

Ref<GranuleBody> GranuleBody::from_bytes(const PackedByteArray &p_bytes) {
	ERR_FAIL_COND_V_MSG(p_bytes.size() < 12 || decode_uint32(p_bytes.ptr()) != BYTES_MAGIC, Ref<GranuleBody>(), "These bytes are not a GranuleBody.");
	const uint32_t version = decode_uint32(p_bytes.ptr() + 4);
	ERR_FAIL_COND_V_MSG(version == 0 || version > BYTES_VERSION, Ref<GranuleBody>(), vformat("These bytes are a GranuleBody of version %d, and this engine reads versions up to %d.", version, BYTES_VERSION));
	const char *damaged = "These bytes are a damaged GranuleBody.";
	const int64_t size = p_bytes.size() - 4;
	ERR_FAIL_COND_V_MSG(p_bytes.size() > INT32_MAX || hash_murmur3_buffer(p_bytes.ptr(), size) != decode_uint32(p_bytes.ptr() + size), Ref<GranuleBody>(), damaged);
	ByteReader reader(p_bytes.ptr() + 8, size - 8);

	Ref<GranuleBody> body;
	body.instantiate();
	Ref<GranuleMaterial> read_material;
	read_material.instantiate();
	bool valid = read_material->read(reader);
	body->cut_refine_length = reader.get_double();
	if (version >= 2) {
		for (double *value : { &body->plate_normal.x, &body->plate_normal.y, &body->plate_normal.z }) {
			*value = reader.get_double();
		}
		body->plate_floor = reader.get_limit();
		body->plate_lid = reader.get_limit();
		valid = valid && Math::abs(body->plate_normal.length_squared() - 1.0) < 1e-6 && body->plate_floor < body->plate_lid;
	}
	if (version >= 3) {
		for (double *value : { &body->plate_side.x, &body->plate_side.y, &body->plate_side.z, &body->plate_shifts[0], &body->plate_shifts[1] }) {
			*value = reader.get_double();
		}
		valid = valid && Math::abs(body->plate_side.length_squared() - 1.0) < 1e-6 && Math::abs(body->plate_side.dot(body->plate_normal)) < 1e-6;
		for (PlateProfile &profile : body->plate_profiles) {
			for (int i = 0; i < 2; i++) {
				profile.size[i] = reader.get_double();
				profile.offset[i] = reader.get_double();
			}
			profile.counts[0] = reader.get_uint32();
			profile.heights = reader.get_floats();
			if (!profile.is_empty()) {
				valid = valid && profile.size[0] > 0.0 && profile.size[1] > 0.0 && profile.counts[0] > 0 && profile.heights.size() % profile.counts[0] == 0;
				profile.counts[1] = valid ? profile.heights.size() / profile.counts[0] : 0;
			}
		}
	}
	GranuleState &state = body->state;
	double cells = 1.0;
	for (int i = 0; i < 3; i++) {
		state.dims[i] = reader.get_uint32();
		valid = valid && state.dims[i] > 0;
		cells *= state.dims[i];
	}
	for (double *value : { &state.cell_size.x, &state.cell_size.y, &state.cell_size.z, &state.lattice_origin.x, &state.lattice_origin.y, &state.lattice_origin.z, &state.volume, &state.mass }) {
		*value = reader.get_double();
	}
	valid = valid && cells <= INT32_MAX && state.cell_size.x > 0.0 && state.cell_size.y > 0.0 && state.cell_size.z > 0.0 && state.volume > 0.0 && state.mass > 0.0 && body->cut_refine_length >= 0.0;
	const int64_t count = reader.get_uint32();
	const bool is_bound = reader.get_uint32() != 0;
	ERR_FAIL_COND_V_MSG(!valid || !reader.is_sound() || count == 0 || count > reader.get_left() / 120, Ref<GranuleBody>(), damaged);

	state.cells.resize_uninitialized(count);
	state.positions.resize_uninitialized(count);
	state.reset_values();
	if (is_bound) {
		state.bind_positions.resize_uninitialized(count);
		state.bind_inverses.resize_uninitialized(count);
	}
	int32_t *cells_w = state.cells.ptrw();
	Vec3d *vectors_w[2] = { state.positions.ptrw(), state.bind_positions.ptrw() };
	Matrix3f *matrices_w[3] = { state.rotations.ptrw(), state.flows.ptrw(), state.bind_inverses.ptrw() };
	float *values_w[5] = { state.temperatures.ptrw(), state.doneness.ptrw(), state.growth.ptrw(), state.settled_growth.ptrw(), state.pressures.ptrw() };
	for (int64_t i = 0; i < count; i++) {
		cells_w[i] = reader.get_uint32();
		valid = valid && cells_w[i] > (i == 0 ? -1 : cells_w[i - 1]) && cells_w[i] < cells;
		for (int k = 0; k < (is_bound ? 2 : 1); k++) {
			Vec3d &v = vectors_w[k][i];
			for (double *value : { &v.x, &v.y, &v.z }) {
				*value = reader.get_double();
			}
		}
		for (int k = 0; k < (is_bound ? 3 : 2); k++) {
			for (float &value : matrices_w[k][i].m) {
				value = reader.get_float();
			}
		}
		for (float *values : values_w) {
			values[i] = reader.get_float();
		}
		valid = valid && values_w[2][i] > 0.0f && values_w[3][i] > 0.0f;
	}
	const PackedByteArray mesh_bytes = reader.get_bytes();
	ERR_FAIL_COND_V_MSG(!valid || !reader.is_sound() || reader.get_left() != 0, Ref<GranuleBody>(), damaged);
	body->mesh = ClosedMesh::from_bytes(mesh_bytes);
	ERR_FAIL_COND_V_MSG(body->mesh.is_null(), Ref<GranuleBody>(), damaged);
	body->surface_points = body->mesh->vertices;
	body->material = read_material;
	body->_pose();
	return body;
}

Ref<GranuleBody> GranuleBody::copy() const {
	Ref<GranuleBody> body;
	body.instantiate();
	body->state = state;
	body->material = material;
	body->surface_points = surface_points;
	if (mesh.is_valid()) {
		body->mesh = mesh->copy();
	}
	body->cut_refine_length = cut_refine_length;
	body->plate_normal = plate_normal;
	body->plate_floor = plate_floor;
	body->plate_lid = plate_lid;
	body->plate_profiles[0] = plate_profiles[0];
	body->plate_profiles[1] = plate_profiles[1];
	body->plate_side = plate_side;
	body->plate_shifts[0] = plate_shifts[0];
	body->plate_shifts[1] = plate_shifts[1];
	return body;
}

void GranuleBody::set_material(const Ref<GranuleMaterial> &p_material) {
	ERR_FAIL_COND_MSG(p_material.is_null(), "A GranuleBody cannot be without a material.");
	material = p_material;
}

Ref<GranuleMaterial> GranuleBody::get_material() const {
	return material;
}

void GranuleBody::set_cut_refine_length(double p_length) {
	ERR_FAIL_COND_MSG(!(p_length >= 0.0) || !Math::is_finite(p_length), "The length to refine cuts to cannot be below zero.");
	cut_refine_length = p_length;
}

double GranuleBody::get_cut_refine_length() const {
	return cut_refine_length;
}

// A height, or pairs of time and height.
bool GranuleBody::_read_motion(const Variant &p_value, LocalVector<Vec2d> &r_motion) {
	r_motion.clear();
	if (p_value.get_type() == Variant::NIL) {
		return true;
	}
	if (p_value.is_num()) {
		r_motion.push_back({ 0.0, double(p_value) });
	} else if (p_value.get_type() == Variant::PACKED_VECTOR2_ARRAY || p_value.get_type() == Variant::ARRAY) {
		const PackedVector2Array pairs = p_value;
		for (const Vector2 &pair : pairs) {
			r_motion.push_back({ pair.x, pair.y });
		}
	}
	if (r_motion.is_empty()) {
		return false;
	}
	for (uint32_t i = 0; i < r_motion.size(); i++) {
		if (!Math::is_finite(r_motion[i].x) || !Math::is_finite(r_motion[i].y) || (i > 0 && !(r_motion[i].x > r_motion[i - 1].x))) {
			return false;
		}
	}
	return true;
}

String GranuleBody::_read_profile(const Variant &p_value, PlateProfile &r_profile) {
	r_profile = PlateProfile();
	if (p_value.get_type() == Variant::NIL) {
		return String();
	}
	if (p_value.get_type() != Variant::DICTIONARY) {
		return "has to be a dictionary";
	}
	const Dictionary fields = p_value;
	Vector2 size;
	Vector2 offset;
	int64_t columns = 0;
	for (const KeyValue<Variant, Variant> &field : fields) {
		const String name = field.key;
		const Variant::Type type = field.value.get_type();
		if (name == "size" && type == Variant::VECTOR2) {
			size = field.value;
		} else if (name == "offset" && type == Variant::VECTOR2) {
			offset = field.value;
		} else if (name == "columns" && field.value.is_num()) {
			columns = field.value;
		} else if (name == "heights" && (type == Variant::PACKED_FLOAT32_ARRAY || type == Variant::ARRAY)) {
			const PackedFloat32Array heights = field.value;
			r_profile.heights = heights;
		} else {
			return vformat("cannot have the field \"%s\", or not with this type", name);
		}
	}
	if (!size.is_finite() || !(size.x > 0.0) || !(size.y > 0.0) || !offset.is_finite()) {
		return "needs a size above zero";
	}
	if (columns <= 0 || r_profile.heights.is_empty() || r_profile.heights.size() > INT32_MAX || r_profile.heights.size() % columns != 0) {
		return "needs heights, in full rows of as many as it has columns";
	}
	for (float height : r_profile.heights) {
		if (!Math::is_finite(height)) {
			return "needs heights that are finite";
		}
	}
	r_profile.size[0] = size.x;
	r_profile.size[1] = size.y;
	r_profile.offset[0] = offset.x;
	r_profile.offset[1] = offset.y;
	r_profile.counts[0] = columns;
	r_profile.counts[1] = r_profile.heights.size() / columns;
	return String();
}

Dictionary GranuleBody::settle(const Array &p_others, const Dictionary &p_options) {
	Dictionary result;
	result["status"] = SETTLE_FAILED;
	result["steps"] = 0;
	result["time"] = 0.0;
	result["torn"] = false;
	ERR_FAIL_COND_V_MSG(!_is_ready(), result, "This GranuleBody is empty. Make one with GranuleBody.create().");

	GranuleSettler settler;
	GranuleSettler::Options &options = settler.options;
	options.plate_friction = material->get_friction();
	options.floor.push_back({ 0.0, 0.0 });
	for (const KeyValue<Variant, Variant> &option : p_options) {
		const String name = option.key;
		const Variant &value = option.value;
		if (name == "floor" || name == "lid") {
			ERR_FAIL_COND_V_MSG(!_read_motion(value, name == "floor" ? options.floor : options.lid), result, vformat("The %s has to be a height, or a PackedVector2Array of times and heights with the times going up.", name));
			continue;
		}
		if (name == "floor_profile" || name == "lid_profile") {
			const String wrong = _read_profile(value, name == "floor_profile" ? options.floor_profile : options.lid_profile);
			ERR_FAIL_COND_V_MSG(!wrong.is_empty(), result, vformat("The option \"%s\" %s.", name, wrong));
			continue;
		}
		ERR_FAIL_COND_V_MSG(!value.is_num() || !Math::is_finite(double(value)) || double(value) < 0.0, result, vformat("The option \"%s\" has to be a number that is not below zero.", name));
		if (name == "plate_friction") {
			options.plate_friction = double(value);
		} else if (name == "max_time") {
			options.max_time = value;
		} else if (name == "calm_speed") {
			options.calm_speed = value;
		} else if (name == "gravity") {
			options.gravity = value;
		} else {
			ERR_FAIL_V_MSG(result, vformat("There is no option \"%s\" for GranuleBody.settle().", name));
		}
	}

	if (!options.floor_profile.is_empty()) {
		ERR_FAIL_COND_V_MSG(options.floor.is_empty(), result, "There is a profile for the floor, but no floor.");
		const double tips = options.floor_profile.normalize();
		for (Vec2d &place : options.floor) {
			place.y += tips;
		}
	}
	if (!options.lid_profile.is_empty()) {
		ERR_FAIL_COND_V_MSG(options.lid.is_empty(), result, "There is a profile for the lid, but no lid.");
		// As the lid sees it, which faces down.
		options.lid_profile.flip();
		const double tips = options.lid_profile.normalize();
		for (Vec2d &place : options.lid) {
			place.y -= tips;
		}
	}

	// Meshes are held on to, as those of others could be let go of elsewhere.
	LocalVector<Ref<ClosedMesh>> meshes;
	for (const Variant &other : p_others) {
		double friction = material->get_friction();
		Ref<ClosedMesh> other_mesh = other;
		const Ref<GranuleBody> body = other;
		if (body.is_valid()) {
			ERR_FAIL_COND_V_MSG(body.ptr() == this, result, "A GranuleBody cannot settle on itself.");
			ERR_FAIL_COND_V_MSG(!body->_is_ready(), result, "A GranuleBody cannot settle on an empty one.");
			friction = Math::sqrt(friction * body->material->get_friction());
			other_mesh = body->mesh;
		}
		ERR_FAIL_COND_V_MSG(other_mesh.is_null(), result, "A GranuleBody can settle on other ones and on ClosedMeshes only.");
		meshes.push_back(other_mesh);
		settler.obstacles.push_back({ other_mesh->vertices.ptr(), int32_t(other_mesh->vertices.size()), other_mesh->triangles.ptr(), int32_t(other_mesh->rows.size()) });
		settler.obstacle_friction.push_back(friction);
	}

	const int32_t count = state.get_count();
	LocalVector<float> values[3];
	for (int k = 0; k < 3; k++) {
		values[k].resize(count);
	}
	for (int32_t i = 0; i < count; i++) {
		const float temperature = state.temperatures[i];
		const float cooked = state.doneness[i];
		values[0][i] = MIN(material->get_value(GranuleMaterial::TABLE_STIFFNESS, temperature, cooked), material->get_max_stiffness());
		values[1][i] = material->get_value(GranuleMaterial::TABLE_YIELD_STRESS, temperature, cooked);
		values[2][i] = material->get_value(GranuleMaterial::TABLE_FLOW_TIME, temperature, cooked);
	}
	settler.stiffness = values[0].ptr();
	settler.yield_stress = values[1].ptr();
	settler.flow_time = values[2].ptr();
	settler.surface_points = surface_points.ptr();
	settler.surface_point_count = surface_points.size();
	settler.triangles = mesh->triangles.ptr();
	settler.triangle_count = mesh->rows.size();
	settler.cancel_flag = &cancel_flag;
	settler.progress = &progress;
	progress.set(0);
	const GranuleSettler::Status status = settler.settle(state);
	cancel_flag.clear();
	progress.set(1000);
	if (status == GranuleSettler::STATUS_CALM || status == GranuleSettler::STATUS_OUT_OF_TIME) {
		double floor_height;
		double lid_height;
		settler.get_plate_heights(floor_height, lid_height);
		_set_plates(floor_height, lid_height, options.floor_profile, options.lid_profile);
		_pose();
	}
	result["status"] = SettleStatus(status);
	result["steps"] = settler.steps;
	result["time"] = settler.time;
	result["torn"] = status == GranuleSettler::STATUS_FAILED;
	if (status == GranuleSettler::STATUS_FAILED) {
		// Not an error: it depends on the shape and the motion, which a caller cannot
		// check beforehand, and the result tells it.
		print_verbose("This GranuleBody was torn apart while settling, and is left as it was. It may begin too deep inside another body, or be pressed too fast or too far.");
	}
	return result;
}

bool GranuleBody::exchange_heat(double p_seconds, const Array &p_others, const Dictionary &p_options) {
	ERR_FAIL_COND_V_MSG(!_is_ready(), false, "This GranuleBody is empty. Make one with GranuleBody.create().");
	ERR_FAIL_COND_V_MSG(!(p_seconds >= 0.0) || !Math::is_finite(p_seconds), false, "The time to exchange heat cannot be below zero.");
	GranuleHeater heater;
	double temperatures[3] = { 20.0, 20.0, 20.0 };
	double coefficients[3] = { 0.0, 1000.0, 1000.0 };
	const char *names[3] = { "medium", "floor", "lid" };
	for (const KeyValue<Variant, Variant> &option : p_options) {
		const String name = option.key;
		if (name == "floor_profile" || name == "lid_profile") {
			const String wrong = _read_profile(option.value, heater.plates[name == "floor_profile" ? 0 : 1].profile);
			ERR_FAIL_COND_V_MSG(!wrong.is_empty(), false, vformat("The option \"%s\" %s.", name, wrong));
			continue;
		}
		ERR_FAIL_COND_V_MSG(!option.value.is_num() || !Math::is_finite(double(option.value)), false, vformat("The option \"%s\" has to be a number.", name));
		const double value = option.value;
		bool known = false;
		for (int i = 0; i < 3; i++) {
			if (name == String(names[i]) + "_temperature") {
				temperatures[i] = value;
				known = true;
			} else if (name == String(names[i]) + "_coefficient") {
				ERR_FAIL_COND_V_MSG(value < 0.0, false, "A coefficient of heat transfer cannot be below zero.");
				coefficients[i] = value;
				known = true;
			} else if (i > 0 && name == names[i]) {
				heater.plates[i - 1].exists = true;
				heater.plates[i - 1].height = value;
				known = true;
			}
		}
		ERR_FAIL_COND_V_MSG(!known, false, vformat("There is no option \"%s\" for GranuleBody.exchange_heat().", name));
	}
	heater.medium_temperature = temperatures[0];
	heater.medium_coefficient = coefficients[0];
	for (int i = 0; i < 2; i++) {
		heater.plates[i].temperature = temperatures[i + 1];
		heater.plates[i].coefficient = coefficients[i + 1];
		PlateProfile &profile = heater.plates[i].profile;
		if (profile.is_empty()) {
			continue;
		}
		ERR_FAIL_COND_V_MSG(!heater.plates[i].exists, false, vformat("There is a profile for the %s, but no %s.", names[i + 1], names[i + 1]));
		if (i == 1) {
			// As the lid sees it, which faces down.
			profile.flip();
		}
		const double tips = profile.normalize();
		heater.plates[i].height += i == 0 ? tips : -tips;
	}

	LocalVector<GranuleBody *> bodies;
	bodies.push_back(this);
	for (const Variant &other : p_others) {
		const Ref<GranuleBody> body = other;
		ERR_FAIL_COND_V_MSG(body.is_null() || !body->_is_ready(), false, "A GranuleBody can exchange heat with other ones only.");
		ERR_FAIL_COND_V_MSG(bodies.has(body.ptr()), false, "A GranuleBody cannot exchange heat with itself, or with another twice.");
		bodies.push_back(body.ptr());
	}
	LocalVector<PackedFloat32Array> tables;
	for (GranuleBody *body : bodies) {
		tables.push_back(body->material->get_table_temperatures(GranuleMaterial::TABLE_DONENESS_RATE));
		tables.push_back(body->material->get_table_values(GranuleMaterial::TABLE_DONENESS_RATE));
	}
	for (uint32_t i = 0; i < bodies.size(); i++) {
		GranuleBody *body = bodies[i];
		PackedFloat32Array &places = tables[i * 2];
		const PackedFloat32Array &rates = tables[i * 2 + 1];
		if (places.is_empty()) {
			places.push_back(0.0f);
		}
		GranuleHeater::Body heated;
		heated.state = &body->state;
		heated.vertices = body->mesh->vertices.ptr();
		heated.vertex_count = body->mesh->vertices.size();
		heated.triangles = body->mesh->triangles.ptr();
		heated.triangle_count = body->mesh->rows.size();
		heated.diffusivity = body->material->get_heat_diffusivity();
		heated.specific_heat = body->material->get_specific_heat();
		heated.rate_temperatures = places.ptr();
		heated.rates = rates.ptr();
		heated.rate_count = rates.size() == 1 && rates[0] == 0.0f ? 0 : rates.size();
		heater.bodies.push_back(heated);
	}
	heater.cancel_flag = &cancel_flag;
	heater.progress = &progress;
	progress.set(0);
	const bool done = heater.exchange(p_seconds);
	cancel_flag.clear();
	progress.set(1000);
	return done;
}

void GranuleBody::cancel() {
	cancel_flag.set();
}

double GranuleBody::get_progress() const {
	return progress.get() / 1000.0;
}

TypedArray<GranuleBody> GranuleBody::split(const Plane &p_plane, int p_cut_kind, const PackedFloat32Array &p_cut_data) const {
	TypedArray<GranuleBody> halves;
	halves.resize(2);
	ERR_FAIL_COND_V_MSG(!_is_ready(), halves, "This GranuleBody is empty. Make one with GranuleBody.create().");
	const Vec3d normal = _to_vec3d(p_plane.normal);
	LocalVector<bool> above;
	above.reserve(state.get_count());
	for (const Vec3d &position : state.positions) {
		above.push_back(normal.dot(position) > p_plane.d);
	}
	return _divide(mesh->split(p_plane, p_cut_kind, p_cut_data), above);
}

TypedArray<GranuleBody> GranuleBody::split_by_mesh(const Ref<ClosedMesh> &p_cutter, int p_cut_kind, const PackedFloat32Array &p_cut_data) const {
	TypedArray<GranuleBody> halves;
	halves.resize(2);
	ERR_FAIL_COND_V_MSG(!_is_ready(), halves, "This GranuleBody is empty. Make one with GranuleBody.create().");
	ERR_FAIL_COND_V_MSG(p_cutter.is_null(), halves, "A GranuleBody can be split by a ClosedMesh only.");
	return _divide(mesh->split_by_mesh(p_cutter, p_cut_kind, p_cut_data), p_cutter->_find_inside(state.positions));
}

TypedArray<GranuleBody> GranuleBody::_divide(const TypedArray<ClosedMesh> &p_meshes, const LocalVector<bool> &p_second) const {
	TypedArray<GranuleBody> halves;
	halves.resize(2);
	Ref<ClosedMesh> meshes[2];
	double volumes[2] = {};
	for (int i = 0; i < 2; i++) {
		meshes[i] = p_meshes[i];
		volumes[i] = meshes[i].is_valid() ? MAX(meshes[i]->get_volume(), 0.0) : 0.0;
	}
	if (meshes[0].is_null() && meshes[1].is_null()) {
		return halves;
	}
	const int32_t count = state.get_count();
	if (meshes[0].is_null() || meshes[1].is_null()) {
		// Not cut, but for a sliver that is too small to keep.
		const int side = meshes[0].is_null() ? 1 : 0;
		if (meshes[side]->vertices.size() == mesh->vertices.size() && meshes[side]->triangles == mesh->triangles) {
			halves[side] = copy();
			return halves;
		}
	}

	LocalVector<int32_t> granules[2];
	for (int32_t i = 0; i < count; i++) {
		const bool second = p_second[i];
		granules[meshes[second ? 1 : 0].is_valid() ? second : !second].push_back(i);
	}
	for (int i = 0; i < 2; i++) {
		if (meshes[i].is_null() || !granules[i].is_empty()) {
			continue;
		}
		// A sliver that no granule lies in takes the nearest of the other half,
		// which keeps a copy if it has no other.
		const Vec3d center = meshes[i]->_get_centroid();
		LocalVector<int32_t> &others = granules[1 - i];
		uint32_t nearest = 0;
		for (uint32_t k = 1; k < others.size(); k++) {
			if ((state.positions[others[k]] - center).length_squared() < (state.positions[others[nearest]] - center).length_squared()) {
				nearest = k;
			}
		}
		granules[i].push_back(others[nearest]);
		if (others.size() > 1) {
			others.remove_at(nearest);
		}
	}

	const double total = volumes[0] + volumes[1];
	ERR_FAIL_COND_V(!(total > 0.0), halves);
	for (int i = 0; i < 2; i++) {
		if (meshes[i].is_null()) {
			continue;
		}
		Ref<GranuleBody> half;
		half.instantiate();
		half->state = state.pick(granules[i]);
		// So that the two add up to exactly the whole.
		const double part = volumes[0] / total;
		half->state.mass = i == 0 ? state.mass * part : state.mass - state.mass * part;
		half->state.volume = i == 0 ? state.volume * part : state.volume - state.volume * part;
		half->material = material;
		half->cut_refine_length = cut_refine_length;
		half->mesh = meshes[i];
		if (cut_refine_length > 0.0) {
			half->mesh->refine(cut_refine_length);
		}
		half->_tie_surface();
		halves[i] = half;
	}
	return halves;
}

void GranuleBody::transform(const Transform3D &p_transform) {
	ERR_FAIL_COND_MSG(!_is_ready(), "This GranuleBody is empty. Make one with GranuleBody.create().");
	ERR_FAIL_COND_MSG(!p_transform.is_finite() || !p_transform.basis.is_rotation(), "A GranuleBody can be turned and moved, but not scaled or mirrored.");
	const Matrix3d turn = Matrix3d{ { _to_vec3d(p_transform.basis.get_column(0)), _to_vec3d(p_transform.basis.get_column(1)), _to_vec3d(p_transform.basis.get_column(2)) } }.orthonormalized();
	const Vec3d origin = _to_vec3d(p_transform.origin);
	for (Vec3d &position : state.positions.write) {
		position = turn * position + origin;
	}
	for (Matrix3f &rotation : state.rotations.write) {
		rotation = (turn * Matrix3d::from(rotation)).orthonormalized().to_float();
	}
	plate_normal = (turn * plate_normal).normalized();
	plate_floor += plate_normal.dot(origin);
	plate_lid += plate_normal.dot(origin);
	plate_side = turn * plate_side;
	plate_side = (plate_side - plate_normal * plate_normal.dot(plate_side)).normalized();
	plate_shifts[0] += plate_side.dot(origin);
	plate_shifts[1] += plate_side.cross(plate_normal).dot(origin);
	_pose();
}

Ref<ClosedMesh> GranuleBody::get_mesh() const {
	return _is_ready() ? mesh->copy() : Ref<ClosedMesh>();
}

PackedFloat32Array GranuleBody::get_vertex_values(const PackedFloat32Array &p_granule_values) const {
	PackedFloat32Array values;
	ERR_FAIL_COND_V_MSG(p_granule_values.size() != state.get_count(), values, vformat("This GranuleBody has %d granules, and was given %d values.", state.get_count(), p_granule_values.size()));
	if (!_is_ready()) {
		return values;
	}
	GranuleLattice lattice;
	lattice.build(state);
	GranuleSkin skin;
	skin.bind(state, lattice, surface_points.ptr(), surface_points.size());
	values.resize_initialized(surface_points.size());
	float *w = values.ptrw();
	for (int64_t i = 0; i < values.size(); i++) {
		for (uint32_t k = skin.starts[i]; k < skin.starts[i + 1]; k++) {
			w[i] += p_granule_values[skin.ids[k]] * skin.weights[k];
		}
	}
	return values;
}

int GranuleBody::get_granule_count() const {
	return state.get_count();
}

double GranuleBody::get_spacing() const {
	return state.get_spacing();
}

double GranuleBody::get_mass() const {
	return state.mass;
}

void GranuleBody::set_positions(const PackedVector3Array &p_positions) {
	ERR_FAIL_COND_MSG(p_positions.size() != state.get_count(), vformat("This GranuleBody has %d granules, and was given %d positions.", state.get_count(), p_positions.size()));
	if (!_is_ready()) {
		return;
	}
	for (const Vector3 &position : p_positions) {
		ERR_FAIL_COND_MSG(!position.is_finite(), "The positions of granules have to be finite.");
	}
	Vec3d *w = state.positions.ptrw();
	for (int64_t i = 0; i < p_positions.size(); i++) {
		w[i] = _to_vec3d(p_positions[i]);
	}
	GranuleLattice lattice;
	lattice.build(state);
	lattice.fit_rotations(state);
	_set_plates(-Math::INF, Math::INF);
	_pose();
}

PackedVector3Array GranuleBody::get_positions() const {
	PackedVector3Array result;
	result.resize_uninitialized(state.get_count());
	Vector3 *w = result.ptrw();
	for (int32_t i = 0; i < state.get_count(); i++) {
		const Vec3d &v = state.positions[i];
		w[i] = Vector3(v.x, v.y, v.z);
	}
	return result;
}

bool GranuleBody::_set_values(Vector<float> &r_values, const PackedFloat32Array &p_values, double p_min) {
	ERR_FAIL_COND_V_MSG(p_values.size() != state.get_count(), false, vformat("This GranuleBody has %d granules, and was given %d values.", state.get_count(), p_values.size()));
	for (float value : p_values) {
		ERR_FAIL_COND_V_MSG(!Math::is_finite(value) || value < p_min, false, "The values of granules have to be finite, a doneness not below zero, and a growth at least 0.1.");
	}
	r_values = p_values;
	return true;
}

void GranuleBody::set_temperatures(const PackedFloat32Array &p_temperatures) {
	_set_values(state.temperatures, p_temperatures, -Math::INF);
}

PackedFloat32Array GranuleBody::get_temperatures() const {
	return state.temperatures;
}

void GranuleBody::set_doneness(const PackedFloat32Array &p_doneness) {
	_set_values(state.doneness, p_doneness, 0.0);
}

PackedFloat32Array GranuleBody::get_doneness() const {
	return state.doneness;
}

void GranuleBody::set_growth(const PackedFloat32Array &p_growth) {
	_set_values(state.growth, p_growth, 0.1);
}

PackedFloat32Array GranuleBody::get_growth() const {
	return state.growth;
}

void GranuleBody::_bind_methods() {
	ClassDB::bind_static_method("GranuleBody", D_METHOD("create", "mesh", "spacing", "material"), &GranuleBody::create);
	ClassDB::bind_static_method("GranuleBody", D_METHOD("from_bytes", "bytes"), &GranuleBody::from_bytes);
	ClassDB::bind_method(D_METHOD("to_bytes"), &GranuleBody::to_bytes);
	ClassDB::bind_method(D_METHOD("copy"), &GranuleBody::copy);

	ClassDB::bind_method(D_METHOD("set_material", "material"), &GranuleBody::set_material);
	ClassDB::bind_method(D_METHOD("get_material"), &GranuleBody::get_material);
	ClassDB::bind_method(D_METHOD("set_cut_refine_length", "length"), &GranuleBody::set_cut_refine_length);
	ClassDB::bind_method(D_METHOD("get_cut_refine_length"), &GranuleBody::get_cut_refine_length);

	ClassDB::bind_method(D_METHOD("settle", "others", "options"), &GranuleBody::settle, DEFVAL(Array()), DEFVAL(Dictionary()));
	ClassDB::bind_method(D_METHOD("exchange_heat", "seconds", "others", "options"), &GranuleBody::exchange_heat, DEFVAL(Array()), DEFVAL(Dictionary()));
	ClassDB::bind_method(D_METHOD("cancel"), &GranuleBody::cancel);
	ClassDB::bind_method(D_METHOD("get_progress"), &GranuleBody::get_progress);

	ClassDB::bind_method(D_METHOD("split", "plane", "cut_kind", "cut_data"), &GranuleBody::split, DEFVAL(0), DEFVAL(PackedFloat32Array()));
	ClassDB::bind_method(D_METHOD("split_by_mesh", "cutter", "cut_kind", "cut_data"), &GranuleBody::split_by_mesh, DEFVAL(0), DEFVAL(PackedFloat32Array()));
	ClassDB::bind_method(D_METHOD("transform", "transform"), &GranuleBody::transform);

	ClassDB::bind_method(D_METHOD("get_mesh"), &GranuleBody::get_mesh);
	ClassDB::bind_method(D_METHOD("get_vertex_values", "granule_values"), &GranuleBody::get_vertex_values);
	ClassDB::bind_method(D_METHOD("get_granule_count"), &GranuleBody::get_granule_count);
	ClassDB::bind_method(D_METHOD("get_spacing"), &GranuleBody::get_spacing);
	ClassDB::bind_method(D_METHOD("get_mass"), &GranuleBody::get_mass);

	ClassDB::bind_method(D_METHOD("set_positions", "positions"), &GranuleBody::set_positions);
	ClassDB::bind_method(D_METHOD("get_positions"), &GranuleBody::get_positions);
	ClassDB::bind_method(D_METHOD("set_temperatures", "temperatures"), &GranuleBody::set_temperatures);
	ClassDB::bind_method(D_METHOD("get_temperatures"), &GranuleBody::get_temperatures);
	ClassDB::bind_method(D_METHOD("set_doneness", "doneness"), &GranuleBody::set_doneness);
	ClassDB::bind_method(D_METHOD("get_doneness"), &GranuleBody::get_doneness);
	ClassDB::bind_method(D_METHOD("set_growth", "growth"), &GranuleBody::set_growth);
	ClassDB::bind_method(D_METHOD("get_growth"), &GranuleBody::get_growth);

	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "material", PROPERTY_HINT_RESOURCE_TYPE, GranuleMaterial::get_class_static()), "set_material", "get_material");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cut_refine_length", PROPERTY_HINT_NONE, "suffix:m"), "set_cut_refine_length", "get_cut_refine_length");

	BIND_ENUM_CONSTANT(SETTLE_CALM);
	BIND_ENUM_CONSTANT(SETTLE_OUT_OF_TIME);
	BIND_ENUM_CONSTANT(SETTLE_CANCELLED);
	BIND_ENUM_CONSTANT(SETTLE_FAILED);
}
