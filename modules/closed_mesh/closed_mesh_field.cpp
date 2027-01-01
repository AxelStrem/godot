/**************************************************************************/
/*  closed_mesh_field.cpp                                                 */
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

#include "closed_mesh_field.h"

#include "field_mesher.h"

#include "core/object/class_db.h"

using namespace ClosedMeshInternal;

// Half the thickness of anything, in cells, is raised to this, a little over half
// the diagonal of a cell. The cells that a line passes through then all have
// their centers inside, so nothing thin comes out in shreds.
static constexpr double MIN_THICKNESS = 0.87;

// How many points that lie one after another are asked about together.
static constexpr uint32_t POINT_CHUNK = 64;

static Vec3d _to_vec3d(const Vector3 &p_v) {
	return { p_v.x, p_v.y, p_v.z };
}

static Vector3 _to_vector3(const Vec3d &p_v) {
	return Vector3(p_v.x, p_v.y, p_v.z);
}

static bool _is_finite(const PackedVector3Array &p_values) {
	for (const Vector3 &value : p_values) {
		if (!value.is_finite()) {
			return false;
		}
	}
	return true;
}

static bool _is_finite(const PackedFloat32Array &p_values) {
	for (float value : p_values) {
		if (!Math::is_finite(value)) {
			return false;
		}
	}
	return true;
}

static LocalVector<Vec3d> _to_points(const PackedVector3Array &p_points) {
	LocalVector<Vec3d> points;
	points.reserve(p_points.size());
	for (const Vector3 &point : p_points) {
		points.push_back(_to_vec3d(point));
	}
	return points;
}

Ref<ClosedMeshField> ClosedMeshField::create_from_segments(const PackedVector3Array &p_starts, const PackedVector3Array &p_ends, const PackedFloat32Array &p_radii, const PackedFloat32Array &p_blends, const PackedInt32Array &p_ids, const PackedFloat32Array &p_flatness, const PackedVector3Array &p_flat_directions, const PackedFloat32Array &p_radius_positions) {
	const int64_t count = p_starts.size();
	const Ref<ClosedMeshField> none;
	ERR_FAIL_COND_V_MSG(count == 0 || p_ends.size() != count, none, vformat("Cannot make a field of %d starts and %d ends: there has to be one of each for every segment.", count, p_ends.size()));
	ERR_FAIL_COND_V_MSG(p_radii.is_empty() || p_radii.size() % count != 0, none, vformat("Cannot make a field of %d segments and %d radii: there have to be as many for each segment.", count, p_radii.size()));
	ERR_FAIL_COND_V_MSG(!p_blends.is_empty() && p_blends.size() != count, none, vformat("Cannot make a field of %d segments and %d blend distances: there has to be one for each segment, or none.", count, p_blends.size()));
	ERR_FAIL_COND_V_MSG(!p_ids.is_empty() && p_ids.size() != count, none, vformat("Cannot make a field of %d segments and %d ids: there has to be one for each segment, or none.", count, p_ids.size()));
	ERR_FAIL_COND_V_MSG(!p_flatness.is_empty() && p_flatness.size() != count, none, vformat("Cannot make a field of %d segments and %d values of flatness: there has to be one for each segment, or none.", count, p_flatness.size()));
	ERR_FAIL_COND_V_MSG(!p_flat_directions.is_empty() && p_flat_directions.size() != count, none, vformat("Cannot make a field of %d segments and %d flat directions: there has to be one for each segment, or none.", count, p_flat_directions.size()));
	ERR_FAIL_COND_V_MSG(!p_radius_positions.is_empty() && p_radius_positions.size() != p_radii.size(), none, vformat("Cannot make a field of %d radii and %d positions for them: there has to be one for each radius, or none.", p_radii.size(), p_radius_positions.size()));
	ERR_FAIL_COND_V_MSG(!_is_finite(p_starts) || !_is_finite(p_ends) || !_is_finite(p_radii) || !_is_finite(p_blends) || !_is_finite(p_flatness) || !_is_finite(p_flat_directions) || !_is_finite(p_radius_positions), none, "Cannot make a field: one of the values is not finite.");

	Ref<ClosedMeshField> field;
	field.instantiate();
	const int radius_count = p_radii.size() / count;
	field->radius_count = radius_count;
	field->segments.reserve(count);
	field->radii.reserve(p_radii.size());
	field->offsets.reserve(p_radii.size());
	for (int64_t i = 0; i < count; i++) {
		Segment segment;
		segment.start = _to_vec3d(p_starts[i]);
		const Vec3d along = _to_vec3d(p_ends[i]) - segment.start;
		segment.length = along.length();
		// A segment without a length is a ball.
		segment.axis = segment.length > 0.0 ? along * (1.0 / segment.length) : Vec3d{ 0.0, 1.0, 0.0 };
		segment.blend = p_blends.is_empty() ? 0.0 : p_blends[i];
		ERR_FAIL_COND_V_MSG(segment.blend < 0.0, none, vformat("Cannot make a field: the blend distance of segment %d is below zero.", i));
		segment.flatness = p_flatness.is_empty() ? 1.0 : p_flatness[i];
		ERR_FAIL_COND_V_MSG(!(segment.flatness > 0.0 && segment.flatness <= 1.0), none, vformat("Cannot make a field: the flatness of segment %d is %f, and has to be above 0 and at most 1.", i, segment.flatness));
		Vec3d flat = p_flat_directions.is_empty() ? Vec3d{ 0.0, 0.0, 0.0 } : _to_vec3d(p_flat_directions[i]).normalized();
		flat = flat - segment.axis * flat.dot(segment.axis);
		segment.flat = flat.length() > 1e-4 ? flat.normalized() : segment.axis.perpendicular();
		segment.id = p_ids.is_empty() ? int32_t(i) : p_ids[i];
		segment.max_radius = 0.0;
		double last = 0.0;
		for (int k = 0; k < radius_count; k++) {
			const int64_t at = i * radius_count + k;
			const double radius = p_radii[at];
			ERR_FAIL_COND_V_MSG(radius < 0.0, none, vformat("Cannot make a field: a radius of segment %d is below zero.", i));
			double position = radius_count > 1 ? double(k) / (radius_count - 1) : 0.0;
			if (!p_radius_positions.is_empty()) {
				position = p_radius_positions[at];
				ERR_FAIL_COND_V_MSG(position < last || position > 1.0, none, vformat("Cannot make a field: the radius positions of segment %d have to go up from 0 to 1.", i));
				last = position;
			}
			field->offsets.push_back(position * segment.length);
			field->radii.push_back(radius);
			segment.max_radius = MAX(segment.max_radius, radius);
		}
		field->second_blend = MAX(field->second_blend, MIN(field->max_blend, segment.blend));
		field->max_blend = MAX(field->max_blend, segment.blend);
		field->segments.push_back(segment);
	}
	return field;
}

Ref<ClosedMeshField> ClosedMeshField::create_from_grid(const PackedFloat32Array &p_samples, const Vector3i &p_dimensions, double p_cell_size, double p_level) {
	const Ref<ClosedMeshField> none;
	ERR_FAIL_COND_V_MSG(p_dimensions.x < 2 || p_dimensions.y < 2 || p_dimensions.z < 2, none, "Cannot make a field of a grid with less than 2 samples along an axis.");
	// Compare the parts first, so that the product cannot overflow.
	const int64_t size = p_samples.size();
	const bool fits = p_dimensions.x <= size && p_dimensions.y <= size && p_dimensions.z <= size && int64_t(p_dimensions.x) * p_dimensions.y <= size;
	ERR_FAIL_COND_V_MSG(!fits || int64_t(p_dimensions.x) * p_dimensions.y * p_dimensions.z != size, none, vformat("Cannot make a field of %d samples for a grid of %d x %d x %d.", size, p_dimensions.x, p_dimensions.y, p_dimensions.z));
	ERR_FAIL_COND_V_MSG(!(p_cell_size > 0.0) || !Math::is_finite(p_cell_size) || !Math::is_finite(p_level), none, "Cannot make a field: the cell size of a grid has to be above zero, and its level finite.");
	ERR_FAIL_COND_V_MSG(!_is_finite(p_samples), none, "Cannot make a field: one of the samples is not finite.");
	Ref<ClosedMeshField> field;
	field.instantiate();
	field->is_grid = true;
	field->samples = p_samples;
	field->dimensions = p_dimensions;
	field->grid_cell_size = p_cell_size;
	field->level = p_level;
	return field;
}

double ClosedMeshField::_get_radius(int32_t p_segment, double p_along, double &r_slope) const {
	const double *at = offsets.ptr() + int64_t(p_segment) * radius_count;
	const double *radius = radii.ptr() + int64_t(p_segment) * radius_count;
	r_slope = 0.0;
	if (p_along <= at[0]) {
		return radius[0];
	}
	for (int k = 1; k < radius_count; k++) {
		if (p_along < at[k]) {
			r_slope = (radius[k] - radius[k - 1]) / (at[k] - at[k - 1]);
			return radius[k - 1] + r_slope * (p_along - at[k - 1]);
		}
	}
	return radius[radius_count - 1];
}

// Zero on the surface of the segment and near to the distance beside it. Never
// less than the distance to a round segment as wide, which `_sample_block` and
// `_find_near` leave segments out by. `_sample_block` works out the same.
double ClosedMeshField::_get_segment_distance(int32_t p_segment, const Vec3d &p_point, double p_min_radius, Vec3d &r_gradient) const {
	const Segment &segment = segments[p_segment];
	const Vec3d from_start = p_point - segment.start;
	const double along = CLAMP(from_start.dot(segment.axis), 0.0, segment.length);
	const Vec3d out = from_start - segment.axis * along;
	double slope;
	double radius = _get_radius(p_segment, along, slope);
	const double thickness = MAX(radius * segment.flatness, p_min_radius);
	if (radius < p_min_radius) {
		radius = p_min_radius;
		slope = 0.0;
	}
	const double squared = out.length_squared();
	const double length = Math::sqrt(squared);
	if (length == 0.0) {
		r_gradient = segment.flat;
		return -thickness;
	}
	const double round = length - radius;
	if (thickness < radius) {
		const double stretch = (radius * radius) / (thickness * thickness);
		const double thin = out.dot(segment.flat);
		const double ellipse_squared = squared + thin * thin * (stretch - 1.0);
		const double ellipse = Math::sqrt(ellipse_squared);
		const double steepness = Math::sqrt(squared + thin * thin * (stretch * stretch - 1.0)) / ellipse;
		const double flat = (ellipse - radius) / steepness;
		if (flat >= round) {
			r_gradient = ((out + segment.flat * (thin * (stretch - 1.0))) * (1.0 / ellipse) - segment.axis * slope) * (1.0 / steepness);
			return flat;
		}
	}
	r_gradient = out * (1.0 / length) - segment.axis * slope;
	return round;
}

// The segments one after another, each joined to those before it by a smooth
// minimum that reaches only as far as the blend distance.
ClosedMeshField::Value ClosedMeshField::_get_segments_value(const Vec3d &p_point, const int32_t *p_near, uint32_t p_near_count, double p_min_radius) const {
	Value result = { FieldMesher::FAR_OUTSIDE, { 0.0, 0.0, 0.0 }, p_near_count > 0 ? p_near[0] : 0 };
	double blend = 0.0;
	double least = Math::INF;
	for (uint32_t i = 0; i < p_near_count; i++) {
		const int32_t id = p_near[i];
		Vec3d gradient;
		const double distance = _get_segment_distance(id, p_point, p_min_radius, gradient);
		if (distance < least) {
			least = distance;
			result.nearest = id;
		}
		const double reach = MIN(blend, segments[id].blend);
		const double difference = Math::abs(distance - result.value);
		const double overlap = difference < reach ? (reach - difference) / reach : 0.0;
		const double share = distance < result.value ? 1.0 - overlap * 0.5 : overlap * 0.5;
		result.value = MIN(distance, result.value) - overlap * overlap * reach * 0.25;
		result.gradient = result.gradient * (1.0 - share) + gradient * share;
		blend = blend * (1.0 - share) + segments[id].blend * share;
	}
	return result;
}

// `p_rounding` is how far off the distances may be that are held against these,
// for their size.
ClosedMeshField::Bounds ClosedMeshField::_get_bounds(int32_t p_segment, const Vec3d &p_center, double p_spread, double p_min_radius, double p_rounding) const {
	const Segment &segment = segments[p_segment];
	const Vec3d from_start = p_center - segment.start;
	const double along = CLAMP(from_start.dot(segment.axis), 0.0, segment.length);
	const double distance = (from_start - segment.axis * along).length();
	const double spread = p_spread + (distance + p_spread + segment.length + segment.max_radius) * p_rounding;
	// The radii beside the ball.
	const double from = MAX(along - spread, 0.0);
	const double to = MIN(along + spread, segment.length);
	double slope;
	const double from_radius = _get_radius(p_segment, from, slope);
	const double to_radius = _get_radius(p_segment, to, slope);
	double least = MIN(from_radius, to_radius);
	double most = MAX(from_radius, to_radius);
	for (int k = 0; k < radius_count; k++) {
		const double at = offsets[int64_t(p_segment) * radius_count + k];
		if (at >= from && at <= to) {
			const double radius = radii[int64_t(p_segment) * radius_count + k];
			least = MIN(least, radius);
			most = MAX(most, radius);
		}
	}
	// The distance to something flat is between those to round segments as wide
	// and as thin.
	return { p_segment, distance - spread - MAX(most, p_min_radius), distance + spread - MAX(least * segment.flatness, p_min_radius) };
}

// Leaves out the segments that change nothing in `_get_segments_value`, not by a
// bit, at any point of the ball the bounds are for. It goes by their order, as the
// joining does: one that is itself too far to matter can still come between two
// others and keep them from flowing into each other.
void ClosedMeshField::_leave_out_idle(LocalVector<Bounds> &r_bounds) const {
	// The value only ever goes down, so a segment does nothing if it is further
	// than one before it by its blend distance.
	uint32_t count = 0;
	double least = Math::INF;
	for (const Bounds &bounds : r_bounds) {
		if (bounds.low > least + segments[bounds.segment].blend) {
			continue;
		}
		least = MIN(least, bounds.high);
		r_bounds[count++] = bounds;
	}
	// Joining takes the value no further below a distance than the join reaches.
	// A segment nearer than all that by its own reach takes the place of all
	// before it.
	uint32_t first = 0;
	double value = Math::INF;
	double blend = 0.0;
	for (uint32_t i = 0; i < count; i++) {
		const Bounds &bounds = r_bounds[i];
		const double own_blend = segments[bounds.segment].blend;
		if (bounds.high + MIN(own_blend, blend) < value) {
			first = i;
			value = Math::INF;
			blend = 0.0;
		}
		value = MIN(value, bounds.low - MIN(own_blend, second_blend));
		blend = MAX(blend, own_blend);
	}
	for (uint32_t i = first; i < count; i++) {
		r_bounds[i - first] = r_bounds[i];
	}
	r_bounds.resize(count - first);
}

// The segments that can matter to any of the points: to the value there, or to
// the weights.
void ClosedMeshField::_find_near(const Vec3d *p_points, uint32_t p_count, bool p_for_weights, LocalVector<int32_t> &r_near) const {
	r_near.clear();
	Vec3d center = { 0.0, 0.0, 0.0 };
	for (uint32_t i = 0; i < p_count; i++) {
		center = center + p_points[i] * (1.0 / p_count);
	}
	double spread = 0.0;
	for (uint32_t i = 0; i < p_count; i++) {
		spread = MAX(spread, (p_points[i] - center).length());
	}
	LocalVector<double> distances;
	distances.reserve(segments.size());
	double least = Math::INF;
	for (const Segment &segment : segments) {
		const Vec3d from_start = center - segment.start;
		const double distance = (from_start - segment.axis * CLAMP(from_start.dot(segment.axis), 0.0, segment.length)).length();
		distances.push_back(distance);
		least = MIN(least, distance);
	}
	LocalVector<Bounds> near_bounds;
	double least_high = Math::INF;
	for (uint32_t i = 0; i < segments.size(); i++) {
		// Beyond one blend distance from the nearest a segment does nothing by
		// itself, and beyond three nothing through those between them. The
		// second is as far as `_get_weights` looks.
		const double reach = MAX(max_blend * 3.0, segments[i].blend + segments[i].max_radius);
		if (distances[i] - segments[i].max_radius <= least + spread * 2.0 + reach) {
			near_bounds.push_back(_get_bounds(i, center, spread, 0.0, 1e-9));
			least_high = MIN(least_high, near_bounds[near_bounds.size() - 1].high);
		}
	}
	if (!p_for_weights) {
		_leave_out_idle(near_bounds);
	}
	for (const Bounds &bounds : near_bounds) {
		const Segment &segment = segments[bounds.segment];
		if (!p_for_weights || bounds.low <= least_high + segment.blend + segment.max_radius) {
			r_near.push_back(bounds.segment);
		}
	}
}

// The loops of `_sample_block`, over all the samples of a block at once. They
// are written without branches and apart from each other, so that compilers turn
// them into vector instructions.

static constexpr int SAMPLES = FieldMesher::BLOCK_SAMPLES;

struct BlockSegment {
	// From the start of the segment to the middle of the block.
	float offset[3];
	float axis[3];
	float flat[3];
	float length;
};

// How far along the segment each sample is, the square of how far off it, and how
// much of that is the way it is thin.
static void _place_samples(const BlockSegment &p_segment, const float *p_steps, float *r_alongs, float *r_squares, float *r_thins) {
	const float ox = p_segment.offset[0];
	const float ax = p_segment.axis[0];
	const float ay = p_segment.axis[1];
	const float az = p_segment.axis[2];
	const float fx = p_segment.flat[0];
	const float fy = p_segment.flat[1];
	const float fz = p_segment.flat[2];
	const float length = p_segment.length;
	for (int row = 0; row < SAMPLES / FieldMesher::BLOCK; row++) {
		const float py = p_segment.offset[1] + p_steps[row % FieldMesher::BLOCK];
		const float pz = p_segment.offset[2] + p_steps[row / FieldMesher::BLOCK];
		float *__restrict alongs = r_alongs + row * FieldMesher::BLOCK;
		float *__restrict squares = r_squares + row * FieldMesher::BLOCK;
		float *__restrict thins = r_thins + row * FieldMesher::BLOCK;
		for (int x = 0; x < FieldMesher::BLOCK; x++) {
			const float px = ox + p_steps[x];
			float along = px * ax + py * ay + pz * az;
			along = along > 0.0f ? along : 0.0f;
			along = along < length ? along : length;
			alongs[x] = along;
			const float qx = px - along * ax;
			const float qy = py - along * ay;
			const float qz = pz - along * az;
			squares[x] = qx * qx + qy * qy + qz * qz;
			thins[x] = qx * fx + qy * fy + qz * fz;
		}
	}
}

// Sets the radius of the samples further along than `p_from`.
static void _widen_samples(const float *__restrict p_alongs, float p_from, float p_from_radius, float p_slope, float p_to, float p_to_radius, float *__restrict r_radii) {
	for (int i = 0; i < SAMPLES; i++) {
		const float radius = p_alongs[i] < p_to ? p_from_radius + p_slope * (p_alongs[i] - p_from) : p_to_radius;
		r_radii[i] = p_alongs[i] > p_from ? radius : r_radii[i];
	}
}

static void _measure_round(const float *__restrict p_squares, const float *__restrict p_radii, float p_min_radius, float *__restrict r_distances) {
	for (int i = 0; i < SAMPLES; i++) {
		const float radius = p_radii[i] > p_min_radius ? p_radii[i] : p_min_radius;
		r_distances[i] = Math::sqrt(p_squares[i]) - radius;
	}
}

static void _measure_flat(const float *__restrict p_squares, const float *__restrict p_thins, const float *__restrict p_radii, float p_flatness, float p_min_radius, float *__restrict r_distances) {
	for (int i = 0; i < SAMPLES; i++) {
		const float radius = p_radii[i] > p_min_radius ? p_radii[i] : p_min_radius;
		const float flattened = p_radii[i] * p_flatness;
		const float thickness = flattened > p_min_radius ? flattened : p_min_radius;
		const float stretch = (radius * radius) / (thickness * thickness);
		const float thin = p_thins[i] * p_thins[i];
		// The least number keeps a sample on the axis from dividing by zero.
		const float ellipse_squared = p_squares[i] + thin * (stretch - 1.0f) + 1e-30f;
		const float steepness_squared = p_squares[i] + thin * (stretch * stretch - 1.0f) + 1e-30f;
		const float ellipse = Math::sqrt(ellipse_squared);
		const float flat = (ellipse - radius) * ellipse / Math::sqrt(steepness_squared);
		const float round = Math::sqrt(p_squares[i]) - radius;
		r_distances[i] = flat > round ? flat : round;
	}
}

static void _join_samples(const float *__restrict p_distances, float p_blend, float p_limit, float *__restrict r_values, float *__restrict r_blends) {
	for (int i = 0; i < SAMPLES; i++) {
		const float distance = p_distances[i] < p_limit ? p_distances[i] : FieldMesher::FAR_OUTSIDE;
		const float value = r_values[i];
		const float blend = r_blends[i];
		const float reach = blend < p_blend ? blend : p_blend;
		const float least = distance < value ? distance : value;
		const float most = distance < value ? value : distance;
		const float gap = reach - (most - least);
		const float overlap = (gap > 0.0f ? gap : 0.0f) / (reach > 1e-30f ? reach : 1e-30f);
		const float half = overlap * 0.5f;
		const float share = distance < value ? 1.0f - half : half;
		r_values[i] = least - overlap * overlap * reach * 0.25f;
		r_blends[i] = blend * (1.0f - share) + p_blend * share;
	}
}

// Does what `_get_segments_value` does for all the samples of a block, but in
// single precision from the middle of the block.
void ClosedMeshField::_sample_block(const Vec3d &p_first, double p_cell_size, const int32_t *p_near, uint32_t p_near_count, double p_limit, float *r_values) const {
	const double half = (FieldMesher::BLOCK - 1) * 0.5;
	const Vec3d center = p_first + Vec3d{ half, half, half } * p_cell_size;
	const float min_radius = MIN_THICKNESS * p_cell_size;
	float steps[FieldMesher::BLOCK];
	for (int i = 0; i < FieldMesher::BLOCK; i++) {
		steps[i] = (i - half) * p_cell_size;
	}
	float blends[SAMPLES];
	for (int i = 0; i < SAMPLES; i++) {
		r_values[i] = FieldMesher::FAR_OUTSIDE;
		blends[i] = 0.0f;
	}
	float alongs[SAMPLES];
	float squares[SAMPLES];
	float thins[SAMPLES];
	float sample_radii[SAMPLES];
	float distances[SAMPLES];
	for (uint32_t n = 0; n < p_near_count; n++) {
		const Segment &segment = segments[p_near[n]];
		const Vec3d offset = center - segment.start;
		BlockSegment placed;
		placed.offset[0] = offset.x;
		placed.offset[1] = offset.y;
		placed.offset[2] = offset.z;
		placed.axis[0] = segment.axis.x;
		placed.axis[1] = segment.axis.y;
		placed.axis[2] = segment.axis.z;
		placed.flat[0] = segment.flat.x;
		placed.flat[1] = segment.flat.y;
		placed.flat[2] = segment.flat.z;
		placed.length = segment.length;
		_place_samples(placed, steps, alongs, squares, thins);

		const double *at = offsets.ptr() + int64_t(p_near[n]) * radius_count;
		const double *radius = radii.ptr() + int64_t(p_near[n]) * radius_count;
		for (float &sample_radius : sample_radii) {
			sample_radius = radius[0];
		}
		for (int k = 1; k < radius_count; k++) {
			const double slope = at[k] > at[k - 1] ? (radius[k] - radius[k - 1]) / (at[k] - at[k - 1]) : 0.0;
			_widen_samples(alongs, at[k - 1], radius[k - 1], slope, at[k], radius[k], sample_radii);
		}
		if (segment.flatness == 1.0) {
			_measure_round(squares, sample_radii, min_radius, distances);
		} else {
			_measure_flat(squares, thins, sample_radii, segment.flatness, min_radius, distances);
		}
		_join_samples(distances, segment.blend, p_limit, r_values, blends);
	}
}

double ClosedMeshField::_get_sample(int p_x, int p_y, int p_z) const {
	const int x = CLAMP(p_x, 0, dimensions.x - 1);
	const int y = CLAMP(p_y, 0, dimensions.y - 1);
	const int z = CLAMP(p_z, 0, dimensions.z - 1);
	return level - samples[x + int64_t(dimensions.x) * (y + int64_t(dimensions.y) * z)];
}

// Between samples, both the values and their differences are interpolated, so
// that normals do not jump from cell to cell.
ClosedMeshField::Value ClosedMeshField::_get_grid_value(const Vec3d &p_point) const {
	const Vec3d scaled = p_point * (1.0 / grid_cell_size);
	const double at[3] = { scaled.x, scaled.y, scaled.z };
	int base[3];
	double part[3];
	double beyond = 0.0;
	for (int i = 0; i < 3; i++) {
		const double inside = CLAMP(at[i], 0.0, double(dimensions[i] - 1));
		beyond += (at[i] - inside) * (at[i] - inside);
		base[i] = MIN(int(inside), dimensions[i] - 2);
		part[i] = inside - base[i];
	}
	Value result = { 0.0, { 0.0, 0.0, 0.0 }, 0 };
	for (int i = 0; i < 8; i++) {
		const int x = base[0] + (i & 1);
		const int y = base[1] + (i >> 1 & 1);
		const int z = base[2] + (i >> 2);
		const double weight = (i & 1 ? part[0] : 1.0 - part[0]) * (i >> 1 & 1 ? part[1] : 1.0 - part[1]) * (i >> 2 ? part[2] : 1.0 - part[2]);
		if (weight == 0.0) {
			continue;
		}
		result.value += _get_sample(x, y, z) * weight;
		// Differences go over one cell at the border and two elsewhere.
		const double scale_x = x > 0 && x < dimensions.x - 1 ? 0.5 : 1.0;
		const double scale_y = y > 0 && y < dimensions.y - 1 ? 0.5 : 1.0;
		const double scale_z = z > 0 && z < dimensions.z - 1 ? 0.5 : 1.0;
		result.gradient = result.gradient + Vec3d{ (_get_sample(x + 1, y, z) - _get_sample(x - 1, y, z)) * scale_x, (_get_sample(x, y + 1, z) - _get_sample(x, y - 1, z)) * scale_y, (_get_sample(x, y, z + 1) - _get_sample(x, y, z - 1)) * scale_z } * weight;
	}
	result.gradient = result.gradient * (1.0 / grid_cell_size);
	if (beyond > 0.0) {
		result.value = MAX(result.value, 0.0) + Math::sqrt(beyond) * grid_cell_size;
	}
	return result;
}

Vec3d ClosedMeshField::_get_normal(const Value &p_value, const Vec3d &p_point) const {
	Vec3d normal = p_value.gradient.normalized();
	if (is_grid) {
		// Where the solid is closed at the border, the field does not say so.
		const double close = grid_cell_size * 1e-3;
		const double at[3] = { p_point.x, p_point.y, p_point.z };
		double wall[3] = { 0.0, 0.0, 0.0 };
		bool found = false;
		for (int i = 0; i < 3; i++) {
			const double end = (dimensions[i] - 1) * grid_cell_size;
			if (at[i] < close || at[i] > end - close) {
				wall[i] = at[i] < close ? -1.0 : 1.0;
				found = true;
			}
		}
		if (found && _get_grid_value({ CLAMP(p_point.x, 0.0, (dimensions.x - 1) * grid_cell_size), CLAMP(p_point.y, 0.0, (dimensions.y - 1) * grid_cell_size), CLAMP(p_point.z, 0.0, (dimensions.z - 1) * grid_cell_size) }).value < 0.0) {
			normal = Vec3d{ wall[0], wall[1], wall[2] }.normalized();
		}
	}
	return normal.length_squared() > 0.0 ? normal : Vec3d{ 0.0, 1.0, 0.0 };
}

void ClosedMeshField::_get_normals(const Vec3d *p_points, uint32_t p_count, Vector3 *r_normals) const {
	LocalVector<int32_t> near_segments;
	for (uint32_t i = 0; i < p_count; i++) {
		if (is_grid) {
			r_normals[i] = _to_vector3(_get_normal(_get_grid_value(p_points[i]), p_points[i]));
			continue;
		}
		if (i % POINT_CHUNK == 0) {
			_find_near(p_points + i, MIN(POINT_CHUNK, p_count - i), false, near_segments);
		}
		r_normals[i] = _to_vector3(_get_normal(_get_segments_value(p_points[i], near_segments.ptr(), near_segments.size(), 0.0), p_points[i]));
	}
}

// A segment counts for less the further it is behind the nearest one, and for
// nothing once that is more than its width and blend distance together. So the
// change from one to the next is about as long as they are thick.
void ClosedMeshField::_get_weights(const Vec3d *p_points, uint32_t p_count, int p_weight_count, int32_t *r_ids, float *r_weights) const {
	struct Share {
		int32_t id;
		double weight;
	};
	LocalVector<int32_t> near_segments;
	LocalVector<double> distances;
	LocalVector<Share> shares;
	for (uint32_t i = 0; i < p_count; i++) {
		int32_t *ids = r_ids + int64_t(i) * p_weight_count;
		float *weights = r_weights + int64_t(i) * p_weight_count;
		for (int k = 0; k < p_weight_count; k++) {
			ids[k] = 0;
			weights[k] = 0.0f;
		}
		if (is_grid) {
			weights[0] = 1.0f;
			continue;
		}
		if (i % POINT_CHUNK == 0) {
			_find_near(p_points + i, MIN(POINT_CHUNK, p_count - i), true, near_segments);
			distances.resize(near_segments.size());
		}
		double least = Math::INF;
		for (uint32_t n = 0; n < near_segments.size(); n++) {
			Vec3d gradient;
			distances[n] = _get_segment_distance(near_segments[n], p_points[i], 0.0, gradient);
			least = MIN(least, distances[n]);
		}
		shares.clear();
		for (uint32_t n = 0; n < near_segments.size(); n++) {
			const Segment &segment = segments[near_segments[n]];
			const double behind = distances[n] - least;
			const double reach = segment.blend + segment.max_radius;
			if (behind > 0.0 && behind >= reach) {
				continue;
			}
			const double part = behind > 0.0 ? 1.0 - behind / reach : 1.0;
			const double weight = part * part;
			uint32_t at = 0;
			while (at < shares.size() && shares[at].id != segment.id) {
				at++;
			}
			if (at == shares.size()) {
				shares.push_back({ segment.id, weight });
			} else {
				// Several segments of one id are one bone.
				shares[at].weight = MAX(shares[at].weight, weight);
			}
		}
		// The greatest first, and of equals the first segment.
		const int count = MIN(p_weight_count, int(shares.size()));
		double sum = 0.0;
		for (int k = 0; k < count; k++) {
			uint32_t best = k;
			for (uint32_t n = k + 1; n < shares.size(); n++) {
				if (shares[n].weight > shares[best].weight) {
					best = n;
				}
			}
			const Share share = shares[best];
			for (uint32_t n = best; n > uint32_t(k); n--) {
				shares[n] = shares[n - 1];
			}
			shares[k] = share;
			sum += share.weight;
		}
		for (int k = 0; k < count; k++) {
			ids[k] = shares[k].id;
			weights[k] = shares[k].weight / sum;
		}
	}
}

Ref<ClosedMesh> ClosedMeshField::_create_segments_mesh(double p_cell_size) const {
	const Ref<ClosedMesh> none;
	const double min_radius = MIN_THICKNESS * p_cell_size;
	// Samples further than this from a segment need not know of it. Those beside
	// the surface are never further than a blend distance and a cell.
	const double limit = max_blend * 1.5 + p_cell_size * 2.0;
	const double block_size = p_cell_size * FieldMesher::BLOCK;
	// From the middle of a block to its corners, and a little more for rounding.
	const double block_radius = p_cell_size * ((FieldMesher::BLOCK - 1) * 0.5 * Math::sqrt(3.0) + 0.01);

	Vec3d low = { Math::INF, Math::INF, Math::INF };
	Vec3d high = { -Math::INF, -Math::INF, -Math::INF };
	const auto get_box = [&](const Segment &p_segment, Vec3d &r_low, Vec3d &r_high) {
		const double reach = MAX(p_segment.max_radius, min_radius) + limit;
		const Vec3d end = p_segment.start + p_segment.axis * p_segment.length;
		r_low = { MIN(p_segment.start.x, end.x) - reach, MIN(p_segment.start.y, end.y) - reach, MIN(p_segment.start.z, end.z) - reach };
		r_high = { MAX(p_segment.start.x, end.x) + reach, MAX(p_segment.start.y, end.y) + reach, MAX(p_segment.start.z, end.z) + reach };
	};
	for (const Segment &segment : segments) {
		Vec3d segment_low;
		Vec3d segment_high;
		get_box(segment, segment_low, segment_high);
		low = { MIN(low.x, segment_low.x), MIN(low.y, segment_low.y), MIN(low.z, segment_low.z) };
		high = { MAX(high.x, segment_high.x), MAX(high.y, segment_high.y), MAX(high.z, segment_high.z) };
	}
	const Vec3d first = { Math::floor(low.x / p_cell_size), Math::floor(low.y / p_cell_size), Math::floor(low.z / p_cell_size) };
	const Vec3d size = (high - first * p_cell_size) * (1.0 / block_size);
	const double max_size = FieldMesher::MAX_TABLE;
	FieldMesher mesher;
	ERR_FAIL_COND_V_MSG(!(size.x < max_size && size.y < max_size && size.z < max_size) || !mesher.set_size(Vector3i(int(size.x) + 1, int(size.y) + 1, int(size.z) + 1)), none, vformat("Cannot make a mesh: cells of %f are too small for segments that spread this far.", p_cell_size));

	const auto get_first_sample = [&](const Vector3i &p_block) {
		return (first + Vec3d{ double(p_block.x), double(p_block.y), double(p_block.z) } * FieldMesher::BLOCK) * p_cell_size;
	};

	// Which segments each block needs, in their order.
	struct Pair {
		int32_t block;
		int32_t segment;
	};
	LocalVector<Pair> pairs;
	const Vector3i &table_size = mesher.get_size();
	LocalVector<int32_t> block_at;
	block_at.resize(table_size.x * table_size.y * table_size.z);
	for (int32_t &block : block_at) {
		block = -1;
	}
	for (uint32_t i = 0; i < segments.size(); i++) {
		const Segment &segment = segments[i];
		Vec3d segment_low;
		Vec3d segment_high;
		get_box(segment, segment_low, segment_high);
		const Vec3d from = (segment_low - first * p_cell_size) * (1.0 / block_size);
		const Vec3d to = (segment_high - first * p_cell_size) * (1.0 / block_size);
		const double reach = MAX(segment.max_radius, min_radius) + limit + block_radius;
		const double middle = (FieldMesher::BLOCK - 1) * 0.5 * p_cell_size;
		for (int z = MAX(0, int(from.z)); z <= MIN(table_size.z - 1, int(to.z)); z++) {
			for (int y = MAX(0, int(from.y)); y <= MIN(table_size.y - 1, int(to.y)); y++) {
				for (int x = MAX(0, int(from.x)); x <= MIN(table_size.x - 1, int(to.x)); x++) {
					const Vec3d from_start = get_first_sample(Vector3i(x, y, z)) + Vec3d{ middle, middle, middle } - segment.start;
					const Vec3d out = from_start - segment.axis * CLAMP(from_start.dot(segment.axis), 0.0, segment.length);
					if (out.length_squared() > reach * reach) {
						continue;
					}
					int32_t &block = block_at[x + table_size.x * (y + table_size.y * z)];
					if (block == -1) {
						ERR_FAIL_COND_V_MSG(mesher.get_block_count() >= FieldMesher::MAX_BLOCKS, none, vformat("Cannot make a mesh: cells of %f are too small for segments of this size.", p_cell_size));
						block = mesher.add_block(Vector3i(x, y, z));
					}
					pairs.push_back({ block, int32_t(i) });
				}
			}
		}
	}
	const uint32_t block_count = mesher.get_block_count();
	LocalVector<uint32_t> near_from;
	near_from.resize_initialized(block_count + 1);
	for (const Pair &pair : pairs) {
		near_from[pair.block + 1]++;
	}
	for (uint32_t i = 0; i < block_count; i++) {
		near_from[i + 1] += near_from[i];
	}
	LocalVector<uint32_t> filled(near_from);
	LocalVector<int32_t> near_segments;
	near_segments.resize(pairs.size());
	for (const Pair &pair : pairs) {
		near_segments[filled[pair.block]++] = pair.segment;
	}

	// Of those, leave out the ones that do nothing in the block.
	LocalVector<Bounds> near_bounds;
	// The same for each eighth of a block.
	constexpr int PART = FieldMesher::BLOCK / 2;
	LocalVector<uint32_t> part_from;
	part_from.reserve(block_count * 8 + 1);
	LocalVector<int32_t> part_segments;
	LocalVector<Bounds> part_bounds;
	LocalVector<bool> is_sampled;
	LocalVector<int32_t> sampled_segments;
	uint32_t kept = 0;
	uint32_t next_from = 0;
	for (uint32_t i = 0; i < block_count; i++) {
		const uint32_t from = next_from;
		next_from = near_from[i + 1];
		const Vec3d first_sample = get_first_sample(mesher.get_block_position(i));
		// The cells of the block and those beside them, which hold all polygons
		// with a corner in the block.
		const double middle = FieldMesher::BLOCK * 0.5 * p_cell_size;
		const Vec3d center = first_sample + Vec3d{ middle, middle, middle };
		const double spread = p_cell_size * ((FieldMesher::BLOCK * 0.5 + 1.0) * Math::sqrt(3.0) + 0.01);
		near_bounds.clear();
		bool outside = true;
		int32_t around = -1;
		for (uint32_t k = from; k < next_from; k++) {
			const Bounds bounds = _get_bounds(near_segments[k], center, spread, min_radius, 1e-6);
			outside = outside && bounds.low > MIN(segments[bounds.segment].blend, second_blend);
			if (bounds.high < 0.0) {
				around = bounds.segment;
			}
			near_bounds.push_back(bounds);
		}
		// Where no surface passes, only the side matters.
		if (outside) {
			near_bounds.clear();
		} else if (around != -1) {
			near_bounds.clear();
			near_bounds.push_back({ around, 0.0, 0.0 });
		} else {
			_leave_out_idle(near_bounds);
		}
		near_from[i] = kept;
		for (const Bounds &bounds : near_bounds) {
			near_segments[kept++] = bounds.segment;
		}

		is_sampled.clear();
		is_sampled.resize_initialized(near_bounds.size());
		for (int part = 0; part < 8; part++) {
			part_from.push_back(part_segments.size());
			const Vec3d part_center = first_sample + Vec3d{ (part & 1) + 0.5, (part >> 1 & 1) + 0.5, (part >> 2) + 0.5 } * (PART * p_cell_size);
			const double part_spread = p_cell_size * (PART * 0.5 * Math::sqrt(3.0) + 0.01);
			part_bounds.clear();
			for (const Bounds &bounds : near_bounds) {
				part_bounds.push_back(_get_bounds(bounds.segment, part_center, part_spread, min_radius, 1e-6));
			}
			_leave_out_idle(part_bounds);
			// What is left is in the same order.
			uint32_t at = 0;
			for (const Bounds &bounds : part_bounds) {
				part_segments.push_back(bounds.segment);
				while (near_bounds[at].segment != bounds.segment) {
					at++;
				}
				is_sampled[at] = true;
			}
		}
		// A segment that does nothing in one part does no harm there either.
		sampled_segments.clear();
		for (uint32_t k = 0; k < near_bounds.size(); k++) {
			if (is_sampled[k]) {
				sampled_segments.push_back(near_bounds[k].segment);
			}
		}
		_sample_block(first_sample, p_cell_size, sampled_segments.ptr(), sampled_segments.size(), limit, mesher.get_block_values(i));
	}
	near_from[block_count] = kept;
	part_from.push_back(part_segments.size());
	mesher.find_inside();
	// Along the thin rim of something flat a sample can be inside by itself. The
	// samples nearest to the middle of a segment are all inside and hang together,
	// so what does not hang on to one is such a crumb.
	LocalVector<Vector3i> starts;
	starts.reserve(segments.size());
	for (const Segment &segment : segments) {
		const Vec3d at = segment.start * (1.0 / p_cell_size) - first;
		starts.push_back(Vector3i(int(at.x + 0.5), int(at.y + 0.5), int(at.z + 0.5)));
	}
	mesher.keep_connected(starts);
	mesher.find_patches();
	ERR_FAIL_COND_V_MSG(mesher.patches.is_empty(), none, "Cannot make a mesh: the field has no solid.");

	const auto to_space = [&](const Vec3d &p_position) {
		return (first + p_position) * p_cell_size;
	};
	LocalVector<int32_t> nearest;
	nearest.reserve(mesher.patches.size());
	for (FieldMesher::Patch &patch : mesher.patches) {
		// The eighth of the block that its cell is in.
		const Vector3i &block = mesher.get_block_position(patch.block);
		const Vec3d in_block = patch.low * (1.0 / PART) - Vec3d{ double(block.x), double(block.y), double(block.z) } * 2.0;
		const int part = (in_block.x >= 1.0 ? 1 : 0) + (in_block.y >= 1.0 ? 2 : 0) + (in_block.z >= 1.0 ? 4 : 0);
		const uint32_t *from = part_from.ptr() + patch.block * 8 + part;
		// Two steps towards the surface.
		int32_t patch_nearest = 0;
		for (int step = 0; step < 2; step++) {
			const Value value = _get_segments_value(to_space(patch.position), part_segments.ptr() + from[0], from[1] - from[0], min_radius);
			patch_nearest = value.nearest;
			const double squared = value.gradient.length_squared();
			if (!patch.movable || squared < 1e-6) {
				break;
			}
			const Vec3d moved = patch.position - value.gradient * (value.value / (squared * p_cell_size));
			patch.position = { CLAMP(moved.x, patch.low.x, patch.high.x), CLAMP(moved.y, patch.low.y, patch.high.y), CLAMP(moved.z, patch.low.z, patch.high.z) };
		}
		nearest.push_back(patch_nearest);
	}
	mesher.find_triangles();

	Ref<ClosedMesh> mesh;
	mesh.instantiate();
	const uint32_t vertex_count = mesher.patches.size() + mesher.extra_vertices.size();
	mesh->vertices.resize_uninitialized(vertex_count);
	Vec3d *vertices_w = mesh->vertices.ptrw();
	for (uint32_t i = 0; i < vertex_count; i++) {
		vertices_w[i] = to_space(mesher.get_vertex(i));
	}
	mesh->triangles.resize_uninitialized(mesher.triangles.size());
	memcpy(mesh->triangles.ptrw(), mesher.triangles.ptr(), sizeof(int32_t) * mesher.triangles.size());

	LocalVector<int32_t> kinds;
	kinds.reserve(mesher.triangles.size() / 3);
	const int32_t patch_count = mesher.patches.size();
	for (uint32_t i = 0; i < mesher.triangles.size(); i += 3) {
		const int32_t *corners = mesher.triangles.ptr() + i;
		// Some corner is a patch, as no two of the others are neighbors in a
		// polygon but for its center.
		int32_t patch = -1;
		bool alike = true;
		for (int k = 0; k < 3; k++) {
			if (corners[k] >= patch_count) {
				alike = false;
			} else if (patch == -1) {
				patch = corners[k];
			} else {
				alike = alike && nearest[corners[k]] == nearest[patch];
			}
		}
		int32_t segment = nearest[patch];
		if (!alike) {
			const uint32_t *from = near_from.ptr() + mesher.patches[patch].block;
			segment = _get_segments_value((vertices_w[corners[0]] + vertices_w[corners[1]] + vertices_w[corners[2]]) * (1.0 / 3.0), near_segments.ptr() + from[0], from[1] - from[0], min_radius).nearest;
		}
		kinds.push_back(segments[segment].id);
	}
	mesh->_set_rows(kinds.ptr(), nullptr, 0);
	return mesh;
}

Ref<ClosedMesh> ClosedMeshField::_create_grid_mesh() const {
	const Ref<ClosedMesh> none;
	constexpr int SIZE = FieldMesher::BLOCK;
	// One more sample all round, which is outside.
	const int64_t size[3] = { (int64_t(dimensions.x) + 2 + SIZE - 1) / SIZE, (int64_t(dimensions.y) + 2 + SIZE - 1) / SIZE, (int64_t(dimensions.z) + 2 + SIZE - 1) / SIZE };
	FieldMesher mesher;
	ERR_FAIL_COND_V_MSG(size[0] * size[1] * size[2] > FieldMesher::MAX_BLOCKS || !mesher.set_size(Vector3i(size[0], size[1], size[2])), none, vformat("Cannot make a mesh: a grid of %d x %d x %d samples is too large.", dimensions.x, dimensions.y, dimensions.z));
	const float *samples_r = samples.ptr();
	for (int z = 0; z < size[2]; z++) {
		for (int y = 0; y < size[1]; y++) {
			for (int x = 0; x < size[0]; x++) {
				float *values = mesher.get_block_values(mesher.add_block(Vector3i(x, y, z)));
				for (int i = 0; i < FieldMesher::BLOCK_SAMPLES; i += SIZE) {
					const int64_t sample_y = y * SIZE + (i / SIZE) % SIZE - 1;
					const int64_t sample_z = z * SIZE + i / (SIZE * SIZE) - 1;
					const bool row_out = sample_y < 0 || sample_y >= dimensions.y || sample_z < 0 || sample_z >= dimensions.z;
					const int64_t row = dimensions.x * (sample_y + dimensions.y * sample_z);
					for (int k = 0; k < SIZE; k++) {
						const int64_t sample_x = x * SIZE + k - 1;
						if (row_out || sample_x < 0 || sample_x >= dimensions.x) {
							values[i + k] = FieldMesher::FAR_OUTSIDE;
							continue;
						}
						const double sample = samples_r[row + sample_x];
						// The sign is that of the comparison, however little
						// the two differ.
						const float value = CLAMP(level - sample, -1e29, 1e29);
						values[i + k] = sample > level ? MIN(value, -1e-30f) : MAX(value, 0.0f);
					}
				}
			}
		}
	}
	mesher.find_inside();
	mesher.find_patches();
	ERR_FAIL_COND_V_MSG(mesher.patches.is_empty(), none, "Cannot make a mesh: no sample of the grid is above the level.");

	for (FieldMesher::Patch &patch : mesher.patches) {
		if (!patch.movable) {
			continue;
		}
		// The first sample is a cell further in than that of the mesher.
		const Vector3i base = Vector3i(int(patch.position.x), int(patch.position.y), int(patch.position.z)) - Vector3i(1, 1, 1);
		double corners[8];
		for (int i = 0; i < 8; i++) {
			corners[i] = _get_sample(base.x + (i & 1), base.y + (i >> 1 & 1), base.z + (i >> 2));
		}
		for (int step = 0; step < 2; step++) {
			const double x = patch.position.x - 1.0 - base.x;
			const double y = patch.position.y - 1.0 - base.y;
			const double z = patch.position.z - 1.0 - base.z;
			// Along x, then y, then z.
			double value[4];
			double slope_x[4];
			for (int i = 0; i < 4; i++) {
				slope_x[i] = corners[i * 2 + 1] - corners[i * 2];
				value[i] = corners[i * 2] + slope_x[i] * x;
			}
			const double low = value[0] + (value[1] - value[0]) * y;
			const double high = value[2] + (value[3] - value[2]) * y;
			const double slope_low = slope_x[0] + (slope_x[1] - slope_x[0]) * y;
			const double slope_high = slope_x[2] + (slope_x[3] - slope_x[2]) * y;
			const Vec3d gradient = { slope_low + (slope_high - slope_low) * z, (value[1] - value[0]) * (1.0 - z) + (value[3] - value[2]) * z, high - low };
			const double squared = gradient.length_squared();
			if (!(squared > 0.0)) {
				break;
			}
			const Vec3d moved = patch.position - gradient * ((low + (high - low) * z) / squared);
			if (!moved.is_finite()) {
				break;
			}
			patch.position = { CLAMP(moved.x, patch.low.x, patch.high.x), CLAMP(moved.y, patch.low.y, patch.high.y), CLAMP(moved.z, patch.low.z, patch.high.z) };
		}
	}
	mesher.find_triangles();

	Ref<ClosedMesh> mesh;
	mesh.instantiate();
	const uint32_t vertex_count = mesher.patches.size() + mesher.extra_vertices.size();
	mesh->vertices.resize_uninitialized(vertex_count);
	Vec3d *vertices_w = mesh->vertices.ptrw();
	for (uint32_t i = 0; i < vertex_count; i++) {
		vertices_w[i] = (mesher.get_vertex(i) - Vec3d{ 1.0, 1.0, 1.0 }) * grid_cell_size;
	}
	mesh->triangles.resize_uninitialized(mesher.triangles.size());
	memcpy(mesh->triangles.ptrw(), mesher.triangles.ptr(), sizeof(int32_t) * mesher.triangles.size());
	mesh->rows.resize_initialized(mesher.triangles.size() / 3);
	mesh->row_kinds.push_back(0);
	return mesh;
}

Ref<ClosedMesh> ClosedMeshField::create_mesh(double p_cell_size) const {
	if (is_grid) {
		ERR_FAIL_COND_V_MSG(p_cell_size != 0.0 && !Math::is_equal_approx(p_cell_size, grid_cell_size), Ref<ClosedMesh>(), "A field made of a grid has the cells of the grid, and cannot be given a cell size.");
		return _create_grid_mesh();
	}
	ERR_FAIL_COND_V_MSG(segments.is_empty(), Ref<ClosedMesh>(), "This field is empty. Make one with create_from_segments or create_from_grid.");
	ERR_FAIL_COND_V_MSG(!(p_cell_size > 0.0) || !Math::is_finite(p_cell_size), Ref<ClosedMesh>(), "A field made of segments needs a cell size above zero.");
	return _create_segments_mesh(p_cell_size);
}

PackedFloat64Array ClosedMeshField::get_distances(const PackedVector3Array &p_points) const {
	PackedFloat64Array distances;
	ERR_FAIL_COND_V_MSG(!is_grid && segments.is_empty(), distances, "This field is empty.");
	ERR_FAIL_COND_V_MSG(!_is_finite(p_points), distances, "One of the points is not finite.");
	const LocalVector<Vec3d> points = _to_points(p_points);
	distances.resize_uninitialized(points.size());
	double *distances_w = distances.ptrw();
	LocalVector<int32_t> near_segments;
	for (uint32_t i = 0; i < points.size(); i++) {
		if (is_grid) {
			distances_w[i] = _get_grid_value(points[i]).value;
			continue;
		}
		if (i % POINT_CHUNK == 0) {
			_find_near(points.ptr() + i, MIN(POINT_CHUNK, points.size() - i), false, near_segments);
		}
		distances_w[i] = _get_segments_value(points[i], near_segments.ptr(), near_segments.size(), 0.0).value;
	}
	return distances;
}

PackedVector3Array ClosedMeshField::get_normals(const PackedVector3Array &p_points) const {
	PackedVector3Array normals;
	ERR_FAIL_COND_V_MSG(!is_grid && segments.is_empty(), normals, "This field is empty.");
	ERR_FAIL_COND_V_MSG(!_is_finite(p_points), normals, "One of the points is not finite.");
	const LocalVector<Vec3d> points = _to_points(p_points);
	normals.resize_uninitialized(points.size());
	_get_normals(points.ptr(), points.size(), normals.ptrw());
	return normals;
}

Dictionary ClosedMeshField::get_weights(const PackedVector3Array &p_points, int p_count) const {
	Dictionary result;
	ERR_FAIL_COND_V_MSG(!is_grid && segments.is_empty(), result, "This field is empty.");
	ERR_FAIL_COND_V_MSG(p_count < 1 || p_count > 64, result, "Between 1 and 64 weights can be asked for at each point.");
	ERR_FAIL_COND_V_MSG(!_is_finite(p_points), result, "One of the points is not finite.");
	const LocalVector<Vec3d> points = _to_points(p_points);
	PackedInt32Array ids;
	PackedFloat32Array weights;
	ids.resize_uninitialized(int64_t(points.size()) * p_count);
	weights.resize_uninitialized(int64_t(points.size()) * p_count);
	_get_weights(points.ptr(), points.size(), p_count, ids.ptrw(), weights.ptrw());
	result["ids"] = ids;
	result["weights"] = weights;
	return result;
}

Array ClosedMeshField::get_render_arrays(const Ref<ClosedMesh> &p_mesh, const PackedInt32Array &p_flat_kinds, int p_weight_count) const {
	Array arrays;
	ERR_FAIL_COND_V(p_mesh.is_null(), arrays);
	ERR_FAIL_COND_V_MSG(!is_grid && segments.is_empty(), arrays, "This field is empty.");
	ERR_FAIL_COND_V_MSG(p_weight_count != 0 && p_weight_count != 4 && p_weight_count != 8, arrays, "A vertex can have 4 or 8 weights, or 0 for none.");
	if (p_weight_count > 0) {
		for (const Segment &segment : segments) {
			ERR_FAIL_COND_V_MSG(segment.id < 0, arrays, vformat("The segment id %d is below zero, and cannot be the number of a bone.", segment.id));
		}
	}
	const ClosedMesh &mesh = **p_mesh;

	LocalVector<bool> is_flat;
	is_flat.reserve(mesh.row_kinds.size());
	for (int32_t kind : mesh.row_kinds) {
		is_flat.push_back(p_flat_kinds.has(kind));
	}
	// Smooth triangles share vertices, which keep their order; flat ones have
	// their own after them.
	LocalVector<int32_t> vertex_map;
	vertex_map.resize_initialized(mesh.vertices.size());
	const uint32_t triangle_count = mesh.rows.size();
	const int32_t *corners = mesh.triangles.ptr();
	uint32_t flat_count = 0;
	for (uint32_t t = 0; t < triangle_count; t++) {
		if (is_flat[mesh.rows[t]]) {
			flat_count++;
			continue;
		}
		for (int k = 0; k < 3; k++) {
			vertex_map[corners[t * 3 + k]] = 1;
		}
	}
	LocalVector<Vec3d> points;
	points.reserve(mesh.vertices.size() + flat_count * 3);
	for (uint32_t i = 0; i < vertex_map.size(); i++) {
		if (vertex_map[i]) {
			vertex_map[i] = points.size();
			points.push_back(mesh.vertices[i]);
		}
	}
	const uint32_t smooth_count = points.size();
	PackedInt32Array indices;
	indices.resize_uninitialized(int64_t(triangle_count) * 3);
	int32_t *indices_w = indices.ptrw();
	for (uint32_t t = 0; t < triangle_count; t++) {
		const bool flat = is_flat[mesh.rows[t]];
		for (int k = 0; k < 3; k++) {
			// Front faces are clockwise in the engine.
			const int32_t corner = corners[t * 3 + (3 - k) % 3];
			if (flat) {
				indices_w[t * 3 + k] = points.size();
				points.push_back(mesh.vertices[corner]);
			} else {
				indices_w[t * 3 + k] = vertex_map[corner];
			}
		}
	}

	PackedVector3Array vertices;
	PackedVector3Array normals;
	vertices.resize_uninitialized(points.size());
	normals.resize_uninitialized(points.size());
	Vector3 *vertices_w = vertices.ptrw();
	Vector3 *normals_w = normals.ptrw();
	for (uint32_t i = 0; i < points.size(); i++) {
		vertices_w[i] = _to_vector3(points[i]);
	}
	_get_normals(points.ptr(), smooth_count, normals_w);
	for (uint32_t i = smooth_count; i < points.size(); i += 3) {
		const Vec3d normal = (points[i + 2] - points[i]).cross(points[i + 1] - points[i]).normalized();
		// A triangle of no area covers nothing, but its normal has to be one.
		const Vector3 flat_normal = normal.length_squared() > 0.0 ? _to_vector3(normal) : Vector3(0, 1, 0);
		for (int k = 0; k < 3; k++) {
			normals_w[i + k] = flat_normal;
		}
	}
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = vertices;
	arrays[Mesh::ARRAY_NORMAL] = normals;
	arrays[Mesh::ARRAY_INDEX] = indices;
	if (p_weight_count > 0) {
		PackedInt32Array bones;
		PackedFloat32Array weights;
		bones.resize_uninitialized(int64_t(points.size()) * p_weight_count);
		weights.resize_uninitialized(int64_t(points.size()) * p_weight_count);
		_get_weights(points.ptr(), points.size(), p_weight_count, bones.ptrw(), weights.ptrw());
		arrays[Mesh::ARRAY_BONES] = bones;
		arrays[Mesh::ARRAY_WEIGHTS] = weights;
	}
	return arrays;
}

void ClosedMeshField::_bind_methods() {
	ClassDB::bind_static_method("ClosedMeshField", D_METHOD("create_from_segments", "starts", "ends", "radii", "blends", "ids", "flatness", "flat_directions", "radius_positions"), &ClosedMeshField::create_from_segments, DEFVAL(PackedFloat32Array()), DEFVAL(PackedInt32Array()), DEFVAL(PackedFloat32Array()), DEFVAL(PackedVector3Array()), DEFVAL(PackedFloat32Array()));
	ClassDB::bind_static_method("ClosedMeshField", D_METHOD("create_from_grid", "samples", "dimensions", "cell_size", "level"), &ClosedMeshField::create_from_grid, DEFVAL(0.0));

	ClassDB::bind_method(D_METHOD("create_mesh", "cell_size"), &ClosedMeshField::create_mesh, DEFVAL(0.0));
	ClassDB::bind_method(D_METHOD("get_distances", "points"), &ClosedMeshField::get_distances);
	ClassDB::bind_method(D_METHOD("get_normals", "points"), &ClosedMeshField::get_normals);
	ClassDB::bind_method(D_METHOD("get_weights", "points", "count"), &ClosedMeshField::get_weights, DEFVAL(4));
	ClassDB::bind_method(D_METHOD("get_render_arrays", "mesh", "flat_kinds", "weight_count"), &ClosedMeshField::get_render_arrays, DEFVAL(PackedInt32Array()), DEFVAL(0));
}
