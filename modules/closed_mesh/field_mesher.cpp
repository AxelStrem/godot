/**************************************************************************/
/*  field_mesher.cpp                                                      */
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

#include "field_mesher.h"

using namespace ClosedMeshInternal;

// How near to a corner of its cell, in cells, a vertex may come. It keeps
// vertices of neighboring cells apart, and so edges from being too short.
static constexpr double MARGIN = 0.02;

FieldMesher::FieldMesher() {
	for (int number = 0; number < 256; number++) {
		CellCase &cell = cell_cases[number];
		int8_t joined[12];
		for (int i = 0; i < 12; i++) {
			joined[i] = -1;
			cell.patch_of[i] = -1;
		}
		int8_t face_edges[6][2] = {};
		bool two_lines[6] = {};
		for (int face = 0; face < 6; face++) {
			const int axis = face / 2;
			const int side = face % 2;
			const int u = (axis + 1) % 3;
			const int v = (axis + 2) % 3;
			// Round the face. Along u, the next axes are v and `axis`; along v
			// they are `axis` and u.
			const int base = side << axis;
			const int corners[4] = { base, base | 1 << u, base | 1 << u | 1 << v, base | 1 << v };
			const int edges[4] = { u * 4 + side * 2, v * 4 + side + 2, u * 4 + 1 + side * 2, v * 4 + side };
			bool in[4];
			int count = 0;
			for (int i = 0; i < 4; i++) {
				in[i] = number >> corners[i] & 1;
			}
			for (int i = 0; i < 4; i++) {
				count += in[i] != in[(i + 1) % 4];
			}
			const auto join = [&](int p_a, int p_b) {
				for (int id : { p_a, p_b }) {
					if (joined[id] == -1) {
						joined[id] = id;
					}
				}
				const int8_t from = joined[p_a];
				const int8_t to = joined[p_b];
				for (int8_t &id : joined) {
					id = id == from ? to : id;
				}
			};
			if (count == 2) {
				int found[2] = {};
				int n = 0;
				for (int i = 0; i < 4; i++) {
					if (in[i] != in[(i + 1) % 4]) {
						found[n++] = edges[i];
					}
				}
				join(found[0], found[1]);
			} else if (count == 4) {
				// Cut off the corners inside, here and in the cell beyond alike.
				two_lines[face] = true;
				int n = 0;
				for (int i = 0; i < 4; i++) {
					if (in[i]) {
						join(edges[i], edges[(i + 3) % 4]);
						face_edges[face][n++] = edges[i];
					}
				}
			}
		}
		int8_t patch_of_name[12];
		for (int8_t &patch : patch_of_name) {
			patch = -1;
		}
		for (int i = 0; i < 12; i++) {
			if (joined[i] == -1) {
				continue;
			}
			int8_t &patch = patch_of_name[joined[i]];
			if (patch == -1) {
				patch = cell.patch_count++;
			}
			cell.patch_of[i] = patch;
		}
		for (int face = 0; face < 6; face++) {
			if (two_lines[face] && cell.patch_of[face_edges[face][0]] == cell.patch_of[face_edges[face][1]]) {
				cell.doubled_faces |= 1 << face;
			}
		}
	}
}

bool FieldMesher::set_size(const Vector3i &p_blocks) {
	const int64_t limit = MAX_TABLE;
	if (p_blocks.x > limit || p_blocks.y > limit || p_blocks.z > limit || int64_t(p_blocks.x) * p_blocks.y > limit || int64_t(p_blocks.x) * p_blocks.y * p_blocks.z > limit) {
		return false;
	}
	table_size = p_blocks;
	table.resize(p_blocks.x * p_blocks.y * p_blocks.z);
	for (int32_t &block : table) {
		block = -1;
	}
	return true;
}

int32_t FieldMesher::add_block(const Vector3i &p_position) {
	const int32_t block = block_positions.size();
	table[p_position.x + table_size.x * (p_position.y + table_size.y * p_position.z)] = block;
	block_positions.push_back(p_position);
	values.resize(values.size() + BLOCK_SAMPLES);
	return block;
}

float FieldMesher::_get_value(const Vector3i &p_sample) const {
	const int32_t block = _find_block(p_sample.x >> 3, p_sample.y >> 3, p_sample.z >> 3);
	return block == -1 ? FAR_OUTSIDE : values[block * BLOCK_SAMPLES + _index(p_sample)];
}

// How far along the edge the surface crosses it, from the end inside.
double FieldMesher::_get_crossing(const Vector3i &p_inside, const Vector3i &p_outside) const {
	const double b = _get_value(p_outside);
	if (b >= FAR_OUTSIDE) {
		return 0.0;
	}
	const double a = _get_value(p_inside);
	return CLAMP(a / (a - b), MARGIN, 1.0 - MARGIN);
}

void FieldMesher::find_inside() {
	const int32_t block_count = block_positions.size();
	inside.resize(block_count * BLOCK * BLOCK);
	for (int32_t row = 0; row < block_count * BLOCK * BLOCK; row++) {
		const float *row_values = values.ptr() + int64_t(row) * BLOCK;
		uint8_t bits = 0;
		for (int x = 0; x < BLOCK; x++) {
			bits |= (row_values[x] < 0.0f) << x;
		}
		inside[row] = bits;
	}
}

void FieldMesher::keep_connected(const LocalVector<Vector3i> &p_samples) {
	LocalVector<uint8_t> kept;
	kept.resize_initialized(inside.size());
	LocalVector<Vector3i> open;
	const auto reach = [&](const Vector3i &p_sample) {
		const int32_t block = _find_block(p_sample.x >> 3, p_sample.y >> 3, p_sample.z >> 3);
		if (block == -1) {
			return;
		}
		const int32_t row = block * BLOCK * BLOCK + (p_sample.y & 7) + (p_sample.z & 7) * BLOCK;
		const uint8_t bit = 1 << (p_sample.x & 7);
		if ((inside[row] & bit) && !(kept[row] & bit)) {
			kept[row] |= bit;
			open.push_back(p_sample);
		}
	};
	for (const Vector3i &sample : p_samples) {
		reach(sample);
	}
	while (!open.is_empty()) {
		const Vector3i sample = open[open.size() - 1];
		open.resize(open.size() - 1);
		for (int axis = 0; axis < 3; axis++) {
			for (int step : { -1, 1 }) {
				Vector3i next = sample;
				next[axis] += step;
				reach(next);
			}
		}
	}
	for (uint32_t row = 0; row < inside.size(); row++) {
		const uint8_t dropped = inside[row] & ~kept[row];
		if (dropped == 0) {
			continue;
		}
		inside[row] = kept[row];
		for (int x = 0; x < BLOCK; x++) {
			if (dropped >> x & 1) {
				values[row * BLOCK + x] = 0.0f;
			}
		}
	}
}

void FieldMesher::find_patches() {
	const int32_t block_count = block_positions.size();
	cells_of.resize(block_count);
	for (int32_t block = 0; block < block_count; block++) {
		cells_of[block] = -1;
		_find_patches(block);
	}
}

void FieldMesher::_find_patches(int32_t p_block) {
	const Vector3i position = block_positions[p_block];
	int32_t around[8];
	for (int i = 0; i < 8; i++) {
		around[i] = _find_block(position.x + (i & 1), position.y + (i >> 1 & 1), position.z + (i >> 2));
	}
	// The samples of the block and the next ones, nine bits to a row.
	uint32_t rows[BLOCK + 1][BLOCK + 1];
	uint32_t any = 0;
	uint32_t all = 0x1ff;
	for (int z = 0; z <= BLOCK; z++) {
		for (int y = 0; y <= BLOCK; y++) {
			const int beyond = (y >> 3) * 2 + (z >> 3) * 4;
			const int row = (y & 7) + (z & 7) * BLOCK;
			uint32_t bits = 0;
			if (around[beyond] != -1) {
				bits = inside[around[beyond] * BLOCK * BLOCK + row];
			}
			if (around[beyond + 1] != -1) {
				bits |= (inside[around[beyond + 1] * BLOCK * BLOCK + row] & 1) << 8;
			}
			rows[z][y] = bits;
			any |= bits;
			all &= bits;
		}
	}
	if (any == 0 || all == 0x1ff) {
		return;
	}

	cells_of[p_block] = cells.size();
	cells.resize(cells.size() + 1);
	Cells &block_cells = cells[cells.size() - 1];
	const Vector3i first_sample = position * BLOCK;
	for (int z = 0; z < BLOCK; z++) {
		for (int y = 0; y < BLOCK; y++) {
			const uint32_t r[4] = { rows[z][y], rows[z][y + 1], rows[z + 1][y], rows[z + 1][y + 1] };
			const uint32_t row_any = r[0] | r[1] | r[2] | r[3];
			if (row_any == 0 || (r[0] & r[1] & r[2] & r[3]) == 0x1ff) {
				continue;
			}
			for (int x = 0; x < BLOCK; x++) {
				const int number = (r[0] >> x & 3) | (r[1] >> x & 3) << 2 | (r[2] >> x & 3) << 4 | (r[3] >> x & 3) << 6;
				if (number == 0 || number == 255) {
					continue;
				}
				const int index = x + BLOCK * (y + BLOCK * z);
				block_cells.cases[index] = number;
				block_cells.first_patch[index] = patches.size();
				active.push_back({ p_block, index });

				const CellCase &cell = cell_cases[number];
				const Vector3i base = first_sample + Vector3i(x, y, z);
				double corner_values[8];
				for (int i = 0; i < 8; i++) {
					corner_values[i] = _get_value(base + Vector3i(i & 1, i >> 1 & 1, i >> 2));
				}
				Vec3d sums[4] = {};
				int counts[4] = {};
				for (int edge = 0; edge < 12; edge++) {
					const int patch = cell.patch_of[edge];
					if (patch == -1) {
						continue;
					}
					const int axis = edge / 4;
					const int from = (edge & 1) << ((axis + 1) % 3) | (edge >> 1 & 1) << ((axis + 2) % 3);
					const double a = corner_values[from];
					const double b = corner_values[from | 1 << axis];
					double along;
					if (a >= FAR_OUTSIDE) {
						along = 1.0;
					} else if (b >= FAR_OUTSIDE) {
						along = 0.0;
					} else {
						along = CLAMP(a / (a - b), MARGIN, 1.0 - MARGIN);
					}
					double at[3] = { double(from & 1), double(from >> 1 & 1), double(from >> 2) };
					at[axis] = along;
					sums[patch] = sums[patch] + Vec3d{ at[0], at[1], at[2] };
					counts[patch]++;
				}
				// Beside samples far outside the surface lies on the last samples
				// before them.
				double low[3] = { MARGIN, MARGIN, MARGIN };
				double high[3] = { 1.0 - MARGIN, 1.0 - MARGIN, 1.0 - MARGIN };
				bool at_end = false;
				for (int axis = 0; axis < 3; axis++) {
					bool far_side[2] = { true, true };
					for (int i = 0; i < 8; i++) {
						far_side[i >> axis & 1] = far_side[i >> axis & 1] && corner_values[i] >= FAR_OUTSIDE;
					}
					if (far_side[0] || far_side[1]) {
						low[axis] = high[axis] = far_side[0] ? 1.0 : 0.0;
						at_end = true;
					}
				}
				const Vec3d corner = { double(base.x), double(base.y), double(base.z) };
				for (int i = 0; i < cell.patch_count; i++) {
					const Vec3d mean = sums[i] * (1.0 / counts[i]);
					Patch patch;
					patch.position = corner + Vec3d{ CLAMP(mean.x, low[0], high[0]), CLAMP(mean.y, low[1], high[1]), CLAMP(mean.z, low[2], high[2]) };
					patch.block = p_block;
					patch.low = corner + Vec3d{ low[0], low[1], low[2] };
					patch.high = corner + Vec3d{ high[0], high[1], high[2] };
					// Two patches of a cell could be moved to one place.
					patch.movable = cell.patch_count == 1 && !at_end;
					patches.push_back(patch);
				}
			}
		}
	}
}

// The vertex in the middle of the line cutting off a corner of a face.
int32_t FieldMesher::_get_middle(const Vector3i &p_face, int p_axis, const Vector3i &p_inside, const Vector3i &p_outside) {
	const int u = (p_axis + 1) % 3;
	const int v = (p_axis + 2) % 3;
	const uint64_t row = uint64_t(table_size.x) * BLOCK;
	const uint64_t sample = p_face.x + row * (p_face.y + uint64_t(table_size.y) * BLOCK * p_face.z);
	const uint64_t key = (sample * 3 + p_axis) * 4 + (p_inside[u] - p_face[u]) + (p_inside[v] - p_face[v]) * 2;
	const int32_t *found = middles.getptr(key);
	if (found) {
		return *found;
	}
	double at[3] = { double(p_inside.x), double(p_inside.y), double(p_inside.z) };
	for (int axis : { u, v }) {
		Vector3i other = p_inside;
		other[axis] = p_face[axis] * 2 + 1 - p_inside[axis];
		at[axis] += (other[axis] - p_inside[axis]) * _get_crossing(p_inside, other) * 0.5;
	}
	const int32_t id = patches.size() + extra_vertices.size();
	extra_vertices.push_back({ at[0], at[1], at[2] });
	middles.insert(key, id);
	return id;
}

void FieldMesher::_add_triangle(int32_t p_a, int32_t p_b, int32_t p_c) {
	triangles.push_back(p_a);
	triangles.push_back(p_b);
	triangles.push_back(p_c);
}

// The polygon round the edge from the first corner of a cell along an axis.
void FieldMesher::_add_polygon(const Vector3i &p_cell, int p_axis, bool p_inside_first) {
	const int u = (p_axis + 1) % 3;
	const int v = (p_axis + 2) % 3;
	Vector3i end = p_cell;
	end[p_axis]++;
	const Vector3i &in = p_inside_first ? p_cell : end;
	const Vector3i &out = p_inside_first ? end : p_cell;

	// Counter-clockwise as seen from the far end of the edge.
	static constexpr int BACK[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
	Vector3i around[4];
	int32_t corners[4];
	const CellCase *kinds[4];
	for (int i = 0; i < 4; i++) {
		around[i] = p_cell;
		around[i][u] -= BACK[i][0];
		around[i][v] -= BACK[i][1];
		const int32_t block = _find_block(around[i].x >> 3, around[i].y >> 3, around[i].z >> 3);
		const Cells &block_cells = cells[cells_of[block]];
		const int index = _index(around[i]);
		kinds[i] = &cell_cases[block_cells.cases[index]];
		corners[i] = block_cells.first_patch[index] + kinds[i]->patch_of[p_axis * 4 + BACK[i][0] + BACK[i][1] * 2];
	}

	int32_t ring[8];
	int count = 0;
	for (int i = 0; i < 4; i++) {
		ring[count++] = corners[i];
		const int next = (i + 1) % 4;
		const int axis = i % 2 == 0 ? u : v;
		// The face lies at the low side of one cell, and the high side of the
		// other.
		const int upper = around[i][axis] > around[next][axis] ? i : next;
		const int lower = upper == i ? next : i;
		if ((kinds[upper]->doubled_faces >> (axis * 2) & 1) && (kinds[lower]->doubled_faces >> (axis * 2 + 1) & 1)) {
			ring[count++] = _get_middle(around[upper], axis, in, out);
		}
	}
	if (!p_inside_first) {
		for (int i = 0; i < count / 2; i++) {
			SWAP(ring[i], ring[count - 1 - i]);
		}
	}

	if (count > 4) {
		double at[3] = { double(in.x), double(in.y), double(in.z) };
		at[p_axis] += (out[p_axis] - in[p_axis]) * _get_crossing(in, out);
		const int32_t center = patches.size() + extra_vertices.size();
		extra_vertices.push_back({ at[0], at[1], at[2] });
		for (int i = 0; i < count; i++) {
			_add_triangle(center, ring[i], ring[(i + 1) % count]);
		}
		return;
	}

	// The diagonal along which the two triangles bend less, or the shorter one if
	// there is little between them.
	const Vec3d p[4] = { patches[ring[0]].position, patches[ring[1]].position, patches[ring[2]].position, patches[ring[3]].position };
	const Vec3d d02 = p[2] - p[0];
	const Vec3d d13 = p[3] - p[1];
	const auto get_bend = [](const Vec3d &p_a, const Vec3d &p_b) {
		const double lengths = p_a.length_squared() * p_b.length_squared();
		return lengths > 0.0 ? p_a.dot(p_b) / Math::sqrt(lengths) : -1.0;
	};
	const double bend02 = get_bend((p[1] - p[0]).cross(d02), d02.cross(p[3] - p[0]));
	const double bend13 = get_bend((p[2] - p[1]).cross(d13), d13.cross(p[0] - p[1]));
	const bool first = Math::abs(bend02 - bend13) > 0.01 ? bend02 > bend13 : d02.length_squared() <= d13.length_squared();
	if (first) {
		_add_triangle(ring[0], ring[1], ring[2]);
		_add_triangle(ring[0], ring[2], ring[3]);
	} else {
		_add_triangle(ring[1], ring[2], ring[3]);
		_add_triangle(ring[1], ring[3], ring[0]);
	}
}

void FieldMesher::find_triangles() {
	triangles.reserve(patches.size() * 6);
	for (const ActiveCell &cell : active) {
		const int number = cells[cells_of[cell.block]].cases[cell.index];
		const Vector3i position = block_positions[cell.block] * BLOCK + Vector3i(cell.index & 7, cell.index >> 3 & 7, cell.index >> 6);
		const bool in = number & 1;
		for (int axis = 0; axis < 3; axis++) {
			if (in != bool(number >> (1 << axis) & 1)) {
				_add_polygon(position, axis, in);
			}
		}
	}
}
