#ifndef LINE_LIGHTS_COMMON_INC
#define LINE_LIGHTS_COMMON_INC

// Line lights seen from a point rather than a surface: volumetric fog, SDFGI and VoxelGI.
//
// These paths have no BRDF to integrate, so the light reaching the point is the segment's intensity
// integrated over its length, the integral of dx / r^2, which has the closed form (atan(x_b / h) - atan(x_a / h)) / h.
// Unlike a clamped-cosine integral it needs no horizon, so the line lights both sides.
//
// The integral is returned divided by the length: the average of 1 / r^2 over the segment, which
// tends to 1 / d^2 far away and is an omni light's attenuation at length 0. Multiplied by the
// light's whole intensity rather than its intensity per metre, it stays on the scale the callers'
// cut-offs expect, however short the line.
//
// `p_to_center` runs from the point to the segment's centre and `p_half_axis` from the centre to one
// end. The range window and the decay follow line_lights_inc.glsl: an omni light's window at the
// nearest point of the segment, and the inverse square bent by the decay relative to 2. Returns the
// attenuation, and in `r_to_closest` the vector from the point to the nearest point of the segment,
// which gives the light's direction.

float line_light_point_attenuation(vec3 p_to_center, vec3 p_half_axis, float p_tube_radius, float p_inv_range, float p_decay, out vec3 r_to_closest) {
	float half_length = length(p_half_axis);
	vec3 axis = half_length > 0.0 ? p_half_axis / half_length : vec3(1.0, 0.0, 0.0);

	// Coordinates relative to the point: x along the axis, h across it.
	float x_center = dot(p_to_center, axis);
	float x_a = x_center - half_length;
	float x_b = x_center + half_length;
	float h = length(p_to_center - axis * x_center);

	float x_near = clamp(0.0, x_a, x_b);
	r_to_closest = p_to_center + axis * (x_near - x_center);
	float d_near = sqrt(h * h + x_near * x_near);

	float window = d_near * p_inv_range;
	window *= window;
	window *= window;
	window = max(1.0 - window, 0.0);
	window *= window;
	if (window <= 0.0) {
		return 0.0;
	}

	// Inside the tube the light is not a line any more: hold the distance at its radius, which also
	// keeps the integral finite on the axis.
	float h_eff = max(h, max(p_tube_radius, 0.0001));
	// atan(x_b / h) - atan(x_a / h) as one atan, which stays exact for a segment much shorter than h.
	float angle = atan((x_b - x_a) * h_eff, h_eff * h_eff + x_a * x_b);
	// At length 0 the average is the value at the centre, 1 / (h^2 + x^2).
	float average = half_length > 1e-6 ? angle / (h_eff * 2.0 * half_length) : 1.0 / (h_eff * h_eff + x_center * x_center);

	return average * window * pow(max(d_near, 0.0001), 2.0 - p_decay);
}

// The emission limits (servers/rendering/line_light_emission.h): the share of the light that leaves the
// segment towards a point. `p_from_axis` runs across the axis from it to the point, and `p_h` is its
// length; `p_x_near` is how far along the axis the point lies beyond the nearer end, 0 along the
// segment's span, and `p_d_near` the point's distance from the nearest point of the segment. `p_facing`
// is the middle of the wedge, the light's local -Z. `p_cones` holds the cosines of the wedge's outer and
// inner half-angles, then the sines of the inner and outer end angles; values outside [-1, 1] mean no
// limit. Every point of the segment sees the point at the same angle around the axis, so the wedge test
// is exact, not an approximation.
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

// The same for callers that hold the segment as its centre and half-axis, as line_light_point_attenuation() does.
float line_light_point_emission(vec3 p_to_center, vec3 p_half_axis, vec3 p_facing, vec4 p_cones) {
	if (p_cones.x < -1.5 && p_cones.w > 1.5) {
		return 1.0;
	}
	float half_length = length(p_half_axis);
	vec3 axis = half_length > 0.0 ? p_half_axis / half_length : vec3(1.0, 0.0, 0.0);
	float x_center = dot(p_to_center, axis);
	vec3 from_axis = axis * x_center - p_to_center;
	float h = length(from_axis);
	float x_near = clamp(0.0, x_center - half_length, x_center + half_length);
	return line_light_emission(from_axis, h, x_near, sqrt(h * h + x_near * x_near), p_facing, p_cones);
}

#endif // LINE_LIGHTS_COMMON_INC
