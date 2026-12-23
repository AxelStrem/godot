/**************************************************************************/
/*  field_mesher.h                                                        */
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

#include "core/math/vector3i.h"
#include "core/templates/hash_map.h"

namespace ClosedMeshInternal {

// Turns samples on a lattice into a closed mesh, by dual marching cubes: a
// vertex for each patch of surface in a cell of the lattice, and a polygon round
// each of its edges that the surface crosses.
//
// The mesh is closed whatever the samples are. A side of a polygon stands for
// the line in which the surface crosses a face of a cell, so it has exactly one
// polygon on either side. Two cells share only one face, so two sides can have
// the same two ends only if both lines on one face join the same two patches;
// those get a vertex of their own in the middle. A diagonal joins cells that
// share nothing but the edge the polygon goes round.
class FieldMesher {
public:
	static constexpr int BLOCK = 8;
	static constexpr int BLOCK_SAMPLES = BLOCK * BLOCK * BLOCK;
	// The value of samples there is nothing to know about but that they are
	// outside. The surface passes through the sample beside one.
	static constexpr float FAR_OUTSIDE = 1e30f;
	// Half a gigabyte of samples, and a table of a quarter of that.
	static constexpr int64_t MAX_BLOCKS = 1 << 18;
	static constexpr int64_t MAX_TABLE = 1 << 25;

	struct Patch {
		// In cells, from the first sample of the lattice.
		Vec3d position;
		int32_t block;
		// Where the mean of the crossings may be moved to: the bounds of the
		// cell, less a margin.
		Vec3d low, high;
		// Whether to move it at all.
		bool movable;
	};

private:
	struct CellCase {
		uint8_t patch_count = 0;
		// The patch each crossed edge is part of. Edge `axis * 4 + u + v * 2`
		// goes along `axis` at the corner u, v of the next two axes.
		int8_t patch_of[12];
		// The faces, `axis * 2 + side`, whose two lines are of one patch.
		uint8_t doubled_faces = 0;
	};
	struct Cells {
		uint8_t cases[BLOCK_SAMPLES];
		int32_t first_patch[BLOCK_SAMPLES];
	};
	struct ActiveCell {
		int32_t block;
		int32_t index;
	};

	CellCase cell_cases[256];

	Vector3i table_size;
	LocalVector<int32_t> table;
	LocalVector<Vector3i> block_positions;
	LocalVector<float> values;
	// A bit for each sample, set inside the solid.
	LocalVector<uint8_t> inside;

	LocalVector<int32_t> cells_of; // By block, -1 where no surface passes.
	LocalVector<Cells> cells;
	LocalVector<ActiveCell> active;
	HashMap<uint64_t, int32_t> middles;

	int32_t _find_block(int p_x, int p_y, int p_z) const {
		if (p_x < 0 || p_y < 0 || p_z < 0 || p_x >= table_size.x || p_y >= table_size.y || p_z >= table_size.z) {
			return -1;
		}
		return table[p_x + table_size.x * (p_y + table_size.y * p_z)];
	}
	static int _index(const Vector3i &p_sample) {
		return (p_sample.x & (BLOCK - 1)) + BLOCK * ((p_sample.y & (BLOCK - 1)) + BLOCK * (p_sample.z & (BLOCK - 1)));
	}
	float _get_value(const Vector3i &p_sample) const;
	double _get_crossing(const Vector3i &p_inside, const Vector3i &p_outside) const;
	int32_t _get_middle(const Vector3i &p_face, int p_axis, const Vector3i &p_inside, const Vector3i &p_outside);
	void _find_patches(int32_t p_block);
	void _add_polygon(const Vector3i &p_cell, int p_axis, bool p_inside_first);
	void _add_triangle(int32_t p_a, int32_t p_b, int32_t p_c);

public:
	LocalVector<Patch> patches;
	// Further vertices, numbered on from the patches.
	LocalVector<Vec3d> extra_vertices;
	LocalVector<int32_t> triangles;

	// The size in blocks. False if it is too large.
	bool set_size(const Vector3i &p_blocks);
	const Vector3i &get_size() const { return table_size; }
	// Blocks that are not added are outside. Each has to be added only once, and
	// one that has a sample inside needs its neighbors, those across an edge or a
	// corner too, unless its outermost samples on that side are outside.
	int32_t add_block(const Vector3i &p_position);
	uint32_t get_block_count() const { return block_positions.size(); }
	const Vector3i &get_block_position(int32_t p_block) const { return block_positions[p_block]; }
	// Below zero is inside.
	float *get_block_values(int32_t p_block) { return values.ptr() + int64_t(p_block) * BLOCK_SAMPLES; }

	// To be called when all values are there, before the rest.
	void find_inside();
	// Leaves out what does not hang together with any of the given samples by
	// samples side by side.
	void keep_connected(const LocalVector<Vector3i> &p_samples);
	// Finds the patches, which can then be moved.
	void find_patches();
	void find_triangles();
	const Vec3d &get_vertex(int32_t p_id) const { return uint32_t(p_id) < patches.size() ? patches[p_id].position : extra_vertices[p_id - patches.size()]; }

	FieldMesher();
};

} // namespace ClosedMeshInternal
