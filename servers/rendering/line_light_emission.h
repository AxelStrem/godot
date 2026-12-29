/**************************************************************************/
/*  line_light_emission.h                                                 */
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

#include "core/math/aabb.h"
#include "core/math/vector4.h"

// A line light's emission can be limited to a wedge around its axis and to an angle beyond its ends.
// The wedge is `p_emission_angle` degrees wide around the segment's axis (local X), centered on local -Z
// as an area light faces. Beyond the ends, light leaving at more than `p_end_angle` degrees from the
// plane perpendicular to the axis is cut. Both edges fade over `p_softness` degrees inside them, so the
// bounds of the lit region are the angles themselves. The scene node, the renderer, GI and the
// lightmapper all read the limits from here, so they agree on them.
namespace LineLightEmission {

// The four numbers the shaders read (line_lights_common_inc.glsl): the cosines of the wedge's outer and
// inner half-angles, then the sines of the inner and outer end angles. Sentinels outside [-1, 1] mean
// no limit, and the shaders skip the test.
inline Vector4 get_cones(float p_emission_angle, float p_end_angle, float p_softness) {
	Vector4 cones(-2.0, -2.0, 2.0, 2.0);
	const float softness = Math::deg_to_rad(CLAMP(p_softness, 0.0f, 90.0f));
	if (p_emission_angle < 360.0f) {
		const float outer = Math::deg_to_rad(MAX(p_emission_angle, 0.0f) * 0.5f);
		cones.x = Math::cos(outer);
		// smoothstep() needs its edges apart; a hard edge is a very thin fade.
		cones.y = MAX(Math::cos(MAX(outer - softness, 0.0f)), cones.x + 1e-4f);
	}
	if (p_end_angle < 90.0f) {
		const float outer = Math::deg_to_rad(MAX(p_end_angle, 0.0f));
		// Along the segment's span the sine is 0, which must stay lit even at an end angle of 0.
		cones.w = MAX(Math::sin(outer), 1e-4f);
		cones.z = MIN(Math::sin(MAX(outer - softness, 0.0f)), cones.w - 1e-4f);
	}
	return cones;
}

// The light's bounds in its local space: the segment, swept by the range over the emission wedge and the
// end angle, grown by the tube's radius. At 360 and 90 degrees it is the box around the whole capsule.
inline AABB get_local_aabb(float p_length, float p_radius, float p_range, float p_emission_angle, float p_end_angle) {
	const float half_angle = Math::deg_to_rad(CLAMP(p_emission_angle, 0.0f, 360.0f) * 0.5f);
	const float y = half_angle >= Math::PI * 0.5f ? p_range : p_range * Math::sin(half_angle);
	const float z_max = half_angle <= Math::PI * 0.5f ? 0.0f : -p_range * Math::cos(half_angle);
	const float end = p_end_angle < 90.0f ? Math::sin(Math::deg_to_rad(MAX(p_end_angle, 0.0f))) : 1.0f;
	const float x = p_length * 0.5f + p_range * end;
	const Vector3 from = Vector3(-x, -y, -p_range) - Vector3(p_radius, p_radius, p_radius);
	const Vector3 to = Vector3(x, y, z_max) + Vector3(p_radius, p_radius, p_radius);
	return AABB(from, to - from);
}

// A line light's shadow is a dual paraboloid from the segment's center, its first half facing -Z. A
// wedge of 180 degrees or less is bounded by the plane through the axis and local X and Y, so it lights
// nothing on the +Z side, and the second half need not be drawn (the soft edge lies inside the angle).
inline bool shadow_needs_back_half(float p_emission_angle) {
	return p_emission_angle > 180.0f;
}

} // namespace LineLightEmission
