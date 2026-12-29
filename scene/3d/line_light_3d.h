/**************************************************************************/
/*  line_light_3d.h                                                       */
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

#include "scene/3d/light_3d.h"

// A light along a segment, point-like across it: a fluorescent tube, a neon strip, a laser.
// The segment lies along the node's local X axis, centered on its origin.
class LineLight3D : public Light3D {
	GDCLASS(LineLight3D, Light3D);

public:
	// The same choice as an omni light's, and the same values: the server takes it as an omni light's mode.
	enum ShadowMode {
		SHADOW_DUAL_PARABOLOID,
		SHADOW_CUBE,
	};

private:
	float line_length = 1.0;
	float line_radius = 0.05;
	bool line_normalize_energy = true;
	float line_emission_angle = 360.0;
	float line_end_angle = 90.0;
	float line_emission_softness = 10.0;
	ShadowMode shadow_mode = SHADOW_DUAL_PARABOLOID;

protected:
	static void _bind_methods();
	void _validate_property(PropertyInfo &p_property) const;

public:
	void set_line_length(float p_length);
	float get_line_length() const;

	void set_line_radius(float p_radius);
	float get_line_radius() const;

	void set_line_normalize_energy(bool p_enable);
	bool is_line_normalizing_energy() const;

	void set_line_emission_angle(float p_degrees);
	float get_line_emission_angle() const;

	void set_line_end_angle(float p_degrees);
	float get_line_end_angle() const;

	void set_line_emission_softness(float p_degrees);
	float get_line_emission_softness() const;

	void set_shadow_mode(ShadowMode p_mode);
	ShadowMode get_shadow_mode() const;

	virtual AABB get_aabb() const override;
	PackedStringArray get_configuration_warnings() const override;

	LineLight3D();
};

VARIANT_ENUM_CAST(LineLight3D::ShadowMode);
