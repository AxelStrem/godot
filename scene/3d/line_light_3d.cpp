/**************************************************************************/
/*  line_light_3d.cpp                                                     */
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

#include "line_light_3d.h"

#include "core/object/class_db.h"
#include "core/os/os.h"
#include "servers/rendering/line_light_emission.h"
#include "servers/rendering/rendering_server.h"

void LineLight3D::set_line_length(float p_length) {
	line_length = MAX(p_length, 0.0f);
	RS::get_singleton()->light_line_set_length(light, line_length);
	update_gizmos();
}

float LineLight3D::get_line_length() const {
	return line_length;
}

void LineLight3D::set_line_radius(float p_radius) {
	line_radius = MAX(p_radius, 0.0f);
	RS::get_singleton()->light_line_set_radius(light, line_radius);
	update_gizmos();
}

float LineLight3D::get_line_radius() const {
	return line_radius;
}

void LineLight3D::set_line_normalize_energy(bool p_enable) {
	line_normalize_energy = p_enable;
	RS::get_singleton()->light_line_set_normalize_energy(light, p_enable);
}

bool LineLight3D::is_line_normalizing_energy() const {
	return line_normalize_energy;
}

void LineLight3D::set_line_emission_angle(float p_degrees) {
	line_emission_angle = CLAMP(p_degrees, 0.0f, 360.0f);
	RS::get_singleton()->light_line_set_emission_angle(light, line_emission_angle);
	update_gizmos();
}

float LineLight3D::get_line_emission_angle() const {
	return line_emission_angle;
}

void LineLight3D::set_line_end_angle(float p_degrees) {
	line_end_angle = CLAMP(p_degrees, 0.0f, 90.0f);
	RS::get_singleton()->light_line_set_end_angle(light, line_end_angle);
	update_gizmos();
}

float LineLight3D::get_line_end_angle() const {
	return line_end_angle;
}

void LineLight3D::set_line_emission_softness(float p_degrees) {
	line_emission_softness = CLAMP(p_degrees, 0.0f, 90.0f);
	RS::get_singleton()->light_line_set_emission_softness(light, line_emission_softness);
}

float LineLight3D::get_line_emission_softness() const {
	return line_emission_softness;
}

void LineLight3D::set_shadow_mode(ShadowMode p_mode) {
	shadow_mode = p_mode;
	RS::get_singleton()->light_omni_set_shadow_mode(light, RSE::LightOmniShadowMode(p_mode));
}

LineLight3D::ShadowMode LineLight3D::get_shadow_mode() const {
	return shadow_mode;
}

AABB LineLight3D::get_aabb() const {
	// The range around the segment, cut down to where it emits, as the renderer culls it.
	return LineLightEmission::get_local_aabb(line_length, line_radius, get_param(PARAM_RANGE), line_emission_angle, line_end_angle);
}

void LineLight3D::_validate_property(PropertyInfo &p_property) const {
	// No projector in this version, and the size is the line's own: the shadow has no PCSS.
	if (p_property.name == "light_size" || p_property.name == "light_projector") {
		p_property.usage = PROPERTY_USAGE_NONE;
	}
}

PackedStringArray LineLight3D::get_configuration_warnings() const {
	PackedStringArray warnings = Light3D::get_configuration_warnings();

	const String rendering_method = OS::get_singleton()->get_current_rendering_method();
	if (rendering_method == "gl_compatibility") {
		warnings.push_back(RTR("Line lights are not drawn by the Compatibility renderer."));
	}

	return warnings;
}

void LineLight3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_line_length", "length"), &LineLight3D::set_line_length);
	ClassDB::bind_method(D_METHOD("get_line_length"), &LineLight3D::get_line_length);

	ClassDB::bind_method(D_METHOD("set_line_radius", "radius"), &LineLight3D::set_line_radius);
	ClassDB::bind_method(D_METHOD("get_line_radius"), &LineLight3D::get_line_radius);

	ClassDB::bind_method(D_METHOD("set_line_normalize_energy", "enable"), &LineLight3D::set_line_normalize_energy);
	ClassDB::bind_method(D_METHOD("is_line_normalizing_energy"), &LineLight3D::is_line_normalizing_energy);

	ClassDB::bind_method(D_METHOD("set_line_emission_angle", "degrees"), &LineLight3D::set_line_emission_angle);
	ClassDB::bind_method(D_METHOD("get_line_emission_angle"), &LineLight3D::get_line_emission_angle);

	ClassDB::bind_method(D_METHOD("set_line_end_angle", "degrees"), &LineLight3D::set_line_end_angle);
	ClassDB::bind_method(D_METHOD("get_line_end_angle"), &LineLight3D::get_line_end_angle);

	ClassDB::bind_method(D_METHOD("set_line_emission_softness", "degrees"), &LineLight3D::set_line_emission_softness);
	ClassDB::bind_method(D_METHOD("get_line_emission_softness"), &LineLight3D::get_line_emission_softness);

	ClassDB::bind_method(D_METHOD("set_shadow_mode", "mode"), &LineLight3D::set_shadow_mode);
	ClassDB::bind_method(D_METHOD("get_shadow_mode"), &LineLight3D::get_shadow_mode);

	ADD_GROUP("Line", "line_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "line_length", PROPERTY_HINT_RANGE, "0,100,0.001,or_greater,suffix:m"), "set_line_length", "get_line_length");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "line_radius", PROPERTY_HINT_RANGE, "0,1,0.001,or_greater,suffix:m"), "set_line_radius", "get_line_radius");
	ADD_PROPERTYI(PropertyInfo(Variant::FLOAT, "line_range", PROPERTY_HINT_RANGE, "0,4096,0.001,or_greater,exp,suffix:m"), "set_param", "get_param", PARAM_RANGE);
	ADD_PROPERTYI(PropertyInfo(Variant::FLOAT, "line_attenuation", PROPERTY_HINT_RANGE, "-10,10,0.001,or_greater,or_less"), "set_param", "get_param", PARAM_ATTENUATION);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "line_normalize_energy"), "set_line_normalize_energy", "is_line_normalizing_energy");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "line_emission_angle", PROPERTY_HINT_RANGE, "0,360,0.1,degrees"), "set_line_emission_angle", "get_line_emission_angle");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "line_end_angle", PROPERTY_HINT_RANGE, "0,90,0.1,degrees"), "set_line_end_angle", "get_line_end_angle");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "line_emission_softness", PROPERTY_HINT_RANGE, "0,90,0.1,degrees"), "set_line_emission_softness", "get_line_emission_softness");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "line_shadow_mode", PROPERTY_HINT_ENUM, "Dual Paraboloid,Cube"), "set_shadow_mode", "get_shadow_mode");

	BIND_ENUM_CONSTANT(SHADOW_DUAL_PARABOLOID);
	BIND_ENUM_CONSTANT(SHADOW_CUBE);
}

LineLight3D::LineLight3D() :
		Light3D(RSE::LIGHT_LINE) {
	set_line_length(1.0);
	set_line_radius(0.05);
	set_line_normalize_energy(true);
	set_line_emission_angle(360.0);
	set_line_end_angle(90.0);
	set_line_emission_softness(10.0);
	set_shadow_mode(SHADOW_DUAL_PARABOLOID);
}
