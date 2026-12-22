/**************************************************************************/
/*  stretch_to_target_3d.cpp                                              */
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

#include "stretch_to_target_3d.h"

#include "core/config/engine.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "scene/main/scene_tree.h"

// How a child follows is stored on the child, so that it survives the child being renamed, moved or duplicated.
static const char *META_POSITION = "stretch_position";
static const char *META_KEEP_SCALE = "stretch_keep_scale";

void StretchToTarget3D::_queue_resolve() {
	if (!is_inside_tree()) {
		return;
	}
	if (!Thread::is_main_thread()) {
		// The list is not thread safe, and is read by the main thread once processing is done.
		callable_mp(this, &StretchToTarget3D::_queue_resolve_deferred).call_deferred();
		return;
	}
	_queue_resolve_deferred();
}

void StretchToTarget3D::_queue_resolve_deferred() {
	if (is_inside_tree() && !follower.in_list()) {
		get_tree()->transform_follower_list.add_last(&follower);
	}
}

void StretchToTarget3D::_observed_transform_changed() {
	// The moves this node makes itself are no reason to resolve it again.
	if (!resolving) {
		_queue_resolve();
	}
}

void StretchToTarget3D::_update_target() {
	Node3D *node = target.is_empty() ? nullptr : Object::cast_to<Node3D>(get_node_or_null(target));
	ObjectID id = node ? node->get_instance_id() : ObjectID();
	if (id == target_id) {
		return;
	}

	Node3D *old = ObjectDB::get_instance<Node3D>(target_id);
	if (!node && old && !old->is_inside_tree()) {
		// It may come back, and only observing it tells when.
		return;
	}
	if (old && old != this) {
		old->remove_transform_observer(get_instance_id());
	}
	target_id = id;
	if (node) {
		node->add_transform_observer(get_instance_id());
	}
}

Basis StretchToTarget3D::_compute_basis(const Vector3 &p_offset) const {
	const Basis current = get_transform().basis;

	real_t distance = p_offset.length();
	Vector3 z = distance > (real_t)CMP_EPSILON ? p_offset / distance : current.get_column(2).normalized();
	if (z.is_zero_approx()) {
		z = Vector3(0, 0, 1);
	}

	Vector3 x = up_vector.normalized().cross(z);
	if (x.length_squared() < (real_t)1e-6) {
		// Pointing along the up vector, which says nothing about the roll then: stay close to the current one.
		x = current.get_column(0).normalized();
		x -= z * z.dot(x);
		if (x.length_squared() < (real_t)1e-6) {
			x = z.get_any_perpendicular();
		}
	}
	x.normalize();

	return Basis(x, z.cross(x), z * MAX(distance, min_length));
}

StretchToTarget3D::ChildPosition StretchToTarget3D::_read_child_position(const Node *p_child) {
	int value = p_child->get_meta(META_POSITION, CHILD_POSITION_PROPORTIONAL);
	return (ChildPosition)CLAMP(value, (int)CHILD_POSITION_PROPORTIONAL, (int)CHILD_POSITION_FROM_END);
}

bool StretchToTarget3D::_read_child_keep_scale(const Node *p_child) {
	return p_child->get_meta(META_KEEP_SCALE, false);
}

void StretchToTarget3D::_pose_from_local(ChildPose &r_pose, const Transform3D &p_local, real_t p_length) {
	r_pose.pose = p_local;
	if (r_pose.position == CHILD_POSITION_FROM_START) {
		r_pose.pose.origin.z = p_local.origin.z * p_length;
	} else if (r_pose.position == CHILD_POSITION_FROM_END) {
		r_pose.pose.origin.z = (p_local.origin.z - 1) * p_length;
	}
	if (r_pose.keep_scale) {
		r_pose.pose.basis.rows[2] *= p_length;
	}
}

Transform3D StretchToTarget3D::_pose_to_local(const ChildPose &p_pose, real_t p_length) {
	Transform3D local = p_pose.pose;
	if (p_pose.position == CHILD_POSITION_FROM_START) {
		local.origin.z = p_pose.pose.origin.z / p_length;
	} else if (p_pose.position == CHILD_POSITION_FROM_END) {
		local.origin.z = 1 + p_pose.pose.origin.z / p_length;
	}
	if (p_pose.keep_scale) {
		// The node's own scale is undone in its space, so the two cancel out exactly, whichever way the child is turned.
		local.basis.rows[2] /= p_length;
	}
	return local;
}

void StretchToTarget3D::_update_children(real_t p_length) {
	const ObjectID self_id = get_instance_id();
	LocalVector<ObjectID> children;
	for (int i = 0; i < get_child_count(false); i++) {
		if (Object::cast_to<Node3D>(get_child(i, false))) {
			children.push_back(get_child(i, false)->get_instance_id());
		}
	}

	for (const ObjectID &id : children) {
		// Moving a child can run scripts, which may free or remove the next.
		Node3D *child = ObjectDB::get_instance<Node3D>(id);
		if (!child || child->get_parent() != this) {
			continue;
		}

		const ChildPosition position = _read_child_position(child);
		const bool keep_scale = _read_child_keep_scale(child);
		const Transform3D local = child->get_transform();

		HashMap<ObjectID, ChildPose>::Iterator E = child_poses.find(id);
		if (!E) {
			ChildPose pose;
			pose.position = position;
			pose.keep_scale = keep_scale;
			pose.applied = local;
			_pose_from_local(pose, local, length);
			E = child_poses.insert(id, pose);
		} else if (local != E->value.applied && !E->value.overridden) {
			// Something else moved it: that is its pose from now on.
			_pose_from_local(E->value, local, length);
			E->value.applied = local;
		}

		// Poses are kept, and only converted when a setting changes, so they do not drift however often this runs.
		ChildPose pose = E->value;
		if (pose.position != position) {
			// Stay in place at the length the child was last seen at.
			Transform3D placed = _pose_to_local(pose, length);
			ChildPose moved;
			moved.position = position;
			_pose_from_local(moved, placed, length);
			pose.pose.origin = moved.pose.origin;
			pose.position = position;
		}
		pose.keep_scale = keep_scale;

		const Transform3D wanted = _pose_to_local(pose, p_length);
		const bool changed = wanted != pose.applied;
		pose.applied = wanted;
		E->value = pose;

		if (position != CHILD_POSITION_PROPORTIONAL || keep_scale) {
			child->add_transform_observer(self_id);
		} else {
			child->remove_transform_observer(self_id);
		}

		if (changed) {
			child->set_transform(wanted);
			// Looked up again, as scripts may have run.
			child = ObjectDB::get_instance<Node3D>(id);
			E = child_poses.find(id);
			if (child && E) {
				E->value.overridden = child->get_transform() != wanted;
			}
		}
	}

	if (child_poses.size() > children.size()) {
		LocalVector<ObjectID> gone;
		for (const KeyValue<ObjectID, ChildPose> &E : child_poses) {
			if (!children.has(E.key)) {
				gone.push_back(E.key);
			}
		}
		for (const ObjectID &id : gone) {
			Node3D *child = ObjectDB::get_instance<Node3D>(id);
			if (child && id != target_id) {
				child->remove_transform_observer(self_id);
			}
			child_poses.erase(id);
		}
	}

	length = p_length;
}

void StretchToTarget3D::resolve_observed_transforms() {
	if (!active || !is_inside_tree() || resolving) {
		return;
	}

	_update_target();
	Node3D *node = ObjectDB::get_instance<Node3D>(target_id);
	if (!node || !node->is_inside_tree() || node == this || is_ancestor_of(node)) {
		return;
	}

	// In the parent's space nothing changes when the node and its target move as one, and a scaled parent needs no care.
	Vector3 offset = node->get_global_transform().origin;
	real_t rounding = 0;
	const Node3D *parent = get_parent_node_3d();
	if (parent) {
		const Transform3D parent_transform = parent->get_global_transform();
		if (parent_transform.basis.determinant() == 0) {
			return;
		}
		const Transform3D parent_inverse = parent_transform.affine_inverse();
		offset = parent_inverse.xform(offset);
		// Far from the world's origin, going to the parent's space rounds by more the farther it is.
		rounding = parent_inverse.origin.length() * (real_t)1e-6;
	}
	offset -= get_position();
	if (!Math::is_finite(offset.length())) {
		return;
	}

	resolving = true;

	real_t new_length = length;
	// The comparison is approximate, or rounding would count as a move when both move together.
	// It is against what was last applied, so slow moves add up until they count.
	const real_t tolerance = MAX(offset.length() * (real_t)CMP_EPSILON, rounding);
	if (!applied || offset.distance_to(applied_offset) > tolerance || up_vector != applied_up || get_transform().basis != applied_basis) {
		const Basis new_basis = _compute_basis(offset);
		new_length = MAX(offset.length(), min_length);
		applied = true;
		applied_offset = offset;
		applied_up = up_vector;
		applied_basis = new_basis;
		if (get_transform().basis != new_basis) {
			set_basis(new_basis);
		}
	}
	_update_children(new_length);

	resolving = false;
}

void StretchToTarget3D::_stop_observing() {
	const ObjectID self_id = get_instance_id();
	Node3D *node = ObjectDB::get_instance<Node3D>(target_id);
	if (node) {
		node->remove_transform_observer(self_id);
	}
	target_id = ObjectID();
	for (const KeyValue<ObjectID, ChildPose> &E : child_poses) {
		Node3D *child = ObjectDB::get_instance<Node3D>(E.key);
		if (child) {
			child->remove_transform_observer(self_id);
		}
	}
	remove_transform_observer(self_id);
}

void StretchToTarget3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			// Its own moves, and its parents', reach it the same way as the target's.
			add_transform_observer(get_instance_id());
			applied = false;
			_queue_resolve();
		} break;

		case NOTIFICATION_EXIT_TREE: {
			_stop_observing();
			if (follower.in_list()) {
				get_tree()->transform_follower_list.remove(&follower);
			}
		} break;

		case NOTIFICATION_CHILD_ORDER_CHANGED: {
			_queue_resolve();
			if (Engine::get_singleton()->is_editor_hint()) {
				notify_property_list_changed();
			}
		} break;
	}
}

Node3D *StretchToTarget3D::_get_child_from_property(const String &p_name, String &r_setting) const {
	if (!p_name.begins_with("children/") || p_name.get_slice_count("/") != 3) {
		return nullptr;
	}
	r_setting = p_name.get_slicec('/', 2);
	const String child_name = p_name.get_slicec('/', 1);
	for (int i = 0; i < get_child_count(false); i++) {
		Node *child = get_child(i, false);
		if (child->get_name() == child_name) {
			return Object::cast_to<Node3D>(child);
		}
	}
	return nullptr;
}

bool StretchToTarget3D::_set(const StringName &p_name, const Variant &p_value) {
	if (p_name == SNAME("_stretch_length")) {
		length = MAX((real_t)p_value, (real_t)CMP_EPSILON);
		return true;
	}

	String setting;
	Node3D *child = _get_child_from_property(p_name, setting);
	if (!child) {
		return false;
	}
	if (setting == "position") {
		set_child_position(child, (ChildPosition)(int)p_value);
	} else if (setting == "keep_scale") {
		set_child_keep_scale(child, p_value);
	} else {
		return false;
	}
	return true;
}

bool StretchToTarget3D::_get(const StringName &p_name, Variant &r_ret) const {
	if (p_name == SNAME("_stretch_length")) {
		r_ret = length;
		return true;
	}

	String setting;
	Node3D *child = _get_child_from_property(p_name, setting);
	if (!child) {
		return false;
	}
	if (setting == "position") {
		r_ret = _read_child_position(child);
	} else if (setting == "keep_scale") {
		r_ret = _read_child_keep_scale(child);
	} else {
		return false;
	}
	return true;
}

void StretchToTarget3D::_get_property_list(List<PropertyInfo> *p_list) const {
	p_list->push_back(PropertyInfo(Variant::FLOAT, "_stretch_length", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_NO_EDITOR | PROPERTY_USAGE_INTERNAL));

	// Only for editing: the values are saved with the children.
	for (int i = 0; i < get_child_count(false); i++) {
		const Node3D *child = Object::cast_to<Node3D>(get_child(i, false));
		if (child) {
			const String prefix = "children/" + String(child->get_name()) + "/";
			p_list->push_back(PropertyInfo(Variant::INT, prefix + "position", PROPERTY_HINT_ENUM, "Proportional,From Start,From End", PROPERTY_USAGE_EDITOR));
			p_list->push_back(PropertyInfo(Variant::BOOL, prefix + "keep_scale", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_EDITOR));
		}
	}
}

void StretchToTarget3D::set_target(const NodePath &p_target) {
	ERR_MAIN_THREAD_GUARD;
	if (target == p_target) {
		return;
	}
	target = p_target;
	_queue_resolve();
	update_configuration_warnings();
}

NodePath StretchToTarget3D::get_target() const {
	return target;
}

void StretchToTarget3D::set_up_vector(const Vector3 &p_up_vector) {
	ERR_MAIN_THREAD_GUARD;
	up_vector = p_up_vector;
	_queue_resolve();
}

Vector3 StretchToTarget3D::get_up_vector() const {
	return up_vector;
}

void StretchToTarget3D::set_min_length(real_t p_min_length) {
	ERR_MAIN_THREAD_GUARD;
	// The children's transforms are divided by the length, so it can never be zero.
	min_length = MAX(p_min_length, (real_t)CMP_EPSILON);
	applied = false;
	_queue_resolve();
}

real_t StretchToTarget3D::get_min_length() const {
	return min_length;
}

void StretchToTarget3D::set_active(bool p_active) {
	ERR_MAIN_THREAD_GUARD;
	active = p_active;
	_queue_resolve();
}

bool StretchToTarget3D::is_active() const {
	return active;
}

void StretchToTarget3D::set_child_position(Node3D *p_child, ChildPosition p_position) {
	ERR_MAIN_THREAD_GUARD;
	ERR_FAIL_NULL(p_child);
	ERR_FAIL_COND_MSG(p_child->get_parent() != this, "The node is not a child of this StretchToTarget3D.");
	ERR_FAIL_INDEX((int)p_position, 3);
	if (_read_child_position(p_child) == p_position) {
		return;
	}
	// Take in where the children are now, under the settings that put them there.
	_update_children(length);
	p_child->set_meta(META_POSITION, p_position == CHILD_POSITION_PROPORTIONAL ? Variant() : Variant(p_position));
	_update_children(length);
}

StretchToTarget3D::ChildPosition StretchToTarget3D::get_child_position(const Node3D *p_child) const {
	ERR_FAIL_NULL_V(p_child, CHILD_POSITION_PROPORTIONAL);
	return _read_child_position(p_child);
}

void StretchToTarget3D::set_child_keep_scale(Node3D *p_child, bool p_keep_scale) {
	ERR_MAIN_THREAD_GUARD;
	ERR_FAIL_NULL(p_child);
	ERR_FAIL_COND_MSG(p_child->get_parent() != this, "The node is not a child of this StretchToTarget3D.");
	if (_read_child_keep_scale(p_child) == p_keep_scale) {
		return;
	}
	_update_children(length);
	p_child->set_meta(META_KEEP_SCALE, p_keep_scale ? Variant(true) : Variant());
	_update_children(length);
}

bool StretchToTarget3D::is_child_keeping_scale(const Node3D *p_child) const {
	ERR_FAIL_NULL_V(p_child, false);
	return _read_child_keep_scale(p_child);
}

void StretchToTarget3D::force_update() {
	ERR_MAIN_THREAD_GUARD;
	ERR_FAIL_COND(!is_inside_tree());
	applied = false;
	resolve_observed_transforms();
}

PackedStringArray StretchToTarget3D::get_configuration_warnings() const {
	PackedStringArray warnings = Node3D::get_configuration_warnings();

	const Node3D *node = target.is_empty() ? nullptr : Object::cast_to<Node3D>(get_node_or_null(target));
	if (!node) {
		warnings.push_back(RTR("The \"Target\" property must point to a valid Node3D or Node3D-derived node to work."));
	} else if (node == this || is_ancestor_of(node)) {
		warnings.push_back(RTR("The target can't be this node or one of its descendants, as they move with it."));
	}

	return warnings;
}

void StretchToTarget3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_target", "target"), &StretchToTarget3D::set_target);
	ClassDB::bind_method(D_METHOD("get_target"), &StretchToTarget3D::get_target);
	ClassDB::bind_method(D_METHOD("set_up_vector", "up_vector"), &StretchToTarget3D::set_up_vector);
	ClassDB::bind_method(D_METHOD("get_up_vector"), &StretchToTarget3D::get_up_vector);
	ClassDB::bind_method(D_METHOD("set_min_length", "min_length"), &StretchToTarget3D::set_min_length);
	ClassDB::bind_method(D_METHOD("get_min_length"), &StretchToTarget3D::get_min_length);
	ClassDB::bind_method(D_METHOD("set_active", "active"), &StretchToTarget3D::set_active);
	ClassDB::bind_method(D_METHOD("is_active"), &StretchToTarget3D::is_active);

	ClassDB::bind_method(D_METHOD("set_child_position", "child", "position"), &StretchToTarget3D::set_child_position);
	ClassDB::bind_method(D_METHOD("get_child_position", "child"), &StretchToTarget3D::get_child_position);
	ClassDB::bind_method(D_METHOD("set_child_keep_scale", "child", "keep_scale"), &StretchToTarget3D::set_child_keep_scale);
	ClassDB::bind_method(D_METHOD("is_child_keeping_scale", "child"), &StretchToTarget3D::is_child_keeping_scale);

	ClassDB::bind_method(D_METHOD("force_update"), &StretchToTarget3D::force_update);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "active"), "set_active", "is_active");
	ADD_PROPERTY(PropertyInfo(Variant::NODE_PATH, "target", PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Node3D"), "set_target", "get_target");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "up_vector"), "set_up_vector", "get_up_vector");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "min_length", PROPERTY_HINT_RANGE, "0.001,10,0.001,or_greater,suffix:m"), "set_min_length", "get_min_length");

	BIND_ENUM_CONSTANT(CHILD_POSITION_PROPORTIONAL);
	BIND_ENUM_CONSTANT(CHILD_POSITION_FROM_START);
	BIND_ENUM_CONSTANT(CHILD_POSITION_FROM_END);
}

StretchToTarget3D::StretchToTarget3D() :
		follower(this) {
}
