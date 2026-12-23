/**************************************************************************/
/*  granule_simd.h                                                        */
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

#include "core/math/math_funcs.h"
#include "core/typedefs.h"

#if defined(__x86_64__) || defined(_M_X64)
#define GRANULE_SSE
#include <emmintrin.h>
#endif

// Four floats worked on at once. Without SSE the same operations are done one
// float after the other, so the numbers come out the same.
namespace ClosedMeshInternal {

struct alignas(16) Float4 {
	float v[4];
};

#ifdef GRANULE_SSE

struct Lanes {
	__m128 m;

	_FORCE_INLINE_ static Lanes load(const Float4 &p_from) { return { _mm_load_ps(p_from.v) }; }
	// From anywhere, in line with other fours or not.
	_FORCE_INLINE_ static Lanes load_loose(const float *p_from) { return { _mm_loadu_ps(p_from) }; }
	_FORCE_INLINE_ static Lanes of(float p_a, float p_b, float p_c, float p_d) { return { _mm_setr_ps(p_a, p_b, p_c, p_d) }; }
	_FORCE_INLINE_ void store(Float4 &r_to) const { _mm_store_ps(r_to.v, m); }
	_FORCE_INLINE_ static Lanes all(float p_value) { return { _mm_set1_ps(p_value) }; }
	_FORCE_INLINE_ static Lanes zero() { return { _mm_setzero_ps() }; }

	_FORCE_INLINE_ Lanes operator+(Lanes p_o) const { return { _mm_add_ps(m, p_o.m) }; }
	_FORCE_INLINE_ Lanes operator-(Lanes p_o) const { return { _mm_sub_ps(m, p_o.m) }; }
	_FORCE_INLINE_ Lanes operator*(Lanes p_o) const { return { _mm_mul_ps(m, p_o.m) }; }
	_FORCE_INLINE_ Lanes operator/(Lanes p_o) const { return { _mm_div_ps(m, p_o.m) }; }
	_FORCE_INLINE_ Lanes max(Lanes p_o) const { return { _mm_max_ps(m, p_o.m) }; }
	_FORCE_INLINE_ Lanes min(Lanes p_o) const { return { _mm_min_ps(m, p_o.m) }; }
	_FORCE_INLINE_ Lanes sqrt() const { return { _mm_sqrt_ps(m) }; }

	// Bits set where this is above the other, for `any` and `keep`.
	_FORCE_INLINE_ Lanes above(Lanes p_o) const { return { _mm_cmpgt_ps(m, p_o.m) }; }
	_FORCE_INLINE_ bool any() const { return _mm_movemask_ps(m) != 0; }
	_FORCE_INLINE_ bool every() const { return _mm_movemask_ps(m) == 15; }
	_FORCE_INLINE_ Lanes keep(Lanes p_value) const { return { _mm_and_ps(m, p_value.m) }; }

	// One of the four in all of them.
	template <int I>
	_FORCE_INLINE_ Lanes spread() const { return { _mm_shuffle_ps(m, m, _MM_SHUFFLE(I, I, I, I)) }; }
};

// Takes numbers too small for the normal format as zero while it is there. They
// come up as a body comes to rest, and each costs a hundred times the others.
class FlushTinyFloats {
	unsigned int saved;

public:
	FlushTinyFloats() {
		saved = _mm_getcsr();
		_mm_setcsr(saved | 0x8040);
	}
	~FlushTinyFloats() { _mm_setcsr(saved); }
};

#else

struct Lanes {
	float m[4];

#define GRANULE_EACH(m_value) \
	Lanes r; \
	for (int i = 0; i < 4; i++) { \
		r.m[i] = m_value; \
	} \
	return r;

	_FORCE_INLINE_ static Lanes load(const Float4 &p_from){ GRANULE_EACH(p_from.v[i]) }
	_FORCE_INLINE_ static Lanes load_loose(const float *p_from){ GRANULE_EACH(p_from[i]) }
	_FORCE_INLINE_ static Lanes of(float p_a, float p_b, float p_c, float p_d) { return { { p_a, p_b, p_c, p_d } }; }
	_FORCE_INLINE_ void store(Float4 &r_to) const {
		for (int i = 0; i < 4; i++) {
			r_to.v[i] = m[i];
		}
	}
	_FORCE_INLINE_ static Lanes all(float p_value){ GRANULE_EACH(p_value) }
	_FORCE_INLINE_ static Lanes zero(){ GRANULE_EACH(0.0f) }

	_FORCE_INLINE_ Lanes operator+(Lanes p_o) const { GRANULE_EACH(m[i] + p_o.m[i]) }
	_FORCE_INLINE_ Lanes operator-(Lanes p_o) const { GRANULE_EACH(m[i] - p_o.m[i]) }
	_FORCE_INLINE_ Lanes operator*(Lanes p_o) const { GRANULE_EACH(m[i] * p_o.m[i]) }
	_FORCE_INLINE_ Lanes operator/(Lanes p_o) const { GRANULE_EACH(m[i] / p_o.m[i]) }
	_FORCE_INLINE_ Lanes max(Lanes p_o) const { GRANULE_EACH(m[i] > p_o.m[i] ? m[i] : p_o.m[i]) }
	_FORCE_INLINE_ Lanes min(Lanes p_o) const { GRANULE_EACH(m[i] < p_o.m[i] ? m[i] : p_o.m[i]) }
	_FORCE_INLINE_ Lanes sqrt() const { GRANULE_EACH(Math::sqrt(m[i])) }

	// One where this is above the other and zero elsewhere, for `any` and `keep`.
	_FORCE_INLINE_ Lanes above(Lanes p_o) const { GRANULE_EACH(m[i] > p_o.m[i] ? 1.0f : 0.0f) }
	_FORCE_INLINE_ bool any() const { return m[0] != 0.0f || m[1] != 0.0f || m[2] != 0.0f || m[3] != 0.0f; }
	_FORCE_INLINE_ bool every() const { return m[0] != 0.0f && m[1] != 0.0f && m[2] != 0.0f && m[3] != 0.0f; }
	_FORCE_INLINE_ Lanes keep(Lanes p_value) const { GRANULE_EACH(m[i] != 0.0f ? p_value.m[i] : 0.0f) }

	template <int I>
	_FORCE_INLINE_ Lanes spread() const { GRANULE_EACH(m[I]) }

#undef GRANULE_EACH
};

class FlushTinyFloats {
public:
	FlushTinyFloats() {}
	~FlushTinyFloats() {}
};

#endif // GRANULE_SSE

// Three numbers, or a vector, for each of four granules.
struct Vec3x4 {
	Lanes x, y, z;

	_FORCE_INLINE_ Vec3x4 operator+(const Vec3x4 &p_v) const { return { x + p_v.x, y + p_v.y, z + p_v.z }; }
	_FORCE_INLINE_ Vec3x4 operator-(const Vec3x4 &p_v) const { return { x - p_v.x, y - p_v.y, z - p_v.z }; }
	_FORCE_INLINE_ Vec3x4 operator*(Lanes p_s) const { return { x * p_s, y * p_s, z * p_s }; }
	_FORCE_INLINE_ Lanes dot(const Vec3x4 &p_v) const { return x * p_v.x + y * p_v.y + z * p_v.z; }
	_FORCE_INLINE_ Vec3x4 cross(const Vec3x4 &p_v) const { return { y * p_v.z - z * p_v.y, z * p_v.x - x * p_v.z, x * p_v.y - y * p_v.x }; }
};

// The nine numbers of a matrix, column after column, for each of four granules.
struct Float4x9 {
	Float4 m[9];
};

struct Mat3x4 {
	Vec3x4 c[3];

	_FORCE_INLINE_ static Mat3x4 load(const Float4x9 &p_from) {
		Mat3x4 r;
		for (int i = 0; i < 3; i++) {
			r.c[i] = { Lanes::load(p_from.m[i * 3]), Lanes::load(p_from.m[i * 3 + 1]), Lanes::load(p_from.m[i * 3 + 2]) };
		}
		return r;
	}
	_FORCE_INLINE_ void store(Float4x9 &r_to) const {
		for (int i = 0; i < 3; i++) {
			c[i].x.store(r_to.m[i * 3]);
			c[i].y.store(r_to.m[i * 3 + 1]);
			c[i].z.store(r_to.m[i * 3 + 2]);
		}
	}
	_FORCE_INLINE_ Vec3x4 operator*(const Vec3x4 &p_v) const { return c[0] * p_v.x + c[1] * p_v.y + c[2] * p_v.z; }
	_FORCE_INLINE_ Mat3x4 operator*(const Mat3x4 &p_m) const { return { { *this * p_m.c[0], *this * p_m.c[1], *this * p_m.c[2] } }; }
	// Times a matrix that has nothing outside its diagonal.
	_FORCE_INLINE_ Mat3x4 stretched(const Float4x9 &p_diagonal) const {
		return { { c[0] * Lanes::load(p_diagonal.m[0]), c[1] * Lanes::load(p_diagonal.m[4]), c[2] * Lanes::load(p_diagonal.m[8]) } };
	}
	_FORCE_INLINE_ Mat3x4 transposed() const {
		return { { { c[0].x, c[1].x, c[2].x }, { c[0].y, c[1].y, c[2].y }, { c[0].z, c[1].z, c[2].z } } };
	}
	// How the determinant changes with each number, and the transpose of the
	// inverse times it.
	_FORCE_INLINE_ Mat3x4 cofactors() const { return { { c[1].cross(c[2]), c[2].cross(c[0]), c[0].cross(c[1]) } }; }
	_FORCE_INLINE_ Lanes determinant() const { return c[0].dot(c[1].cross(c[2])); }
	// The inverse of a matrix whose determinant is one.
	_FORCE_INLINE_ Mat3x4 unit_inverse() const {
		return cofactors().transposed();
	}
};

} // namespace ClosedMeshInternal
