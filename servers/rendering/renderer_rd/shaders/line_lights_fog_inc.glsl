// Line lights in volumetric fog: the cluster's line-light slice, lit as in line_lights_common_inc.glsl.
// Included by volumetric_fog_process.glsl after its cluster helpers and henyey_greenstein().

#include "line_lights_common_inc.glsl"

layout(set = 0, binding = 22, std430) restrict readonly buffer LineLights {
	LightData data[];
}
line_lights;

// The shadow, looked up as the omni lights' in volumetric_fog_process.glsl. It is an omni light's dual
// paraboloid from the segment's centre, the offset to its +Z half in `area_height.yz` (zero when only the
// -Z half is drawn) and its depth normalised to the range plus half the length; see line_lights_inc.glsl.
float fog_line_light_shadow(uint p_index, vec3 p_view_pos) {
	if (line_lights.data[p_index].shadow_opacity <= 0.001) {
		return 1.0;
	}

	vec4 uv_rect = line_lights.data[p_index].atlas_rect;
	vec3 local_vert = (line_lights.data[p_index].shadow_matrix * vec4(p_view_pos, 1.0)).xyz;
	float shadow_len = length(local_vert);
	vec3 shadow_sample = safe_normalize(local_vert);
	if (shadow_sample.z >= 0.0) {
		uv_rect.xy += vec2(line_lights.data[p_index].area_height.yz);
	}

	float inv_center_range = 1.0 / (1.0 / line_lights.data[p_index].inv_radius + line_lights.data[p_index].size);
	shadow_sample.z = 1.0 + abs(shadow_sample.z);
	vec3 pos = vec3(shadow_sample.xy / shadow_sample.z, 1.0 - (shadow_len - line_lights.data[p_index].shadow_bias) * inv_center_range);
	pos.xy = uv_rect.xy + (pos.xy * 0.5 + 0.5) * uv_rect.zw;

	float depth = texture(sampler2D(shadow_atlas, linear_sampler), pos.xy).r;
	return mix(1.0 - line_lights.data[p_index].shadow_opacity, 1.0, exp(min(0.0, (pos.z - depth)) / inv_center_range * INV_FOG_FADE));
}

vec3 fog_line_lights(uint p_cluster_offset, uint p_cluster_z, vec3 p_view_pos) {
	vec3 total = vec3(0.0);

	// ELEMENT_TYPE_LINE_LIGHT is the cluster's sixth slice.
	uint cluster_line_offset = p_cluster_offset + params.cluster_type_size * 5;

	uint item_min;
	uint item_max;
	uint item_from;
	uint item_to;

	cluster_get_item_range(cluster_line_offset + params.max_cluster_element_count_div_32 + p_cluster_z, item_min, item_max, item_from, item_to);

	for (uint i = item_from; i < item_to; i++) {
		uint mask = cluster_buffer.data[cluster_line_offset + i];
		mask &= cluster_get_range_clip_mask(i, item_min, item_max);

		while (mask != 0) {
			uint bit = findMSB(mask);
			mask &= ~(1 << bit);

			uint light_index = 32 * i + bit;
			if (line_lights.data[light_index].volumetric_fog_energy <= 0.001) {
				continue;
			}

			// The buffer holds the axis as a unit vector and half the length in `size`; the tube's
			// radius is in `cone_attenuation`, as line_lights_inc.glsl reads it.
			vec3 to_closest;
			float attenuation = line_light_point_attenuation(line_lights.data[light_index].position - p_view_pos, line_lights.data[light_index].direction * line_lights.data[light_index].size, line_lights.data[light_index].cone_attenuation, line_lights.data[light_index].inv_radius, line_lights.data[light_index].attenuation, to_closest);
			attenuation *= line_light_point_emission(line_lights.data[light_index].position - p_view_pos, line_lights.data[light_index].direction * line_lights.data[light_index].size, vec3(line_lights.data[light_index].area_width), vec4(line_lights.data[light_index].pad[0], line_lights.data[light_index].pad[1], line_lights.data[light_index].area_height.x, line_lights.data[light_index].cone_angle));
			if (attenuation <= 0.0) {
				continue;
			}

			// The colour is the intensity per metre, and the attenuation an average over the length.
			attenuation *= fog_line_light_shadow(light_index, p_view_pos);
			total += line_lights.data[light_index].color * (2.0 * line_lights.data[light_index].size) * attenuation * henyey_greenstein(dot(safe_normalize(to_closest), safe_normalize(p_view_pos)), params.phase_g) * line_lights.data[light_index].volumetric_fog_energy;
		}
	}

	return total;
}
