/**************************************************************************/
/*  line_light_storage.cpp                                                */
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

// The line light's part of LightStorage, kept apart from light_storage.cpp so that the fork's diff
// against upstream there stays a handful of hooks.

#include "servers/rendering/line_light_emission.h"
#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"

using namespace RendererRD;

RID LightStorage::line_light_allocate() {
	return light_owner.allocate_rid();
}

void LightStorage::line_light_initialize(RID p_light) {
	_light_initialize(p_light, RSE::LIGHT_LINE);
}

void LightStorage::light_line_set_length(RID p_light, float p_length) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	light->line_length = MAX(p_length, 0.0f);
	// The light's bounds change with it.
	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);
}

float LightStorage::light_line_get_length(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, 0.0);
	return light->line_length;
}

void LightStorage::light_line_set_radius(RID p_light, float p_radius) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	light->line_radius = MAX(p_radius, 0.0f);
	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);
}

float LightStorage::light_line_get_radius(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, 0.0);
	return light->line_radius;
}

void LightStorage::light_line_set_normalize_energy(RID p_light, bool p_enabled) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	light->line_normalize_energy = p_enabled;
}

bool LightStorage::light_line_get_normalize_energy(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, true);
	return light->line_normalize_energy;
}

// The emission angles change the light's bounds, so they bump its version as the length does.
void LightStorage::light_line_set_emission_angle(RID p_light, float p_degrees) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	light->line_emission_angle = CLAMP(p_degrees, 0.0f, 360.0f);
	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);
}

float LightStorage::light_line_get_emission_angle(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, 360.0);
	return light->line_emission_angle;
}

void LightStorage::light_line_set_end_angle(RID p_light, float p_degrees) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	light->line_end_angle = CLAMP(p_degrees, 0.0f, 90.0f);
	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);
}

float LightStorage::light_line_get_end_angle(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, 90.0);
	return light->line_end_angle;
}

void LightStorage::light_line_set_emission_softness(RID p_light, float p_degrees) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	light->line_emission_softness = CLAMP(p_degrees, 0.0f, 90.0f);
}

float LightStorage::light_line_get_emission_softness(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, 10.0);
	return light->line_emission_softness;
}

void LightStorage::_line_light_buffers_create(uint32_t p_light_buffer_size) {
	line_lights = memnew_arr(LightData, max_lights);
	line_light_buffer = RD::get_singleton()->storage_buffer_create(p_light_buffer_size);
	line_light_sort = memnew_arr(LightInstanceDepthSort, max_lights);
}

void LightStorage::_line_light_buffers_free() {
	if (line_light_buffer.is_valid()) {
		RD::get_singleton()->free_rid(line_light_buffer);
		line_light_buffer = RID();
	}

	if (line_lights != nullptr) {
		memdelete_arr(line_lights);
		line_lights = nullptr;
	}

	if (line_light_sort != nullptr) {
		memdelete_arr(line_light_sort);
		line_light_sort = nullptr;
	}
}

void LightStorage::_line_light_sort_add(LightInstance *p_light_instance, Light *p_light, const Transform3D &p_camera_transform) {
	if (line_light_count >= max_lights) {
		return;
	}

	const real_t distance = p_camera_transform.origin.distance_to(p_light_instance->transform.origin);

	if (p_light->distance_fade && distance > p_light->distance_fade_begin + p_light->distance_fade_length) {
		// Out of range, don't draw this light to improve performance.
		return;
	}

	line_light_sort[line_light_count].light_instance = p_light_instance;
	line_light_sort[line_light_count].light = p_light;
	line_light_sort[line_light_count].depth = distance;
	line_light_count++;
}

AABB LightStorage::_get_line_light_aabb(const Light *p_light) const {
	return LineLightEmission::get_local_aabb(p_light->line_length, p_light->line_radius, p_light->param[RSE::LIGHT_PARAM_RANGE], p_light->line_emission_angle, p_light->line_end_angle);
}

void LightStorage::_get_line_light_cluster_box(const Light *p_light, Transform3D &r_transform, Vector2 &r_half_size_xy, float &r_half_size_z) const {
	// The cluster box is the light's bounds, which are not centered on it once its emission is limited.
	// The cluster builder takes the box's center in the transform and its half-size in the area size and
	// the spot aperture (ClusterBuilderRD::add_light()); lights ignore scale.
	AABB box = _get_line_light_aabb(p_light);
	r_transform.origin += r_transform.basis.orthonormalized().xform(box.get_center());
	Vector3 half_size = box.size * 0.5;
	r_half_size_xy = Vector2(half_size.x, half_size.y);
	r_half_size_z = half_size.z;
}

void LightStorage::_fill_line_light_data(LightData &r_light_data, const Light *p_light, const Transform3D &p_light_transform, const Transform3D &p_inverse_transform) {
	// The segment lies along the light's local X axis, centered on its origin; lights ignore scale.
	// `position` already holds the center in view space, and the shader reads:
	//   direction            the segment's axis, a unit vector in view space,
	//   size                 half the segment's length,
	//   inv_spot_attenuation the tube's radius (`cone_attenuation` in the shader).
	Vector3 axis = p_inverse_transform.basis.xform(p_light_transform.basis.get_column(Vector3::AXIS_X)).normalized();
	r_light_data.direction[0] = axis.x;
	r_light_data.direction[1] = axis.y;
	r_light_data.direction[2] = axis.z;

	// A zero length would leave nothing to integrate over; a tiny one is a point light.
	float length = MAX(p_light->line_length, 0.0001f);
	r_light_data.size = length * 0.5;
	r_light_data.inv_spot_attenuation = MAX(p_light->line_radius, 0.0001f);

	// The emission limits: the wedge faces local -Z, in `area_width`, and the shaders read the
	// cosines and sines of its angles as `vec4(pad1, pad2, area_height.x, cone_angle)`, the first
	// two in full precision as they set the wedge's edge. See line_lights_common_inc.glsl.
	Vector3 facing = p_inverse_transform.basis.xform(p_light_transform.basis.get_column(Vector3::AXIS_Z)).normalized() * -1.0;
	r_light_data.area_width[0] = facing.x;
	r_light_data.area_width[1] = facing.y;
	r_light_data.area_width[2] = facing.z;
	Vector4 cones = LineLightEmission::get_cones(p_light->line_emission_angle, p_light->line_end_angle, p_light->line_emission_softness);
	r_light_data.pad1 = cones.x;
	r_light_data.pad2 = cones.y;
	r_light_data.area_height[0] = cones.z;
	r_light_data.cos_spot_angle = cones.w;

	if (p_light->line_normalize_energy) {
		// The colour is the intensity per meter of the segment. Spreading the light's energy over its
		// length keeps the total the same at any length, and matches an omni light far away.
		r_light_data.color[0] /= length;
		r_light_data.color[1] /= length;
		r_light_data.color[2] /= length;
	}
}

void LightStorage::_fill_line_light_shadow_data(LightData &r_light_data, const Light *p_light, const Transform3D &p_light_transform, const Transform3D &p_inverse_transform, const Rect2 &p_atlas_rect, const Vector2i &p_omni_offset) {
	// An omni light's dual paraboloid, rendered from the segment's center (line_lights_inc.glsl).
	Transform3D proj = (p_inverse_transform * p_light_transform).inverse();
	RendererRD::MaterialStorage::store_transform(proj, r_light_data.shadow_matrix);

	// No PCSS: `size` holds half the segment's length, not a light size. Blur is PCF, as for an omni
	// light without a size.
	r_light_data.soft_shadow_size = 0.0;
	r_light_data.soft_shadow_scale *= RendererSceneRenderRD::get_singleton()->shadows_quality_radius_get();

	// `direction` holds the axis, so the offset to the +Z half goes in `area_height`, past the emission
	// limit `_fill_line_light_data()` keeps in its x. With only the -Z half drawn it is zero, and the
	// shader mirrors into that half as an area light's does.
	const bool back_half = LineLightEmission::shadow_needs_back_half(p_light->line_emission_angle);
	r_light_data.area_height[1] = back_half ? p_omni_offset.x * float(p_atlas_rect.size.width) : 0.0;
	r_light_data.area_height[2] = back_half ? p_omni_offset.y * float(p_atlas_rect.size.height) : 0.0;
}
