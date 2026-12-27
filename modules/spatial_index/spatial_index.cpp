/**************************************************************************/
/*  spatial_index.cpp                                                     */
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

#include "spatial_index.h"

#include "core/object/class_db.h"

// Cell coordinates are clamped to this, so an infinite radius or a far-away
// center still gives a finite cell range.
static constexpr real_t CELL_COORD_LIMIT = real_t(1 << 30);

Vector3i SpatialIndex3D::_cell_of(const Vector3 &p_position) const {
	Vector3i cell;
	for (int axis = 0; axis < 3; axis++) {
		if (axis_mask[axis] == 0) {
			continue;
		}
		const real_t coord = Math::floor(p_position[axis] * inv_cell_size[axis]);
		cell[axis] = int32_t(CLAMP(coord, -CELL_COORD_LIMIT, CELL_COORD_LIMIT));
	}
	return cell;
}

void SpatialIndex3D::_grow_bounds(const Vector3i &p_cell) {
	if (!occupied_valid) {
		occupied_min = p_cell;
		occupied_max = p_cell;
		occupied_valid = true;
		return;
	}
	occupied_min = occupied_min.min(p_cell);
	occupied_max = occupied_max.max(p_cell);
}

void SpatialIndex3D::_recompute_bounds() {
	occupied_valid = false;
	for (const KeyValue<Vector3i, LocalVector<uint32_t>> &E : cells) {
		_grow_bounds(E.key);
	}
}

void SpatialIndex3D::_cell_insert(uint32_t p_entry) {
	Entry &entry = entries[p_entry];
	LocalVector<uint32_t> &list = cells[entry.cell];
	entry.slot = list.size();
	list.push_back(p_entry);
	_grow_bounds(entry.cell);
}

void SpatialIndex3D::_cell_remove(uint32_t p_entry) {
	const Entry &entry = entries[p_entry];
	LocalVector<uint32_t> *list = cells.getptr(entry.cell);
	ERR_FAIL_NULL(list);
	const uint32_t moved = (*list)[list->size() - 1];
	(*list)[entry.slot] = moved;
	entries[moved].slot = entry.slot;
	list->resize(list->size() - 1);
	if (list->is_empty()) {
		cells.erase(entry.cell);
	}
}

void SpatialIndex3D::_remove_entry(uint32_t p_entry) {
	_cell_remove(p_entry);
	lookup.erase(entries[p_entry].id);
	const uint32_t last = entries.size() - 1;
	if (p_entry != last) {
		// Move the last entry into the freed index and repoint everything
		// that referred to it by index.
		entries[p_entry] = entries[last];
		const Entry &moved = entries[p_entry];
		lookup[moved.id] = p_entry;
		cells[moved.cell][moved.slot] = p_entry;
	}
	entries.resize(last);
}

void SpatialIndex3D::_rebucket_all() {
	cells.clear();
	occupied_valid = false;
	for (uint32_t i = 0; i < entries.size(); i++) {
		entries[i].cell = _cell_of(_project(entries[i].position));
		_cell_insert(i);
	}
}

Node3D *SpatialIndex3D::_get_live_node(const Entry &p_entry) const {
	return ObjectDB::get_instance<Node3D>(p_entry.id);
}

bool SpatialIndex3D::_accepts(const Entry &p_entry, uint32_t p_mask, ObjectID p_exclude) const {
	if ((p_entry.mask & p_mask) == 0 || p_entry.id == p_exclude) {
		return false;
	}
	// A freed node is dropped at the next refresh; one taken out of the tree
	// stays tracked but is not found until it is back.
	const Node3D *node = _get_live_node(p_entry);
	return node && node->is_inside_tree();
}

void SpatialIndex3D::_offer(LocalVector<Hit> &r_hits, int p_k, real_t p_dist_sq, uint32_t p_entry) const {
	if (p_k < 0) {
		r_hits.push_back({ p_dist_sq, p_entry });
		return;
	}
	if ((int)r_hits.size() == p_k) {
		if (p_dist_sq >= r_hits[p_k - 1].dist_sq) {
			return;
		}
		r_hits.resize(p_k - 1);
	}
	// Keep the hits sorted, nearest first; k is small in practice.
	uint32_t pos = r_hits.size();
	r_hits.push_back({ p_dist_sq, p_entry });
	while (pos > 0 && r_hits[pos - 1].dist_sq > p_dist_sq) {
		r_hits[pos] = r_hits[pos - 1];
		pos--;
	}
	r_hits[pos] = { p_dist_sq, p_entry };
}

void SpatialIndex3D::_scan_cell(const Vector3i &p_cell, const Vector3 &p_center, real_t p_radius_sq, uint32_t p_mask, ObjectID p_exclude, LocalVector<Hit> &r_hits, int p_k) const {
	const LocalVector<uint32_t> *list = cells.getptr(p_cell);
	if (!list) {
		return;
	}
	for (const uint32_t index : *list) {
		const Entry &entry = entries[index];
		const real_t dist_sq = _project(entry.position).distance_squared_to(p_center);
		if (dist_sq > p_radius_sq) {
			continue;
		}
		if (p_k >= 0 && (int)r_hits.size() == p_k && dist_sq >= r_hits[p_k - 1].dist_sq) {
			continue;
		}
		if (_accepts(entry, p_mask, p_exclude)) {
			_offer(r_hits, p_k, dist_sq, index);
		}
	}
}

void SpatialIndex3D::_find_nearest(const Vector3 &p_center, int p_k, uint32_t p_mask, real_t p_max_radius, ObjectID p_exclude, LocalVector<Hit> &r_hits) const {
	r_hits.clear();
	if (p_k <= 0 || entries.is_empty() || !occupied_valid) {
		return;
	}
	if (p_max_radius < 0) {
		p_max_radius = Math::INF; // A negative radius means no limit.
	}
	const Vector3 center = _project(p_center);
	const real_t radius_sq = p_max_radius * p_max_radius;
	const Vector3i center_cell = _cell_of(center);

	// Search outward in shells of cells: shell d holds the cells whose largest
	// offset from the center cell, over the active axes, is d. Any point in
	// shell d is at least (d - 1) * min_cell_size away, which bounds the search.
	int64_t max_ring = 0;
	if (any_axis_active) {
		for (int axis = 0; axis < 3; axis++) {
			if (axis_mask[axis] != 0) {
				max_ring = MAX(max_ring, MAX((int64_t)center_cell[axis] - occupied_min[axis], (int64_t)occupied_max[axis] - center_cell[axis]));
			}
		}
		if (Math::is_finite(p_max_radius)) {
			max_ring = MIN(max_ring, (int64_t)Math::ceil(p_max_radius / min_cell_size) + 1);
		}
	}

	// The shell search pays off when the answer is close. When the field is
	// sparse it could visit many empty cells, so past this budget a plain walk
	// over every entry is cheaper, and gives the same answer.
	const uint64_t budget = cells.size() + entries.size();
	uint64_t visited = 0;

	for (int64_t d = 0; d <= max_ring; d++) {
		if (d > 0) {
			const real_t bound = real_t(d - 1) * min_cell_size;
			if (bound * bound > radius_sq) {
				break;
			}
			if ((int)r_hits.size() == p_k && r_hits[p_k - 1].dist_sq <= bound * bound) {
				break;
			}
		}
		if (d == 0) {
			_scan_cell(center_cell, center, radius_sq, p_mask, p_exclude, r_hits, p_k);
			visited++;
			continue;
		}

		Vector3i lo;
		Vector3i hi;
		for (int axis = 0; axis < 3; axis++) {
			if (axis_mask[axis] == 0) {
				continue;
			}
			lo[axis] = (int32_t)MAX((int64_t)center_cell[axis] - d, (int64_t)occupied_min[axis]);
			hi[axis] = (int32_t)MIN((int64_t)center_cell[axis] + d, (int64_t)occupied_max[axis]);
		}
		const bool z_active = axis_mask.z != 0;
		for (int32_t x = lo.x; x <= hi.x; x++) {
			const bool on_x = axis_mask.x != 0 && Math::abs((int64_t)x - center_cell.x) == d;
			for (int32_t y = lo.y; y <= hi.y; y++) {
				const bool on_y = axis_mask.y != 0 && Math::abs((int64_t)y - center_cell.y) == d;
				if (on_x || on_y) {
					for (int32_t z = lo.z; z <= hi.z; z++) {
						_scan_cell(Vector3i(x, y, z), center, radius_sq, p_mask, p_exclude, r_hits, p_k);
						visited++;
					}
				} else if (z_active) {
					// Inside the shell on x and y: only the two z faces belong to it.
					const int64_t z_lo = (int64_t)center_cell.z - d;
					const int64_t z_hi = (int64_t)center_cell.z + d;
					if (z_lo >= lo.z) {
						_scan_cell(Vector3i(x, y, (int32_t)z_lo), center, radius_sq, p_mask, p_exclude, r_hits, p_k);
						visited++;
					}
					if (z_hi <= hi.z) {
						_scan_cell(Vector3i(x, y, (int32_t)z_hi), center, radius_sq, p_mask, p_exclude, r_hits, p_k);
						visited++;
					}
				}
				if (visited > budget) {
					r_hits.clear();
					for (const KeyValue<Vector3i, LocalVector<uint32_t>> &E : cells) {
						_scan_cell(E.key, center, radius_sq, p_mask, p_exclude, r_hits, p_k);
					}
					return;
				}
			}
		}
	}
}

TypedArray<Node3D> SpatialIndex3D::_hits_to_array(const LocalVector<Hit> &p_hits) const {
	TypedArray<Node3D> result;
	result.resize(p_hits.size());
	for (uint32_t i = 0; i < p_hits.size(); i++) {
		result[i] = _get_live_node(entries[p_hits[i].entry]);
	}
	return result;
}

void SpatialIndex3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_INTERNAL_PHYSICS_PROCESS: {
			refresh();
		} break;
	}
}

void SpatialIndex3D::set_cell_size(const Vector3 &p_cell_size) {
	ERR_FAIL_COND_MSG(p_cell_size.x < 0 || p_cell_size.y < 0 || p_cell_size.z < 0, "Cell size components must be zero (axis ignored) or positive.");
	cell_size = p_cell_size;
	any_axis_active = false;
	min_cell_size = 0;
	for (int axis = 0; axis < 3; axis++) {
		if (cell_size[axis] > 0) {
			axis_mask[axis] = 1;
			inv_cell_size[axis] = 1.0 / cell_size[axis];
			min_cell_size = any_axis_active ? MIN(min_cell_size, cell_size[axis]) : cell_size[axis];
			any_axis_active = true;
		} else {
			axis_mask[axis] = 0;
			inv_cell_size[axis] = 0;
		}
	}
	_rebucket_all();
}

Vector3 SpatialIndex3D::get_cell_size() const {
	return cell_size;
}

void SpatialIndex3D::set_auto_refresh(bool p_enabled) {
	auto_refresh = p_enabled;
	set_physics_process_internal(auto_refresh);
}

bool SpatialIndex3D::is_auto_refresh() const {
	return auto_refresh;
}

void SpatialIndex3D::track(Node3D *p_node, int64_t p_mask) {
	ERR_FAIL_NULL(p_node);
	const ObjectID id = p_node->get_instance_id();
	const uint32_t *existing = lookup.getptr(id);
	if (existing) {
		entries[*existing].mask = (uint32_t)p_mask;
		return;
	}
	Entry entry;
	entry.id = id;
	entry.mask = (uint32_t)p_mask;
	if (p_node->is_inside_tree()) {
		entry.position = p_node->get_global_position();
	}
	entry.cell = _cell_of(_project(entry.position));
	const uint32_t index = entries.size();
	entries.push_back(entry);
	lookup.insert(id, index);
	_cell_insert(index);
}

void SpatialIndex3D::untrack(Node3D *p_node) {
	ERR_FAIL_NULL(p_node);
	const uint32_t *index = lookup.getptr(p_node->get_instance_id());
	if (index) {
		_remove_entry(*index);
	}
}

bool SpatialIndex3D::is_tracked(Node3D *p_node) const {
	ERR_FAIL_NULL_V(p_node, false);
	return lookup.has(p_node->get_instance_id());
}

void SpatialIndex3D::set_mask(Node3D *p_node, int64_t p_mask) {
	ERR_FAIL_NULL(p_node);
	const uint32_t *index = lookup.getptr(p_node->get_instance_id());
	ERR_FAIL_NULL_MSG(index, "The node is not tracked by this SpatialIndex3D.");
	entries[*index].mask = (uint32_t)p_mask;
}

int64_t SpatialIndex3D::get_mask(Node3D *p_node) const {
	ERR_FAIL_NULL_V(p_node, 0);
	const uint32_t *index = lookup.getptr(p_node->get_instance_id());
	ERR_FAIL_NULL_V_MSG(index, 0, "The node is not tracked by this SpatialIndex3D.");
	return entries[*index].mask;
}

void SpatialIndex3D::clear() {
	entries.clear();
	lookup.clear();
	cells.clear();
	occupied_valid = false;
}

int SpatialIndex3D::get_tracked_count() const {
	return entries.size();
}

void SpatialIndex3D::refresh() {
	// Walk backwards so that removing an entry, which moves the last one into
	// its place, never skips an entry not yet visited.
	for (int64_t i = (int64_t)entries.size() - 1; i >= 0; i--) {
		Entry &entry = entries[i];
		Node3D *node = _get_live_node(entry);
		if (!node) {
			_remove_entry(i);
			continue;
		}
		if (!node->is_inside_tree()) {
			continue;
		}
		entry.position = node->get_global_position();
		const Vector3i cell = _cell_of(_project(entry.position));
		if (cell != entry.cell) {
			_cell_remove(i);
			entries[i].cell = cell;
			_cell_insert(i);
		}
	}
	_recompute_bounds();
}

TypedArray<Node3D> SpatialIndex3D::query_radius(const Vector3 &p_center, real_t p_radius, int64_t p_mask, Node3D *p_exclude) const {
	LocalVector<Hit> hits;
	if (p_radius < 0 || !occupied_valid) {
		return TypedArray<Node3D>();
	}
	const Vector3 center = _project(p_center);
	const real_t radius_sq = p_radius * p_radius;
	const ObjectID exclude = p_exclude ? p_exclude->get_instance_id() : ObjectID();
	const uint32_t mask = (uint32_t)p_mask;

	const Vector3 extent = axis_mask * p_radius;
	const Vector3i lo = _cell_of(center - extent).max(occupied_min);
	const Vector3i hi = _cell_of(center + extent).min(occupied_max);
	if (lo.x > hi.x || lo.y > hi.y || lo.z > hi.z) {
		return TypedArray<Node3D>();
	}

	const uint64_t box_cells = uint64_t(hi.x - lo.x + 1) * uint64_t(hi.y - lo.y + 1) * uint64_t(hi.z - lo.z + 1);
	if (box_cells > cells.size()) {
		// The circle covers more cells than are occupied: visit the occupied ones.
		for (const KeyValue<Vector3i, LocalVector<uint32_t>> &E : cells) {
			const Vector3i &c = E.key;
			if (c.x >= lo.x && c.x <= hi.x && c.y >= lo.y && c.y <= hi.y && c.z >= lo.z && c.z <= hi.z) {
				_scan_cell(c, center, radius_sq, mask, exclude, hits, -1);
			}
		}
	} else {
		for (int32_t x = lo.x; x <= hi.x; x++) {
			for (int32_t y = lo.y; y <= hi.y; y++) {
				for (int32_t z = lo.z; z <= hi.z; z++) {
					_scan_cell(Vector3i(x, y, z), center, radius_sq, mask, exclude, hits, -1);
				}
			}
		}
	}
	return _hits_to_array(hits);
}

Node3D *SpatialIndex3D::query_nearest(const Vector3 &p_center, int64_t p_mask, real_t p_max_radius, Node3D *p_exclude) const {
	LocalVector<Hit> hits;
	_find_nearest(p_center, 1, (uint32_t)p_mask, p_max_radius, p_exclude ? p_exclude->get_instance_id() : ObjectID(), hits);
	return hits.is_empty() ? nullptr : _get_live_node(entries[hits[0].entry]);
}

TypedArray<Node3D> SpatialIndex3D::query_k_nearest(const Vector3 &p_center, int p_k, int64_t p_mask, real_t p_max_radius, Node3D *p_exclude) const {
	LocalVector<Hit> hits;
	_find_nearest(p_center, p_k, (uint32_t)p_mask, p_max_radius, p_exclude ? p_exclude->get_instance_id() : ObjectID(), hits);
	return _hits_to_array(hits);
}

void SpatialIndex3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_cell_size", "cell_size"), &SpatialIndex3D::set_cell_size);
	ClassDB::bind_method(D_METHOD("get_cell_size"), &SpatialIndex3D::get_cell_size);
	ClassDB::bind_method(D_METHOD("set_auto_refresh", "enabled"), &SpatialIndex3D::set_auto_refresh);
	ClassDB::bind_method(D_METHOD("is_auto_refresh"), &SpatialIndex3D::is_auto_refresh);

	ClassDB::bind_method(D_METHOD("track", "node", "mask"), &SpatialIndex3D::track, DEFVAL(1));
	ClassDB::bind_method(D_METHOD("untrack", "node"), &SpatialIndex3D::untrack);
	ClassDB::bind_method(D_METHOD("is_tracked", "node"), &SpatialIndex3D::is_tracked);
	ClassDB::bind_method(D_METHOD("set_mask", "node", "mask"), &SpatialIndex3D::set_mask);
	ClassDB::bind_method(D_METHOD("get_mask", "node"), &SpatialIndex3D::get_mask);
	ClassDB::bind_method(D_METHOD("clear"), &SpatialIndex3D::clear);
	ClassDB::bind_method(D_METHOD("get_tracked_count"), &SpatialIndex3D::get_tracked_count);
	ClassDB::bind_method(D_METHOD("refresh"), &SpatialIndex3D::refresh);

	ClassDB::bind_method(D_METHOD("query_radius", "center", "radius", "mask", "exclude"), &SpatialIndex3D::query_radius, DEFVAL((int64_t)0xFFFFFFFF), DEFVAL(Variant()));
	ClassDB::bind_method(D_METHOD("query_nearest", "center", "mask", "max_radius", "exclude"), &SpatialIndex3D::query_nearest, DEFVAL((int64_t)0xFFFFFFFF), DEFVAL(-1.0), DEFVAL(Variant()));
	ClassDB::bind_method(D_METHOD("query_k_nearest", "center", "k", "mask", "max_radius", "exclude"), &SpatialIndex3D::query_k_nearest, DEFVAL((int64_t)0xFFFFFFFF), DEFVAL(-1.0), DEFVAL(Variant()));

	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "cell_size", PROPERTY_HINT_NONE, "suffix:m"), "set_cell_size", "get_cell_size");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "auto_refresh"), "set_auto_refresh", "is_auto_refresh");
}

SpatialIndex3D::SpatialIndex3D() {
	set_physics_process_internal(true);
}
