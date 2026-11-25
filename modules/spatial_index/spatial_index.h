/**************************************************************************/
/*  spatial_index.h                                                       */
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

#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/variant/typed_array.h"
#include "scene/3d/node_3d.h"

// Tracks a set of Node3Ds in a uniform grid and answers "what is near here"
// without walking every node from script. Positions are read from the nodes
// once per physics frame; an axis whose cell size is 0 is ignored entirely,
// so a top-down game can search on the XZ plane only.
class SpatialIndex3D : public Node {
	GDCLASS(SpatialIndex3D, Node);

	struct Entry {
		ObjectID id;
		Vector3 position; // Raw global position, as last read.
		Vector3i cell;
		uint32_t mask = 1;
		uint32_t slot = 0; // Index of this entry in its cell's list.
	};

	struct Hit {
		real_t dist_sq = 0;
		uint32_t entry = 0;
	};

	Vector3 cell_size = Vector3(10, 10, 10);
	bool auto_refresh = true;

	// Derived from cell_size: 1 on active axes and 0 on ignored ones, and the
	// reciprocal cell size on active axes.
	Vector3 axis_mask = Vector3(1, 1, 1);
	Vector3 inv_cell_size = Vector3(0.1, 0.1, 0.1);
	real_t min_cell_size = 10;
	bool any_axis_active = true;

	LocalVector<Entry> entries;
	HashMap<ObjectID, uint32_t> lookup;
	HashMap<Vector3i, LocalVector<uint32_t>> cells;

	// Loose bounds of occupied cells: grown when an entry lands in a cell,
	// recomputed exactly on each refresh.
	Vector3i occupied_min;
	Vector3i occupied_max;
	bool occupied_valid = false;

	_FORCE_INLINE_ Vector3 _project(const Vector3 &p_position) const { return p_position * axis_mask; }
	Vector3i _cell_of(const Vector3 &p_position) const;
	void _grow_bounds(const Vector3i &p_cell);
	void _recompute_bounds();
	void _cell_insert(uint32_t p_entry);
	void _cell_remove(uint32_t p_entry);
	void _remove_entry(uint32_t p_entry);
	void _rebucket_all();
	Node3D *_get_live_node(const Entry &p_entry) const;
	bool _accepts(const Entry &p_entry, uint32_t p_mask, ObjectID p_exclude) const;
	void _offer(LocalVector<Hit> &r_hits, int p_k, real_t p_dist_sq, uint32_t p_entry) const;
	void _scan_cell(const Vector3i &p_cell, const Vector3 &p_center, real_t p_radius_sq, uint32_t p_mask, ObjectID p_exclude, LocalVector<Hit> &r_hits, int p_k) const;
	void _find_nearest(const Vector3 &p_center, int p_k, uint32_t p_mask, real_t p_max_radius, ObjectID p_exclude, LocalVector<Hit> &r_hits) const;
	TypedArray<Node3D> _hits_to_array(const LocalVector<Hit> &p_hits) const;

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	void set_cell_size(const Vector3 &p_cell_size);
	Vector3 get_cell_size() const;
	void set_auto_refresh(bool p_enabled);
	bool is_auto_refresh() const;

	void track(Node3D *p_node, int64_t p_mask = 1);
	void untrack(Node3D *p_node);
	bool is_tracked(Node3D *p_node) const;
	void set_mask(Node3D *p_node, int64_t p_mask);
	int64_t get_mask(Node3D *p_node) const;
	void clear();
	int get_tracked_count() const;
	void refresh();

	TypedArray<Node3D> query_radius(const Vector3 &p_center, real_t p_radius, int64_t p_mask = 0xFFFFFFFF, Node3D *p_exclude = nullptr) const;
	Node3D *query_nearest(const Vector3 &p_center, int64_t p_mask = 0xFFFFFFFF, real_t p_max_radius = Math::INF, Node3D *p_exclude = nullptr) const;
	TypedArray<Node3D> query_k_nearest(const Vector3 &p_center, int p_k, int64_t p_mask = 0xFFFFFFFF, real_t p_max_radius = Math::INF, Node3D *p_exclude = nullptr) const;

	SpatialIndex3D();
};
