/**************************************************************************/
/*  plate_profile.cpp                                                     */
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

#include "plate_profile.h"

#include "granule_surface.h"

using namespace ClosedMeshInternal;

void PlateProfile::flip() {
	float *heights_w = heights.ptrw();
	for (int64_t i = 0; i < heights.size(); i++) {
		heights_w[i] = -heights_w[i];
	}
}

float PlateProfile::normalize() {
	float top = heights[0];
	float bottom = heights[0];
	for (float height : heights) {
		top = MAX(top, height);
		bottom = MIN(bottom, height);
	}
	if (top == bottom) {
		*this = PlateProfile();
		return top;
	}
	float *heights_w = heights.ptrw();
	for (int64_t i = 0; i < heights.size(); i++) {
		heights_w[i] -= top;
	}
	return top;
}

void PlateProfile::prepare(double p_distance) {
	if (is_empty()) {
		return;
	}
	// All of a row or a column is around where the distance goes further than that.
	const int32_t reach_x = MIN(Math::ceil(p_distance / size[0] * counts[0]), double(counts[0]));
	const int32_t reach_z = MIN(Math::ceil(p_distance / size[1] * counts[1]), double(counts[1]));
	const auto widen = [](Range &r_range, const Range &p_other) {
		r_range.low = MIN(r_range.low, p_other.low);
		r_range.high = MAX(r_range.high, p_other.high);
	};
	const float *heights_p = heights.ptr();
	LocalVector<Range> along;
	along.resize(heights.size());
	ranges.resize_uninitialized(heights.size());
	Range *ranges_w = ranges.ptrw();
	for (int32_t z = 0; z < counts[1]; z++) {
		for (int32_t x = 0; x < counts[0]; x++) {
			Range range = { INFINITY, -INFINITY };
			for (int32_t i = x - reach_x; i <= x + reach_x + 1; i++) {
				const float height = heights_p[z * counts[0] + Math::posmod(i, counts[0])];
				widen(range, { height, height });
			}
			along[z * counts[0] + x] = range;
		}
	}
	for (int32_t z = 0; z < counts[1]; z++) {
		for (int32_t x = 0; x < counts[0]; x++) {
			Range range = { INFINITY, -INFINITY };
			for (int32_t i = z - reach_z; i <= z + reach_z + 1; i++) {
				widen(range, along[Math::posmod(i, counts[1]) * counts[0] + x]);
			}
			ranges_w[z * counts[0] + x] = range;
		}
	}
	range_distance = p_distance;
}

// The rest of a division by the size, and the number of the cell that is in.
static _FORCE_INLINE_ double _locate(double p_place, double p_size, int32_t p_count, int32_t &r_cell) {
	const double part = p_place / p_size;
	int64_t whole = int64_t(part);
	whole -= part < whole ? 1 : 0;
	const double rest = (part - whole) * p_count;
	r_cell = MIN(int32_t(rest), p_count - 1);
	return rest;
}

static _FORCE_INLINE_ int32_t _wrap(int32_t p_number, int32_t p_count) {
	return p_number >= 0 && p_number < p_count ? p_number : int32_t(Math::posmod(p_number, p_count));
}

void PlateProfile::_get_cell(int32_t p_x, int32_t p_z, Vec3d r_corners[4]) const {
	const double sides[2] = { size[0] / counts[0], size[1] / counts[1] };
	const int32_t columns[2] = { _wrap(p_x, counts[0]), _wrap(p_x + 1, counts[0]) };
	const int32_t rows[2] = { _wrap(p_z, counts[1]) * counts[0], _wrap(p_z + 1, counts[1]) * counts[0] };
	const float *heights_p = heights.ptr();
	for (int i = 0; i < 4; i++) {
		const int x = i & 1;
		const int z = i >> 1;
		r_corners[i] = { (p_x + x) * sides[0], heights_p[rows[z] + columns[x]], (p_z + z) * sides[1] };
	}
}

bool PlateProfile::_is_split_at_first(const Vec3d p_corners[4]) {
	return Math::abs(p_corners[0].y - p_corners[3].y) <= Math::abs(p_corners[1].y - p_corners[2].y);
}

double PlateProfile::_get_height(const Vec3d p_corners[4], double p_u, double p_v) {
	const Vec3d *c = p_corners;
	if (_is_split_at_first(c)) {
		return p_u >= p_v ? c[0].y + (c[1].y - c[0].y) * p_u + (c[3].y - c[1].y) * p_v : c[0].y + (c[3].y - c[2].y) * p_u + (c[2].y - c[0].y) * p_v;
	}
	return p_u + p_v <= 1.0 ? c[0].y + (c[1].y - c[0].y) * p_u + (c[2].y - c[0].y) * p_v : c[3].y + (c[2].y - c[3].y) * (1.0 - p_u) + (c[1].y - c[3].y) * (1.0 - p_v);
}

double PlateProfile::get_height(double p_x, double p_z) const {
	if (is_empty()) {
		return 0.0;
	}
	int32_t cell_x;
	int32_t cell_z;
	const double x = _locate(p_x - offset[0], size[0], counts[0], cell_x);
	const double z = _locate(p_z - offset[1], size[1], counts[1], cell_z);
	Vec3d corners[4];
	_get_cell(cell_x, cell_z, corners);
	return _get_height(corners, x - cell_x, z - cell_z);
}

double PlateProfile::get_distance(const Vec3d &p_point, double p_reach, Vec3d &r_normal) const {
	r_normal = { 0.0, 1.0, 0.0 };
	if (is_empty()) {
		return p_point.y;
	}
	if (p_point.y >= p_reach) {
		return p_reach;
	}
	int32_t cell_x;
	int32_t cell_z;
	const double x = _locate(p_point.x - offset[0], size[0], counts[0], cell_x);
	const double z = _locate(p_point.z - offset[1], size[1], counts[1], cell_z);
	if (!ranges.is_empty()) {
		const Range &range = ranges.ptr()[cell_z * counts[0] + cell_x];
		if (p_reach <= range_distance && p_point.y - range.high >= p_reach) {
			return p_reach;
		}
		if (range.low == range.high && Math::abs(p_point.y - range.high) < range_distance) {
			return MIN(p_point.y - range.high, p_reach);
		}
	}
	Vec3d c[4];
	_get_cell(cell_x, cell_z, c);
	const double above = p_point.y - _get_height(c, x - cell_x, z - cell_z);
	const bool is_behind = above < 0.0;
	// The place right below or above is never nearer than the nearest one. A little
	// more, so that this one is found.
	double best = is_behind ? -above * (1.0 + 1e-6) + 1e-12 : p_reach;
	double best_squared = best * best;

	// Around the point, cell by cell and ring by ring, until none can be nearer.
	const double sides[2] = { size[0] / counts[0], size[1] / counts[1] };
	const Vec3d point = { x * sides[0], p_point.y, z * sides[1] };
	const double in_x = point.x - cell_x * sides[0];
	const double in_z = point.z - cell_z * sides[1];
	const auto get_gap = [](int32_t p_cell, double p_in, double p_side) {
		return p_cell > 0 ? p_cell * p_side - p_in : (p_cell < 0 ? p_in - (p_cell + 1) * p_side : 0.0);
	};
	bool found = false;
	Vec3d nearest = point;
	Vec3d side = r_normal;
	for (int32_t ring = 0;; ring++) {
		const double ring_gap = MIN(MIN(get_gap(ring, in_x, sides[0]), get_gap(-ring, in_x, sides[0])), MIN(get_gap(ring, in_z, sides[1]), get_gap(-ring, in_z, sides[1])));
		if (ring_gap >= best) {
			break;
		}
		for (int32_t j = -ring; j <= ring; j++) {
			const double gap_z = get_gap(j, in_z, sides[1]);
			if (gap_z >= best) {
				continue;
			}
			const int32_t step = j == -ring || j == ring ? 1 : ring * 2;
			for (int32_t i = -ring; i <= ring; i += step) {
				const double gap_x = get_gap(i, in_x, sides[0]);
				if (gap_x * gap_x + gap_z * gap_z >= best_squared) {
					continue;
				}
				if (ring > 0) {
					_get_cell(cell_x + i, cell_z + j, c);
				}
				const double low = MIN(MIN(c[0].y, c[1].y), MIN(c[2].y, c[3].y));
				const double high = MAX(MAX(c[0].y, c[1].y), MAX(c[2].y, c[3].y));
				if (point.y - high >= best || low - point.y >= best) {
					continue;
				}
				const bool at_first = _is_split_at_first(c);
				for (int k = 0; k < 2; k++) {
					// All turn the same way, up.
					const Vec3d &from = at_first ? c[0] : c[k == 0 ? 0 : 3];
					const Vec3d &a = at_first ? c[k == 0 ? 3 : 2] : c[k == 0 ? 2 : 1];
					const Vec3d &b = at_first ? c[k == 0 ? 1 : 3] : c[k == 0 ? 1 : 2];
					int region;
					const Vec3d place = find_nearest_on_triangle(from, a, b, point, region);
					const double squared = (point - place).length_squared();
					if (squared < best_squared) {
						best_squared = squared;
						best = Math::sqrt(squared);
						nearest = place;
						side = (a - from).cross(b - from);
						found = true;
					}
				}
			}
		}
	}
	if (!found) {
		return is_behind ? above : p_reach;
	}
	// Right on the profile the side of the triangle has to do.
	r_normal = best > 1e-9 ? (point - nearest) * ((is_behind ? -1.0 : 1.0) / best) : side.normalized();
	return is_behind ? -best : best;
}
