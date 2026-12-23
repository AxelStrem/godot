/**************************************************************************/
/*  granule_body.h                                                        */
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
#include "granule_material.h"
#include "granule_solver.h"

#include "core/variant/dictionary.h"

// A soft body made of granules, with a closed mesh for its surface.
//
// The granules carry the physics, the heat and how far each place is cooked. The
// surface is an ordinary mesh whose vertices are tied to the granules near them:
// it is moved along, never made anew, so its edges, flat cuts and what its
// triangles carry stay.
//
// There is no shared state and no lock, so any number of bodies can be worked on
// at once, each by one thread. All that a result depends on is saved, so a body
// read back from bytes goes on exactly as the one written.
class GranuleBody : public RefCounted {
	GDCLASS(GranuleBody, RefCounted);

	using Vec3d = ClosedMeshInternal::Vec3d;
	using GranuleState = ClosedMeshInternal::GranuleState;
	using PlateProfile = ClosedMeshInternal::PlateProfile;

public:
	enum SettleStatus {
		SETTLE_CALM,
		SETTLE_OUT_OF_TIME,
		SETTLE_CANCELLED,
		SETTLE_FAILED,
	};

private:
	GranuleState state;
	Ref<GranuleMaterial> material;
	// The surface as it was tied to the granules, and as it is now. The mesh is
	// brought up to date by whatever moves granules, so that reading it changes
	// nothing and other threads can do it.
	Vector<Vec3d> surface_points;
	Ref<ClosedMesh> mesh;
	// The plates the body last settled between, along the way up as it was then.
	// Between the granules the surface can stand out past them by a small part of
	// the spacing. The mesh is flattened to them, but not what is tied to the
	// granules, or the volume that takes would be lost for good.
	Vec3d plate_normal = { 0.0, 1.0, 0.0 };
	double plate_floor = -Math::INF;
	double plate_lid = Math::INF;
	// Their patterns, which turn and move along: X as it was then, and how far they
	// have moved along that and along Z.
	PlateProfile plate_profiles[2];
	Vec3d plate_side = { 1.0, 0.0, 0.0 };
	double plate_shifts[2] = {};
	// Pieces are cut finer until no edge is much longer than those the body was
	// made with. Zero for never.
	double cut_refine_length = 0.0;

	SafeFlag cancel_flag;
	SafeNumeric<uint32_t> progress;

	bool _is_ready() const { return mesh.is_valid(); }
	void _pose();
	void _tie_surface();
	void _set_plates(double p_floor, double p_lid, const PlateProfile &p_floor_profile = PlateProfile(), const PlateProfile &p_lid_profile = PlateProfile());
	bool _has_profiles() const { return !plate_profiles[0].is_empty() || !plate_profiles[1].is_empty(); }
	// Makes the bodies of the two parts of the surface, either of which may be
	// null. The granules of the second are those marked.
	TypedArray<GranuleBody> _divide(const TypedArray<ClosedMesh> &p_meshes, const LocalVector<bool> &p_second) const;
	bool _set_values(Vector<float> &r_values, const PackedFloat32Array &p_values, double p_min);
	// Null is none. Returns a message if there is something wrong with it.
	static String _read_profile(const Variant &p_value, PlateProfile &r_profile);
	static bool _read_motion(const Variant &p_value, LocalVector<ClosedMeshInternal::Vec2d> &r_motion);

protected:
	static void _bind_methods();

public:
	static Ref<GranuleBody> create(const Ref<ClosedMesh> &p_mesh, double p_spacing, const Ref<GranuleMaterial> &p_material);
	static Ref<GranuleBody> from_bytes(const PackedByteArray &p_bytes);
	PackedByteArray to_bytes() const;
	Ref<GranuleBody> copy() const;

	void set_material(const Ref<GranuleMaterial> &p_material);
	Ref<GranuleMaterial> get_material() const;
	void set_cut_refine_length(double p_length);
	double get_cut_refine_length() const;

	Dictionary settle(const Array &p_others = Array(), const Dictionary &p_options = Dictionary());
	bool exchange_heat(double p_seconds, const Array &p_others = Array(), const Dictionary &p_options = Dictionary());
	void cancel();
	double get_progress() const;

	TypedArray<GranuleBody> split(const Plane &p_plane, int p_cut_kind = 0, const PackedFloat32Array &p_cut_data = PackedFloat32Array()) const;
	TypedArray<GranuleBody> split_by_mesh(const Ref<ClosedMesh> &p_cutter, int p_cut_kind = 0, const PackedFloat32Array &p_cut_data = PackedFloat32Array()) const;
	void transform(const Transform3D &p_transform);

	Ref<ClosedMesh> get_mesh() const;
	PackedFloat32Array get_vertex_values(const PackedFloat32Array &p_granule_values) const;
	int get_granule_count() const;
	double get_spacing() const;
	double get_mass() const;

	void set_positions(const PackedVector3Array &p_positions);
	PackedVector3Array get_positions() const;
	void set_temperatures(const PackedFloat32Array &p_temperatures);
	PackedFloat32Array get_temperatures() const;
	void set_doneness(const PackedFloat32Array &p_doneness);
	PackedFloat32Array get_doneness() const;
	void set_growth(const PackedFloat32Array &p_growth);
	PackedFloat32Array get_growth() const;
};

VARIANT_ENUM_CAST(GranuleBody::SettleStatus);
