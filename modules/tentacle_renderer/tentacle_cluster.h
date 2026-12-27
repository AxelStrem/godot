/**************************************************************************/
/*  tentacle_cluster.h                                                    */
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

#include "core/math/vector3.h"
#include "core/templates/hash_map.h"
#include "core/templates/vector.h"
#include "scene/3d/multimesh_instance_3d.h"
#include "scene/resources/multimesh.h"

class ArrayMesh;

class TentacleCluster : public MultiMeshInstance3D {
	GDCLASS(TentacleCluster, MultiMeshInstance3D);

public:
	// ---- LOD levels ----
	// Per-level settings (segments, noise) are driven by the shared
	// ShaderMaterial from GDScript; the C++ side only controls segment count.
	enum LODLevel {
		LOD_HIGH = 0, // 96 segments (near)
		LOD_MEDIUM = 1, // 48 segments
		LOD_LOW = 2, // 16 segments
		LOD_VERY_LOW = 3, //  8 segments (straight lines)
		LOD_CULLED = 4 // hidden entirely (distance)
	};

private:
	Ref<ArrayMesh> _shared_mesh;
	Ref<MultiMesh> _multimesh;

	// Per-instance tracking: tentacle id ↔ MultiMesh instance index.
	HashMap<int, int> _id_to_index;
	Vector<int> _index_to_id; // parallel to MultiMesh instances

	// Local caches — MultiMesh::set_instance_count() reallocates the GPU
	// buffer (zeroing everything), so we must keep our own copies and
	// re-upload after every resize.
	Vector<Transform3D> _cached_transforms;
	Vector<Color> _cached_custom_data;

	LODLevel _current_lod = LOD_HIGH;
	Vector3 _origin; // grid cell center (for LOD distance checks only)

	// Per-LOD segment counts.
	static const int SEGMENTS_PER_LOD[5];

	// ---- Helpers ----
	void _create_shared_mesh();
	void _sync_multimesh();
	int _lod_segments() const;
	static float _hash_to_float(int p_id);

protected:
	static void _bind_methods();
	void _validate_property(PropertyInfo &p_property) const;

public:
	// ---- Tentacle management ----
	void add_tentacle(int p_id, const Vector3 &p_start, const Vector3 &p_end, float p_born_at, float p_thickness = 0.3f);
	/// Append a tentacle without syncing the GPU buffer.  Call sync() afterwards
	/// to upload all changes in one batch.
	void add_tentacle_no_sync(int p_id, const Vector3 &p_start, const Vector3 &p_end, float p_born_at, float p_thickness = 0.3f);
	void remove_tentacle(int p_id);
	/// Swap-remove without syncing the GPU buffer.  Call sync() afterwards
	/// to upload all changes in one batch.
	void remove_tentacle_no_sync(int p_id);
	/// Upload all cached transforms and custom data to the MultiMesh.
	/// Call after one or more add_tentacle_no_sync() or remove_tentacle_no_sync() to batch the GPU update.
	void sync();
	bool has_tentacle(int p_id) const;
	void clear();
	int get_tentacle_count() const { return _index_to_id.size(); }

	// ---- LOD ----
	void set_lod(LODLevel p_lod);
	LODLevel get_lod() const { return _current_lod; }

	// ---- Origin (grid cell center for LOD checks) ----
	void set_origin(const Vector3 &p_origin) { _origin = p_origin; }
	Vector3 get_origin() const { return _origin; }

	TentacleCluster();
	~TentacleCluster();
};

VARIANT_ENUM_CAST(TentacleCluster::LODLevel);
