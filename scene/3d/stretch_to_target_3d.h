/**************************************************************************/
/*  stretch_to_target_3d.h                                                */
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

#include "core/templates/hash_map.h"
#include "scene/3d/node_3d.h"

class StretchToTarget3D : public Node3D {
	GDCLASS(StretchToTarget3D, Node3D);

public:
	enum ChildPosition {
		CHILD_POSITION_PROPORTIONAL,
		CHILD_POSITION_FROM_START,
		CHILD_POSITION_FROM_END,
	};

private:
	struct ChildPose {
		ChildPosition position = CHILD_POSITION_PROPORTIONAL;
		bool keep_scale = false;

		// The pose the child is meant to have. Along Z its origin is a fraction of the length when the position is
		// proportional, and otherwise a distance from the start or the end.
		Transform3D pose;

		// The local transform last given to the child. Any other found there means that something else moved it.
		Transform3D applied;

		// The child did not keep the transform it was given, as a body synced to physics does not.
		// What its transform then says is no new pose.
		bool overridden = false;
	};

	NodePath target;
	ObjectID target_id;
	Vector3 up_vector = Vector3(0, 1, 0);
	real_t min_length = 0.001;
	bool active = true;

	// The length the children's local transforms were last computed for. It is saved with the scene: the poses are
	// worked out from it, and the node's own basis may be overwritten before that.
	real_t length = 1.0;

	bool applied = false;
	Vector3 applied_offset;
	Vector3 applied_up;
	Basis applied_basis;

	HashMap<ObjectID, ChildPose> child_poses;

	SelfList<Node3D> follower;
	bool resolving = false;

	void _queue_resolve();
	void _queue_resolve_deferred();
	void _update_target();
	Basis _compute_basis(const Vector3 &p_offset) const;

	static ChildPosition _read_child_position(const Node *p_child);
	static bool _read_child_keep_scale(const Node *p_child);
	static void _pose_from_local(ChildPose &r_pose, const Transform3D &p_local, real_t p_length);
	static Transform3D _pose_to_local(const ChildPose &p_pose, real_t p_length);
	void _update_children(real_t p_length);
	void _stop_observing();

	Node3D *_get_child_from_property(const String &p_name, String &r_setting) const;

protected:
	static void _bind_methods();
	void _notification(int p_what);
	bool _set(const StringName &p_name, const Variant &p_value);
	bool _get(const StringName &p_name, Variant &r_ret) const;
	void _get_property_list(List<PropertyInfo> *p_list) const;

	virtual void _observed_transform_changed() override;

public:
	virtual void resolve_observed_transforms() override;

	void set_target(const NodePath &p_target);
	NodePath get_target() const;

	void set_up_vector(const Vector3 &p_up_vector);
	Vector3 get_up_vector() const;

	void set_min_length(real_t p_min_length);
	real_t get_min_length() const;

	void set_active(bool p_active);
	bool is_active() const;

	void set_child_position(Node3D *p_child, ChildPosition p_position);
	ChildPosition get_child_position(const Node3D *p_child) const;

	void set_child_keep_scale(Node3D *p_child, bool p_keep_scale);
	bool is_child_keeping_scale(const Node3D *p_child) const;

	void force_update();

	PackedStringArray get_configuration_warnings() const override;

	StretchToTarget3D();
};

VARIANT_ENUM_CAST(StretchToTarget3D::ChildPosition);
