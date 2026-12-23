/**************************************************************************/
/*  granule_material.cpp                                                  */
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

#include "granule_material.h"

#include "granule_solver.h"

#include "core/object/class_db.h"

using namespace ClosedMeshInternal;

GranuleMaterial::GranuleMaterial() {
	tables[TABLE_STIFFNESS].values = { 10000.0f };
	tables[TABLE_YIELD_STRESS].values = { 1e9f };
	tables[TABLE_FLOW_TIME].values = { 0.02f };
	tables[TABLE_DONENESS_RATE].values = { 0.0f };
}

String GranuleMaterial::_find_flaw(Table p_table, const Values &p_values) {
	const int64_t columns = MAX(p_values.temperatures.size(), 1);
	const int64_t rows = MAX(p_values.doneness_levels.size(), 1);
	if (p_values.values.size() != columns * rows) {
		return vformat("%d temperatures and %d levels of doneness need %d values, and there are %d.", p_values.temperatures.size(), p_values.doneness_levels.size(), columns * rows, p_values.values.size());
	}
	for (const PackedFloat32Array *places : { &p_values.temperatures, &p_values.doneness_levels }) {
		for (int64_t i = 0; i < places->size(); i++) {
			if (!Math::is_finite((*places)[i]) || (i > 0 && !((*places)[i] > (*places)[i - 1]))) {
				return "temperatures and levels of doneness have to go up.";
			}
		}
	}
	for (float value : p_values.values) {
		if (!Math::is_finite(value) || value < 0.0f || (value == 0.0f && p_table == TABLE_STIFFNESS)) {
			return "values have to be finite and not below zero, and a stiffness above zero.";
		}
	}
	if (p_table == TABLE_DONENESS_RATE && rows > 1) {
		return "the rate of doneness depends on the temperature only.";
	}
	return String();
}

void GranuleMaterial::set_table(Table p_table, const PackedFloat32Array &p_values, const PackedFloat32Array &p_temperatures, const PackedFloat32Array &p_doneness_levels) {
	ERR_FAIL_INDEX(p_table, TABLE_MAX);
	const Values values = { p_temperatures, p_doneness_levels, p_values };
	const String flaw = _find_flaw(p_table, values);
	ERR_FAIL_COND_MSG(!flaw.is_empty(), "This is no table for a GranuleMaterial: " + flaw);
	tables[p_table] = values;
}

PackedFloat32Array GranuleMaterial::get_table_values(Table p_table) const {
	ERR_FAIL_INDEX_V(p_table, TABLE_MAX, PackedFloat32Array());
	return tables[p_table].values;
}

PackedFloat32Array GranuleMaterial::get_table_temperatures(Table p_table) const {
	ERR_FAIL_INDEX_V(p_table, TABLE_MAX, PackedFloat32Array());
	return tables[p_table].temperatures;
}

PackedFloat32Array GranuleMaterial::get_table_doneness_levels(Table p_table) const {
	ERR_FAIL_INDEX_V(p_table, TABLE_MAX, PackedFloat32Array());
	return tables[p_table].doneness_levels;
}

double GranuleMaterial::get_value(Table p_table, double p_temperature, double p_doneness) const {
	ERR_FAIL_INDEX_V(p_table, TABLE_MAX, 0.0);
	const Values &table = tables[p_table];
	const int64_t columns = table.temperatures.size();
	const auto get_in_row = [&](int64_t p_row) {
		return columns < 2 ? table.values[p_row] : interpolate_table(table.temperatures.ptr(), table.values.ptr() + p_row * columns, columns, p_temperature);
	};
	const PackedFloat32Array &levels = table.doneness_levels;
	if (levels.size() < 2 || p_doneness <= levels[0]) {
		return get_in_row(0);
	}
	for (int64_t i = 1; i < levels.size(); i++) {
		if (p_doneness < levels[i]) {
			const float below = get_in_row(i - 1);
			const float ratio = (float(p_doneness) - levels[i - 1]) / (levels[i] - levels[i - 1]);
			return below + (get_in_row(i) - below) * ratio;
		}
	}
	return get_in_row(levels.size() - 1);
}

void GranuleMaterial::set_density(double p_density) {
	ERR_FAIL_COND_MSG(!(p_density > 0.0) || !Math::is_finite(p_density), "The density of a GranuleMaterial has to be above zero.");
	density = p_density;
}

void GranuleMaterial::set_friction(double p_friction) {
	ERR_FAIL_COND_MSG(!(p_friction >= 0.0) || !Math::is_finite(p_friction), "The friction of a GranuleMaterial cannot be below zero.");
	friction = p_friction;
}

void GranuleMaterial::set_heat_diffusivity(double p_diffusivity) {
	ERR_FAIL_COND_MSG(!(p_diffusivity > 0.0) || !Math::is_finite(p_diffusivity), "The heat diffusivity of a GranuleMaterial has to be above zero.");
	heat_diffusivity = p_diffusivity;
}

void GranuleMaterial::set_specific_heat(double p_heat) {
	ERR_FAIL_COND_MSG(!(p_heat > 0.0) || !Math::is_finite(p_heat), "The specific heat of a GranuleMaterial has to be above zero.");
	specific_heat = p_heat;
}

void GranuleMaterial::set_max_stiffness(double p_stiffness) {
	ERR_FAIL_COND_MSG(!(p_stiffness > 0.0) || !Math::is_finite(p_stiffness), "The highest stiffness of a GranuleMaterial has to be above zero.");
	max_stiffness = p_stiffness;
}

void GranuleMaterial::write(ByteWriter &r_writer) const {
	for (double value : { density, friction, heat_diffusivity, specific_heat, max_stiffness }) {
		r_writer.add_double(value);
	}
	for (const Values &table : tables) {
		r_writer.add_floats(table.temperatures);
		r_writer.add_floats(table.doneness_levels);
		r_writer.add_floats(table.values);
	}
}

bool GranuleMaterial::read(ByteReader &r_reader) {
	for (double *value : { &density, &friction, &heat_diffusivity, &specific_heat, &max_stiffness }) {
		*value = r_reader.get_double();
	}
	bool valid = density > 0.0 && friction >= 0.0 && heat_diffusivity > 0.0 && specific_heat > 0.0 && max_stiffness > 0.0;
	for (int i = 0; i < TABLE_MAX; i++) {
		Values &table = tables[i];
		table.temperatures = r_reader.get_floats();
		table.doneness_levels = r_reader.get_floats();
		table.values = r_reader.get_floats();
		valid = valid && _find_flaw(Table(i), table).is_empty();
	}
	return valid && r_reader.is_sound();
}

void GranuleMaterial::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_table", "table", "values", "temperatures", "doneness_levels"), &GranuleMaterial::set_table, DEFVAL(PackedFloat32Array()), DEFVAL(PackedFloat32Array()));
	ClassDB::bind_method(D_METHOD("get_table_values", "table"), &GranuleMaterial::get_table_values);
	ClassDB::bind_method(D_METHOD("get_table_temperatures", "table"), &GranuleMaterial::get_table_temperatures);
	ClassDB::bind_method(D_METHOD("get_table_doneness_levels", "table"), &GranuleMaterial::get_table_doneness_levels);
	ClassDB::bind_method(D_METHOD("get_value", "table", "temperature", "doneness"), &GranuleMaterial::get_value, DEFVAL(0.0));

	ClassDB::bind_method(D_METHOD("set_density", "density"), &GranuleMaterial::set_density);
	ClassDB::bind_method(D_METHOD("get_density"), &GranuleMaterial::get_density);
	ClassDB::bind_method(D_METHOD("set_friction", "friction"), &GranuleMaterial::set_friction);
	ClassDB::bind_method(D_METHOD("get_friction"), &GranuleMaterial::get_friction);
	ClassDB::bind_method(D_METHOD("set_heat_diffusivity", "diffusivity"), &GranuleMaterial::set_heat_diffusivity);
	ClassDB::bind_method(D_METHOD("get_heat_diffusivity"), &GranuleMaterial::get_heat_diffusivity);
	ClassDB::bind_method(D_METHOD("set_specific_heat", "heat"), &GranuleMaterial::set_specific_heat);
	ClassDB::bind_method(D_METHOD("get_specific_heat"), &GranuleMaterial::get_specific_heat);
	ClassDB::bind_method(D_METHOD("set_max_stiffness", "stiffness"), &GranuleMaterial::set_max_stiffness);
	ClassDB::bind_method(D_METHOD("get_max_stiffness"), &GranuleMaterial::get_max_stiffness);

	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "density", PROPERTY_HINT_NONE, U"suffix:kg/m\u00B3"), "set_density", "get_density");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "friction"), "set_friction", "get_friction");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "heat_diffusivity", PROPERTY_HINT_NONE, U"suffix:m\u00B2/s"), "set_heat_diffusivity", "get_heat_diffusivity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "specific_heat", PROPERTY_HINT_NONE, U"suffix:J/(kg\u22C5K)"), "set_specific_heat", "get_specific_heat");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "max_stiffness", PROPERTY_HINT_NONE, "suffix:Pa"), "set_max_stiffness", "get_max_stiffness");

	BIND_ENUM_CONSTANT(TABLE_STIFFNESS);
	BIND_ENUM_CONSTANT(TABLE_YIELD_STRESS);
	BIND_ENUM_CONSTANT(TABLE_FLOW_TIME);
	BIND_ENUM_CONSTANT(TABLE_DONENESS_RATE);
	BIND_ENUM_CONSTANT(TABLE_MAX);
}
