// Line lights: a segment of light with a thin tube around it, point-like across its axis.
//
// The segment lies along `direction`, centred on `position`; `size` is half its length and
// `cone_attenuation` the tube's radius. `color` is the intensity per metre of the segment.
//
// Diffuse is the exact clamped-cosine integral over the segment, clipped to the surface's horizon.
// It is written as a vector irradiance F, so that N.F is the irradiance and light_compute() sees an
// ordinary light from normalize(F) with an attenuation of |F|: exact for Lambert, and Burley, the
// wrap and the toon models get a sensible direction to work with.
//
// Specular is a point light at the representative point (Karis 2013, "Real Shading in Unreal
// Engine 4"): the point of the segment nearest the reflection ray, moved towards the ray by the
// tube's radius, with the energy normalised for the segment's length and the tube's radius.
//
// The emission limits (line_light_emission()) scale both, and are tested first, so that a pixel outside
// the light's wedge or beyond its end angle costs little more than the range test.

#include "line_lights_common_inc.glsl"

#ifndef SHADOWS_DISABLED
// The shadow is an omni light's dual paraboloid, rendered from the segment's centre: hard and slightly
// wrong near the ends of a long light, as an area light's is near its edges, but enough to stop light
// passing through walls. The offset to the +Z paraboloid is in `area_height.yz`, as `direction` holds
// the axis; it is zero when the emission wedge leaves nothing on the +Z side and only the -Z half was
// drawn, and the lookup then mirrors into it as an area light's does. Depth is normalised to the range
// from the centre, the range plus half the length (LightStorage::_fill_line_light_shadow_data()).
half line_light_shadow(uint idx, vec3 vertex, hvec3 normal) {
	if (line_lights.data[idx].shadow_opacity <= 0.001) {
		return half(1.0);
	}

	vec2 texel_size = scene_data_block.data.shadow_atlas_pixel_size;
	vec4 uv_rect = line_lights.data[idx].atlas_rect;
	uv_rect.xy += texel_size;
	uv_rect.zw -= texel_size * 2.0;
	vec2 flip_offset = vec2(line_lights.data[idx].area_height.yz);

	vec3 local_vert = (line_lights.data[idx].shadow_matrix * vec4(vertex, 1.0)).xyz;
	float shadow_len = length(local_vert);
	vec3 shadow_dir = normalize(local_vert);

	vec3 local_normal = normalize(mat3(line_lights.data[idx].shadow_matrix) * vec3(normal));
	vec3 normal_bias = local_normal * line_lights.data[idx].shadow_normal_bias * (1.0 - abs(dot(local_normal, shadow_dir)));

	vec3 shadow_sample = normalize(shadow_dir + normal_bias);
	if (shadow_sample.z >= 0.0) {
		uv_rect.xy += flip_offset;
		flip_offset *= -1.0;
	}

	shadow_sample.z = 1.0 + abs(shadow_sample.z);
	vec2 pos = shadow_sample.xy / shadow_sample.z;
	float inv_center_range = 1.0 / (1.0 / line_lights.data[idx].inv_radius + line_lights.data[idx].size);
	float depth = 1.0 - (shadow_len - line_lights.data[idx].shadow_bias) * inv_center_range;
	return mix(half(1.0), sample_omni_pcf_shadow(shadow_atlas, line_lights.data[idx].soft_shadow_scale / shadow_sample.z, pos, uv_rect, flip_offset, depth, scene_data_block.data.taa_frame_count), half(line_lights.data[idx].shadow_opacity));
}
#endif

void light_process_line(uint idx, vec3 vertex, hvec3 eye_vec, hvec3 normal, hvec3 f0, half roughness, half metallic, hvec3 albedo, inout half alpha, vec2 screen_uv, hvec3 energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
		hvec3 backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
		hvec4 transmittance_color,
		half transmittance_depth,
		half transmittance_boost,
#endif
#ifdef LIGHT_RIM_USED
		half rim, half rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
		half clearcoat, half clearcoat_roughness, hvec3 vertex_normal,
#endif
#ifdef LIGHT_ANISOTROPY_USED
		hvec3 binormal, hvec3 tangent, half anisotropy,
#endif
		inout hvec3 diffuse_light, inout hvec3 specular_light) {
	vec3 axis = line_lights.data[idx].direction;
	float half_length = line_lights.data[idx].size;
	float tube_radius = line_lights.data[idx].cone_attenuation;
	float inv_range = line_lights.data[idx].inv_radius;
	float decay = line_lights.data[idx].attenuation;

	// Coordinates relative to the shaded point: x along the axis, h across it.
	vec3 to_center = line_lights.data[idx].position - vertex;
	float x_center = dot(to_center, axis);
	float x_a = x_center - half_length;
	float x_b = x_center + half_length;
	vec3 to_axis = to_center - axis * x_center;
	float h = length(to_axis);

	// The range is measured from the nearest point of the segment, with an omni light's window.
	float x_near = clamp(0.0, x_a, x_b);
	float d_near = sqrt(h * h + x_near * x_near);
	float window = d_near * inv_range;
	window *= window;
	window *= window;
	window = max(1.0 - window, 0.0);
	window *= window;
	if (window <= 0.0) {
		return;
	}

	// The emission limits: `area_width` holds the wedge's middle, and the cosines and sines of its
	// angles are spread over the fields left free (LightStorage::_fill_line_light_data()).
	window *= line_light_emission(-to_axis, h, x_near, d_near, vec3(line_lights.data[idx].area_width), vec4(line_lights.data[idx].pad[0], line_lights.data[idx].pad[1], line_lights.data[idx].area_height.x, line_lights.data[idx].cone_angle));
	if (window <= 0.0) {
		return;
	}

#ifndef SHADOWS_DISABLED
	window *= float(line_light_shadow(idx, vertex, normal));
	if (window <= 0.0) {
		return;
	}
#endif

	vec3 n = vec3(normal);

	// Diffuse: clip the segment to the part above the surface's horizon, then integrate.
	// N.(Q - P) is linear along the axis, so one test per endpoint finds the part to keep.
	float n_across = dot(n, to_axis);
	float n_along = dot(n, axis);
	float f_a = n_across + x_a * n_along;
	float f_b = n_across + x_b * n_along;

	vec3 irradiance = vec3(0.0);
	if (f_a > 0.0 || f_b > 0.0) {
		if (f_a < 0.0 || f_b < 0.0) {
			float x_horizon = x_a + (x_b - x_a) * (f_a / (f_a - f_b));
			if (f_a < 0.0) {
				x_a = x_horizon;
			} else {
				x_b = x_horizon;
			}
		}

		// Inside the tube the light is not a line any more: hold the distance at its radius,
		// which also keeps the integral finite next to the axis.
		float h_eff = max(h, tube_radius);
		vec3 across = h > 1e-6 ? to_axis / h : vec3(0.0);
		float r_a = sqrt(h_eff * h_eff + x_a * x_a);
		float r_b = sqrt(h_eff * h_eff + x_b * x_b);
		irradiance = across * ((x_b / r_b - x_a / r_a) / h_eff) + axis * (1.0 / r_a - 1.0 / r_b);
	}

	// The integral falls off as an inverse square, which is a decay of 2; other decays bend it
	// relative to that, as they bend an omni light's.
	float falloff = window * pow(max(d_near, 0.0001), 2.0 - decay);
	float irradiance_length = length(irradiance);
	vec3 diffuse_dir = irradiance_length > 0.0 ? irradiance / irradiance_length : normalize(to_center);
	half diffuse_attenuation = half(min(irradiance_length * falloff, 60000.0));

	hvec3 color = hvec3(line_lights.data[idx].color);
	half specular_amount = half(line_lights.data[idx].specular_amount);

#ifdef LIGHT_TRANSMITTANCE_USED
	half transmittance_z = transmittance_depth; // No shadow, so no transmittance depth either.
#endif

#if defined(LIGHT_CODE_USED) || defined(SPECULAR_TOON)
	// A custom light() and toon specular see one light, from the diffuse direction: two calls would
	// run the user's code twice, and toon specular writes into the diffuse light.
	half diffuse_specular_amount = specular_amount;
#else
	half diffuse_specular_amount = half(0.0);
#endif

	light_compute(normal, hvec3(diffuse_dir), eye_vec, half(0.0), color, false, diffuse_attenuation, f0, roughness, metallic, diffuse_specular_amount, albedo, alpha, screen_uv, energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
			backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
			transmittance_color,
			transmittance_depth,
			transmittance_boost,
			transmittance_z,
#endif
#ifdef LIGHT_RIM_USED
			rim * diffuse_attenuation, rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
			clearcoat, clearcoat_roughness, vertex_normal,
#endif
#ifdef LIGHT_ANISOTROPY_USED
			binormal, tangent, anisotropy,
#endif
			diffuse_light,
			specular_light);

#if !defined(LIGHT_CODE_USED) && !defined(SPECULAR_TOON) && !defined(SPECULAR_DISABLED)
	if (roughness <= half(0.0) || specular_amount <= half(0.0)) {
		return;
	}

	// Specular: the representative point.
	vec3 r = reflect(-vec3(eye_vec), n);
	vec3 seg_start = to_center - axis * half_length;
	vec3 seg = axis * (2.0 * half_length);
	float r_dot_seg = dot(r, seg);
	float t = (dot(r, seg_start) * r_dot_seg - dot(seg_start, seg)) / max(dot(seg, seg) - r_dot_seg * r_dot_seg, 1e-6);
	vec3 closest = seg_start + seg * clamp(t, 0.0, 1.0);
	vec3 to_ray = dot(closest, r) * r - closest;
	closest += to_ray * clamp(tube_radius / max(length(to_ray), 1e-6), 0.0, 1.0);
	float d_spec = max(length(closest), 0.0001);

	// The point carries the whole segment's intensity. Spreading the highlight along the segment and
	// across the tube widens the lobe, so its peak is lowered to keep the energy: alpha / alpha' for
	// the length, (alpha / alpha')^2 for the tube, as Karis does for tube lights.
	float a = max(float(roughness) * float(roughness), 0.001);
	float a_length = clamp(a + half_length / (2.0 * d_spec), 0.0, 1.0);
	float a_tube = clamp(a + tube_radius / (2.0 * d_spec), 0.0, 1.0);
	float normalization = (a / a_length) * (a / a_tube) * (a / a_tube);
	float spec_intensity = window * pow(d_spec, -decay) * (2.0 * half_length) * normalization;
	half spec_attenuation = half(min(spec_intensity, 60000.0));

	// Only the specular of this call is kept: the diffuse, rim and transmittance were taken above.
	hvec3 unused_diffuse = hvec3(0.0);
	light_compute(normal, hvec3(closest / d_spec), eye_vec, half(0.0), color, false, spec_attenuation, f0, roughness, metallic, specular_amount, albedo, alpha, screen_uv, energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
			backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
			transmittance_color,
			transmittance_depth,
			transmittance_boost,
			transmittance_z,
#endif
#ifdef LIGHT_RIM_USED
			half(0.0), rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
			clearcoat, clearcoat_roughness, vertex_normal,
#endif
#ifdef LIGHT_ANISOTROPY_USED
			binormal, tangent, anisotropy,
#endif
			unused_diffuse,
			specular_light);
#endif
}
