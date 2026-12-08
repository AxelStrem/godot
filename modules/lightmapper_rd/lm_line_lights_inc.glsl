// Line lights in the lightmapper: a segment of light with a thin tube around it.
//
// The maths is the diffuse part of servers/rendering/renderer_rd/shaders/line_lights_inc.glsl, so a
// baked line light matches the real-time one. The segment lies along `p_axis`, centred on
// `p_center`. The result is the vector irradiance F of a segment of unit intensity per metre,
// clipped to the surface's horizon: N.F is the irradiance, before the range window and the decay.

// Clips the segment to the part above the surface at `p_position`, in coordinates along the axis
// relative to the point nearest `p_position` on the axis' line. Returns false when none of it is
// above the horizon. `r_h` is the distance from `p_position` to the axis' line.
bool line_light_clip(vec3 p_position, vec3 p_normal, vec3 p_center, vec3 p_axis, float p_half_length, out float r_x_a, out float r_x_b, out float r_h, out vec3 r_to_axis) {
	vec3 to_center = p_center - p_position;
	float x_center = dot(to_center, p_axis);
	r_x_a = x_center - p_half_length;
	r_x_b = x_center + p_half_length;
	r_to_axis = to_center - p_axis * x_center;
	r_h = length(r_to_axis);

	// N.(Q - P) is linear along the axis, so one test per endpoint finds the part to keep.
	float n_across = dot(p_normal, r_to_axis);
	float n_along = dot(p_normal, p_axis);
	float f_a = n_across + r_x_a * n_along;
	float f_b = n_across + r_x_b * n_along;
	if (f_a <= 0.0 && f_b <= 0.0) {
		return false;
	}
	if (f_a < 0.0 || f_b < 0.0) {
		float x_horizon = r_x_a + (r_x_b - r_x_a) * (f_a / (f_a - f_b));
		if (f_a < 0.0) {
			r_x_a = x_horizon;
		} else {
			r_x_b = x_horizon;
		}
	}
	return true;
}

vec3 line_light_irradiance(vec3 p_axis, float p_x_a, float p_x_b, float p_h, vec3 p_to_axis, float p_tube_radius) {
	// Inside the tube the light is not a line any more: hold the distance at its radius,
	// which also keeps the integral finite next to the axis.
	float h_eff = max(p_h, p_tube_radius);
	vec3 across = p_h > 1e-6 ? p_to_axis / p_h : vec3(0.0);
	float r_a = sqrt(h_eff * h_eff + p_x_a * p_x_a);
	float r_b = sqrt(h_eff * h_eff + p_x_b * p_x_b);
	return across * ((p_x_b / r_b - p_x_a / r_a) / h_eff) + p_axis * (1.0 / r_a - 1.0 / r_b);
}

// A point of the clipped segment for a shadow ray, `p_t` in [0, 1]. The points are spread evenly in
// the angle they subtend at the shaded point rather than along the segment: each element of the
// segment adds irradiance in proportion to that angle, so the shadow is weighted as the light is.
vec3 line_light_sample(vec3 p_position, vec3 p_axis, float p_x_a, float p_x_b, float p_h, vec3 p_to_axis, float p_tube_radius, float p_t) {
	float h_eff = max(p_h, p_tube_radius);
	float angle = mix(atan(p_x_a, h_eff), atan(p_x_b, h_eff), p_t);
	return p_position + p_to_axis + p_axis * (h_eff * tan(angle));
}

// The emission limits, as servers/rendering/renderer_rd/shaders/line_lights_common_inc.glsl applies them,
// so that a baked line light is cut where the real-time one is. `p_from_axis` runs across the axis from it
// to the point, `p_x_near` is how far along the axis the point lies beyond the nearer end and `p_d_near`
// its distance from the segment. `p_cones` holds the cosines of the wedge's outer and inner half-angles,
// then the sines of the inner and outer end angles; values outside [-1, 1] mean no limit.
float line_light_emission(vec3 p_from_axis, float p_h, float p_x_near, float p_d_near, vec3 p_facing, vec4 p_cones) {
	float emission = 1.0;
	if (p_cones.x > -1.5 && p_h > 1e-6) {
		emission = smoothstep(p_cones.x, p_cones.y, dot(p_from_axis, p_facing) / p_h);
	}
	if (p_cones.w < 1.5) {
		emission *= 1.0 - smoothstep(p_cones.z, p_cones.w, abs(p_x_near) / max(p_d_near, 1e-6));
	}
	return emission;
}
