// Line lights in volumetric fog: the cluster's line-light slice, lit as in line_lights_common_inc.glsl.
// Included by volumetric_fog_process.glsl after its cluster helpers and henyey_greenstein().

#include "line_lights_common_inc.glsl"

layout(set = 0, binding = 22, std430) restrict readonly buffer LineLights {
	LightData data[];
}
line_lights;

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
			// Line lights cast no shadows, so there is no shadow lookup here.
			total += line_lights.data[light_index].color * (2.0 * line_lights.data[light_index].size) * attenuation * henyey_greenstein(dot(safe_normalize(to_closest), safe_normalize(p_view_pos)), params.phase_g) * line_lights.data[light_index].volumetric_fog_energy;
		}
	}

	return total;
}
