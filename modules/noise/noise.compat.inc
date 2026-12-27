/**************************************************************************/
/*  noise.compat.inc                                                      */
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

#ifndef DISABLE_DEPRECATED

#include "core/object/class_db.h"

Ref<Image> Noise::_get_image_bind_compat_no_format(int p_width, int p_height, bool p_invert, bool p_in_3d_space, bool p_normalize) const {
	return get_image(p_width, p_height, p_invert, p_in_3d_space, p_normalize);
}

Ref<Image> Noise::_get_seamless_image_bind_compat_no_format(int p_width, int p_height, bool p_invert, bool p_in_3d_space, real_t p_blend_skirt, bool p_normalize) const {
	return get_seamless_image(p_width, p_height, p_invert, p_in_3d_space, p_blend_skirt, p_normalize);
}

TypedArray<Image> Noise::_get_image_3d_bind_compat_no_format(int p_width, int p_height, int p_depth, bool p_invert, bool p_normalize) const {
	return get_image_3d(p_width, p_height, p_depth, p_invert, p_normalize);
}

TypedArray<Image> Noise::_get_seamless_image_3d_bind_compat_no_format(int p_width, int p_height, int p_depth, bool p_invert, real_t p_blend_skirt, bool p_normalize) const {
	return get_seamless_image_3d(p_width, p_height, p_depth, p_invert, p_blend_skirt, p_normalize);
}

void Noise::_bind_compatibility_methods() {
	ClassDB::bind_compatibility_method(D_METHOD("get_image", "width", "height", "invert", "in_3d_space", "normalize"), &Noise::_get_image_bind_compat_no_format, DEFVAL(false), DEFVAL(false), DEFVAL(true));
	ClassDB::bind_compatibility_method(D_METHOD("get_seamless_image", "width", "height", "invert", "in_3d_space", "skirt", "normalize"), &Noise::_get_seamless_image_bind_compat_no_format, DEFVAL(false), DEFVAL(false), DEFVAL(0.1), DEFVAL(true));
	ClassDB::bind_compatibility_method(D_METHOD("get_image_3d", "width", "height", "depth", "invert", "normalize"), &Noise::_get_image_3d_bind_compat_no_format, DEFVAL(false), DEFVAL(true));
	ClassDB::bind_compatibility_method(D_METHOD("get_seamless_image_3d", "width", "height", "depth", "invert", "skirt", "normalize"), &Noise::_get_seamless_image_3d_bind_compat_no_format, DEFVAL(false), DEFVAL(0.1), DEFVAL(true));
}

#endif // DISABLE_DEPRECATED
