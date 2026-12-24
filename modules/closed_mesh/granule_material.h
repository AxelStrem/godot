/**************************************************************************/
/*  granule_material.h                                                    */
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

#include "core/io/marshalls.h"
#include "core/object/ref_counted.h"
#include "core/templates/local_vector.h"
#include "core/variant/type_info.h"

namespace ClosedMeshInternal {

// Puts numbers one after another, the same on every platform.
class ByteWriter {
	LocalVector<uint8_t> bytes;

public:
	void add_uint32(uint32_t p_value) {
		bytes.resize(bytes.size() + 4);
		encode_uint32(p_value, bytes.ptr() + bytes.size() - 4);
	}
	void add_float(float p_value) {
		bytes.resize(bytes.size() + 4);
		encode_float(p_value, bytes.ptr() + bytes.size() - 4);
	}
	void add_double(double p_value) {
		bytes.resize(bytes.size() + 8);
		encode_double(p_value, bytes.ptr() + bytes.size() - 8);
	}
	void add_floats(const PackedFloat32Array &p_values) {
		add_uint32(p_values.size());
		for (float value : p_values) {
			add_float(value);
		}
	}
	void add_bytes(const PackedByteArray &p_bytes) {
		add_uint32(p_bytes.size());
		const uint32_t size = bytes.size();
		bytes.resize(size + p_bytes.size());
		memcpy(bytes.ptr() + size, p_bytes.ptr(), p_bytes.size());
	}
	const LocalVector<uint8_t> &get_bytes() const { return bytes; }
};

// Reads them back. Past the end all is zero, and `is_sound` no longer true.
class ByteReader {
	const uint8_t *at;
	int64_t left;
	bool sound = true;

	const uint8_t *_take(int64_t p_size) {
		static const uint8_t zeros[8] = {};
		if (p_size > left) {
			sound = false;
			left = 0;
			return p_size <= 8 ? zeros : nullptr;
		}
		const uint8_t *taken = at;
		at += p_size;
		left -= p_size;
		return taken;
	}

public:
	ByteReader(const uint8_t *p_bytes, int64_t p_size) :
			at(p_bytes), left(p_size) {}

	bool is_sound() const { return sound; }
	int64_t get_left() const { return left; }
	uint32_t get_uint32() { return decode_uint32(_take(4)); }
	float get_float() {
		const float value = decode_float(_take(4));
		sound = sound && Math::is_finite(value);
		return value;
	}
	// Which may be infinite.
	double get_limit() {
		const double value = decode_double(_take(8));
		sound = sound && !Math::is_nan(value);
		return value;
	}
	double get_double() {
		const double value = decode_double(_take(8));
		sound = sound && Math::is_finite(value);
		return value;
	}
	PackedFloat32Array get_floats() {
		PackedFloat32Array values;
		const uint32_t size = get_uint32();
		if (int64_t(size) * 4 > left) {
			sound = false;
			return values;
		}
		values.resize_uninitialized(size);
		for (float &value : values.write) {
			value = get_float();
		}
		return values;
	}
	PackedByteArray get_bytes() {
		PackedByteArray values;
		const uint32_t size = get_uint32();
		const uint8_t *from = _take(size);
		if (sound) {
			values.resize_uninitialized(size);
			memcpy(values.ptrw(), from, size);
		}
		return values;
	}
};

} // namespace ClosedMeshInternal

// What a GranuleBody is made of, as numbers that depend on how warm it is and
// how far it has been cooked.
//
// Bodies share materials and read them on their own threads, so one must not be
// changed while a body of it is at work.
class GranuleMaterial : public RefCounted {
	GDCLASS(GranuleMaterial, RefCounted);

public:
	enum Table {
		TABLE_STIFFNESS,
		TABLE_YIELD_STRESS,
		TABLE_FLOW_TIME,
		TABLE_DONENESS_RATE,
		TABLE_MAX,
	};

private:
	// A row of values, one for each temperature, for each level of doneness.
	struct Values {
		PackedFloat32Array temperatures;
		PackedFloat32Array doneness_levels;
		PackedFloat32Array values;
	};

	Values tables[TABLE_MAX];
	double density = 1000.0;
	double friction = 0.6;
	double heat_diffusivity = 1.4e-7;
	double specific_heat = 3500.0;
	double max_stiffness = 30000.0;

	static String _find_flaw(Table p_table, const Values &p_values);

protected:
	static void _bind_methods();

public:
	void set_table(Table p_table, const PackedFloat32Array &p_values, const PackedFloat32Array &p_temperatures = PackedFloat32Array(), const PackedFloat32Array &p_doneness_levels = PackedFloat32Array());
	PackedFloat32Array get_table_values(Table p_table) const;
	PackedFloat32Array get_table_temperatures(Table p_table) const;
	PackedFloat32Array get_table_doneness_levels(Table p_table) const;
	double get_value(Table p_table, double p_temperature, double p_doneness = 0.0) const;

	void set_density(double p_density);
	double get_density() const { return density; }
	void set_friction(double p_friction);
	double get_friction() const { return friction; }
	void set_heat_diffusivity(double p_diffusivity);
	double get_heat_diffusivity() const { return heat_diffusivity; }
	void set_specific_heat(double p_heat);
	double get_specific_heat() const { return specific_heat; }
	void set_max_stiffness(double p_stiffness);
	double get_max_stiffness() const { return max_stiffness; }

	void write(ClosedMeshInternal::ByteWriter &r_writer) const;
	bool read(ClosedMeshInternal::ByteReader &r_reader);

	GranuleMaterial();
};

VARIANT_ENUM_CAST(GranuleMaterial::Table);
