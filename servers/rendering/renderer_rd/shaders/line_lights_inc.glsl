// Line lights: a segment of light with a thin tube around it, point-like across its axis.
//
// The segment lies along `direction`, centered on `position`; `size` is half its length and
// `cone_attenuation` the tube's radius. `color` is the intensity per meter of the segment.
//
// Diffuse is the exact clamped-cosine integral over the segment, clipped to the surface's horizon.
// It is written as a vector irradiance F, so that N.F is the irradiance and light_compute() sees an
// ordinary light from normalize(F) with an attenuation of |F|: exact for Lambert, and Burley, the
// wrap and the toon models get a sensible direction to work with.
//
// Specular is the GGX lobe integrated over the segment with the area light's LTC tables
// (line_light_ltc()), so the highlight has the length and the fading ends the segment gives it at
// any roughness and view angle. Anisotropy is ignored, as it is for area lights.
//
// The emission limits (line_light_emission()) scale both, and are tested first, so that a pixel outside
// the light's wedge or beyond its end angle costs little more than the range test.

#include "line_lights_common_inc.glsl"

#ifndef SHADOWS_DISABLED
// The shadow is an omni light's dual paraboloid, rendered from the segment's center: hard and slightly
// wrong near the ends of a long light, as an area light's is near its edges, but enough to stop light
// passing through walls. The offset to the +Z paraboloid is in `area_height.yz`, as `direction` holds
// the axis; it is zero when the emission wedge leaves nothing on the +Z side and only the -Z half was
// drawn, and the lookup then mirrors into it as an area light's does. Depth is normalized to the range
// from the center, the range plus half the length (LightStorage::_fill_line_light_shadow_data()).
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

// The specular lobe integrated over the segment from `p_a` to `p_b`, both relative to the shaded point,
// for a segment of unit intensity per meter (Heitz and Hill 2017, "Real-Time Line- and Disk-Light Shading
// with Linearly Transformed Cosines"). The area light's LTC tables turn the GGX lobe into a clamped
// cosine, where a line has a closed form; the segment is a thin tube, its width scaled as the transform
// scales it. `r_fresnel` gets the tables' Fresnel terms, as ltc_evaluate_specular() gives them.
float line_light_ltc(vec3 p_normal, vec3 p_eye_vec, float p_roughness, vec3 p_a, vec3 p_b, out vec2 r_fresnel) {
	float theta = acos_approx(dot(p_normal, p_eye_vec));
	vec2 lut_pos = vec2(max(p_roughness, 0.02), theta / (0.5 * M_PI));
	vec2 lut_uv = lut_pos * (63.0 / 64.0) + vec2(0.5 / 64.0);
	vec4 M_brdf_abcd = texture(sampler2D(ltc_lut1, SAMPLER_LINEAR_CLAMP), lut_uv);
	vec3 M_brdf_e_mag_fres = texture(sampler2D(ltc_lut2, SAMPLER_LINEAR_CLAMP), lut_uv).xyz;
	r_fresnel = M_brdf_e_mag_fres.yz;
	float scale = 1.0 / (M_brdf_abcd.x * M_brdf_e_mag_fres.x - M_brdf_abcd.y * M_brdf_abcd.w);
	mat3 M_inv = mat3(
			vec3(0, 0, 1.0 / M_brdf_abcd.z),
			vec3(-M_brdf_abcd.w * scale, M_brdf_abcd.x * scale, 0),
			vec3(-M_brdf_e_mag_fres.x * scale, M_brdf_abcd.y * scale, 0));

	// The tables' frame, as ltc_evaluate() builds it: the normal is +Y, and the view lies in the YZ plane.
	vec3 z = -normalize(p_eye_vec - p_normal * dot(p_eye_vec, p_normal));
	vec3 x = cross(p_normal, z);
	M_inv = M_inv * transpose(mat3(x, p_normal, z));

	// The tube's width after the transform, across the plane through the segment and the shaded point.
	vec3 plane = cross(p_a, p_b);
	float plane_length = length(plane);
	if (plane_length < 1e-8) {
		// The shaded point is on the axis' line, where the tube is seen end-on.
		return 0.0;
	}
	float width = 1.0 / length(inverse(transpose(M_inv)) * (plane / plane_length));

	vec3 a = M_inv * p_a;
	vec3 b = M_inv * p_b;
	if (a.y <= 0.0 && b.y <= 0.0) {
		return 0.0;
	}
	if (a.y < 0.0) {
		a = (a * b.y - b * a.y) / (b.y - a.y);
	} else if (b.y < 0.0) {
		b = (b * a.y - a * b.y) / (a.y - b.y);
	}

	// The clamped cosine over the line, in coordinates along it from the foot of the perpendicular.
	vec3 wt = normalize(b - a);
	float l_a = dot(a, wt);
	float l_b = dot(b, wt);
	vec3 po = a - l_a * wt;
	float d = max(length(po), 1e-6);
	float d2 = d * d;
	float f_po = (l_b / (d * (d2 + l_b * l_b)) + atan(l_b / d) / d2) - (l_a / (d * (d2 + l_a * l_a)) + atan(l_a / d) / d2);
	float f_wt = (l_b * l_b / (d * (d2 + l_b * l_b))) - (l_a * l_a / (d * (d2 + l_a * l_a)));
	// The paper's integral is per unit of the tube's radius, and a tube of unit intensity per meter is
	// half a unit of radiance-radius: hence 2 pi, where the diffuse equivalent would be pi.
	return max(width * (f_po * po.y + f_wt * wt.y) / (2.0 * M_PI), 0.0);
}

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
	window *= line_light_emission(-to_axis, h, x_near, d_near, vec3(line_lights.data[idx].area_width), vec4(line_lights.data[idx].pad1, line_lights.data[idx].pad2, line_lights.data[idx].area_height.x, line_lights.data[idx].cone_angle));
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
	if (specular_amount <= half(0.0)) {
		return;
	}

	// Specular: the LTC lobe integrated over the segment. At low roughness a line with no thickness
	// would reflect as a needle the tube does not, so the tube widens the lobe as it would a point
	// light's, by its radius over the distance.
	vec3 seg_a = to_center - axis * half_length;
	vec3 seg_b = to_center + axis * half_length;
	float tube_alpha = tube_radius / (2.0 * max(d_near, 0.0001));
	float a = float(roughness) * float(roughness);
	float spec_roughness = sqrt(min(a + tube_alpha, 1.0));
	vec2 fresnel;
	float spec = line_light_ltc(n, vec3(eye_vec), spec_roughness, seg_a, seg_b, fresnel);
	half f90 = clamp(dot(f0, hvec3(50.0 * 0.33)), metallic, half(1.0));
	hvec3 fresnel_color = f0 * max(half(fresnel.x), half(0.0)) + (f90 - f0) * max(half(fresnel.y), half(0.0));
	half spec_attenuation = half(min(spec * falloff, 60000.0));
	half cc_attenuation = half(1.0);

#ifdef LIGHT_CLEARCOAT_USED
	// Clearcoat ignores the normal map, as light_compute()'s does, and has its own roughness range.
	float cc_a = mix(0.001, 0.1, float(clearcoat_roughness));
	vec2 cc_fresnel;
	float cc_spec = line_light_ltc(vec3(vertex_normal), vec3(eye_vec), sqrt(min(cc_a + tube_alpha, 1.0)), seg_a, seg_b, cc_fresnel);
	half Fr = (half(0.04) * max(half(cc_fresnel.x), half(0.0)) + half(1.0 - 0.04) * max(half(cc_fresnel.y), half(0.0))) * clearcoat;
	cc_attenuation = half(1.0) - Fr;
	specular_light += Fr * color * half(min(cc_spec * falloff, 60000.0)) * specular_amount;
#endif

	specular_light += energy_compensation * fresnel_color * color * spec_attenuation * cc_attenuation * specular_amount;
#endif
}
