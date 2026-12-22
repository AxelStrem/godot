/**************************************************************************/
/*  jolt_physics_world_3d.cpp                                             */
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

#include "jolt_physics_world_3d.h"

#include "../objects/jolt_area_3d.h"
#include "../objects/jolt_body_3d.h"
#include "../shapes/jolt_box_shape_3d.h"
#include "../shapes/jolt_capsule_shape_3d.h"
#include "../shapes/jolt_concave_polygon_shape_3d.h"
#include "../shapes/jolt_convex_polygon_shape_3d.h"
#include "../shapes/jolt_cylinder_shape_3d.h"
#include "../shapes/jolt_height_map_shape_3d.h"
#include "../shapes/jolt_separation_ray_shape_3d.h"
#include "../shapes/jolt_sphere_shape_3d.h"
#include "../shapes/jolt_world_boundary_shape_3d.h"
#include "jolt_space_3d.h"
#include "jolt_temp_allocator.h"

#include "core/object/class_db.h"

#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSettings.h>

#define ERR_FAIL_FREED() ERR_FAIL_NULL_MSG(space, "This JoltPhysicsWorld3D was freed when the engine shut down.")
#define ERR_FAIL_FREED_V(m_retval) ERR_FAIL_NULL_V_MSG(space, m_retval, "This JoltPhysicsWorld3D was freed when the engine shut down.")

RID JoltPhysicsWorld3D::_make_rid() {
	// Objects use their RIDs only to tell each other apart, in collision exceptions and contacts,
	// so these need only be unique within the world.
	return RID::from_uint64(next_rid++);
}

JoltBody3D *JoltPhysicsWorld3D::_get_body(int p_body) const {
	ERR_FAIL_INDEX_V(p_body, (int)bodies.size(), nullptr);
	return bodies[p_body];
}

JoltShape3D *JoltPhysicsWorld3D::_get_shape(int p_shape) const {
	ERR_FAIL_INDEX_V(p_shape, (int)shapes.size(), nullptr);
	return shapes[p_shape];
}

void JoltPhysicsWorld3D::_update_job_system() {
	if (job_system == nullptr || job_system_thread_count != thread_count) {
		// No step is running, so no job of the old system is left.
		delete job_system;
		job_system = nullptr;

		if (thread_count <= 1) {
			// Runs every job on the stepping thread as it is queued.
			job_system = new JPH::JobSystemSingleThreaded(JPH::cMaxPhysicsJobs);
		} else {
			// Threads of the world's own, rather than `WorkerThreadPool` tasks like the server's
			// `JoltJobSystem`: a world stepped from a pool task would otherwise wait on tasks queued
			// behind other worlds, slow the main physics step by filling the pool, and hang at exit,
			// when the pool stops taking tasks from a thread it already counts as idle. The stepping
			// thread works through the jobs too, so it is one of the threads.
			job_system = new JPH::JobSystemThreadPool(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, thread_count - 1);
		}

		job_system_thread_count = thread_count;
		space->set_job_system(job_system);
	}
}

void JoltPhysicsWorld3D::_update_temp_allocator() {
	if (temp_allocator == nullptr || temp_allocator_mib != temp_memory_mib) {
		delete temp_allocator;
		temp_allocator = new JoltTempAllocator((uint64_t)temp_memory_mib * 1024 * 1024);
		temp_allocator_mib = temp_memory_mib;
		space->set_temp_allocator(temp_allocator);
	}
}

bool JoltPhysicsWorld3D::_is_settled() const {
	for (const JoltBody3D *body : bodies) {
		if (body->in_space() && body->is_rigid() && !body->is_sleeping()) {
			return false;
		}
	}

	return true;
}

void JoltPhysicsWorld3D::_free_jolt_state() {
	if (space == nullptr) {
		return;
	}

	// The order of `JoltPhysicsServer3D::free_rid`: bodies, then the space with its default area,
	// then the shapes, which no object uses any more.
	for (JoltBody3D *body : bodies) {
		body->set_space(nullptr);
		memdelete(body);
	}
	bodies.clear();

	JoltArea3D *default_area = space->get_default_area();
	default_area->set_space(nullptr);
	memdelete(default_area);

	memdelete(space);
	space = nullptr;

	for (JoltShape3D *shape : shapes) {
		shape->remove_self();
		memdelete(shape);
	}
	shapes.clear();

	delete job_system;
	job_system = nullptr;

	delete temp_allocator;
	temp_allocator = nullptr;
}

void JoltPhysicsWorld3D::free_all_worlds() {
	MutexLock registry_lock(registry_mutex);

	while (SelfList<JoltPhysicsWorld3D> *E = registry.first()) {
		JoltPhysicsWorld3D *world = E->self();
		// Stops a step running on another thread at its next step, which the lock below waits for.
		world->cancelled.store(true);
		MutexLock lock(world->mutex);
		world->_free_jolt_state();
		registry.remove(E);
		print_verbose("Jolt Physics: freed a JoltPhysicsWorld3D still referenced at shutdown.");
	}
}

void JoltPhysicsWorld3D::set_thread_count(int p_count) {
	ERR_FAIL_COND_MSG(p_count < 1, "The thread count must be at least 1.");
	MutexLock lock(mutex);
	thread_count = p_count;
}

int JoltPhysicsWorld3D::get_thread_count() const {
	MutexLock lock(mutex);
	return thread_count;
}

void JoltPhysicsWorld3D::set_temp_memory_mib(int p_mib) {
	ERR_FAIL_COND_MSG(p_mib < 1, "The temporary memory must be at least 1 MiB.");
	MutexLock lock(mutex);
	temp_memory_mib = p_mib;
}

int JoltPhysicsWorld3D::get_temp_memory_mib() const {
	MutexLock lock(mutex);
	return temp_memory_mib;
}

void JoltPhysicsWorld3D::set_area_param(PS3DE::AreaParameter p_param, const Variant &p_value) {
	MutexLock lock(mutex);
	ERR_FAIL_FREED();
	space->get_default_area()->set_param(p_param, p_value);
}

Variant JoltPhysicsWorld3D::get_area_param(PS3DE::AreaParameter p_param) const {
	MutexLock lock(mutex);
	ERR_FAIL_FREED_V(Variant());
	return space->get_default_area()->get_param(p_param);
}

int JoltPhysicsWorld3D::shape_create(PS3DE::ShapeType p_type) {
	MutexLock lock(mutex);
	ERR_FAIL_FREED_V(-1);

	JoltShape3D *shape = nullptr;

	switch (p_type) {
		case PS3DE::SHAPE_WORLD_BOUNDARY: {
			shape = memnew(JoltWorldBoundaryShape3D);
		} break;
		case PS3DE::SHAPE_SEPARATION_RAY: {
			shape = memnew(JoltSeparationRayShape3D);
		} break;
		case PS3DE::SHAPE_SPHERE: {
			shape = memnew(JoltSphereShape3D);
		} break;
		case PS3DE::SHAPE_BOX: {
			shape = memnew(JoltBoxShape3D);
		} break;
		case PS3DE::SHAPE_CAPSULE: {
			shape = memnew(JoltCapsuleShape3D);
		} break;
		case PS3DE::SHAPE_CYLINDER: {
			shape = memnew(JoltCylinderShape3D);
		} break;
		case PS3DE::SHAPE_CONVEX_POLYGON: {
			shape = memnew(JoltConvexPolygonShape3D);
		} break;
		case PS3DE::SHAPE_CONCAVE_POLYGON: {
			shape = memnew(JoltConcavePolygonShape3D);
		} break;
		case PS3DE::SHAPE_HEIGHTMAP: {
			shape = memnew(JoltHeightMapShape3D);
		} break;
		default: {
			ERR_FAIL_V_MSG(-1, vformat("Shape type %d is not supported by JoltPhysicsWorld3D.", p_type));
		}
	}

	shape->set_rid(_make_rid());
	shapes.push_back(shape);
	return (int)shapes.size() - 1;
}

void JoltPhysicsWorld3D::shape_set_data(int p_shape, const Variant &p_data) {
	MutexLock lock(mutex);
	ERR_FAIL_FREED();
	JoltShape3D *shape = _get_shape(p_shape);
	ERR_FAIL_NULL(shape);
	shape->set_data(p_data);
}

int JoltPhysicsWorld3D::body_create() {
	MutexLock lock(mutex);
	ERR_FAIL_FREED_V(-1);

	JoltBody3D *body = memnew(JoltBody3D);
	body->set_rid(_make_rid());
	bodies.push_back(body);
	return (int)bodies.size() - 1;
}

void JoltPhysicsWorld3D::body_set_mode(int p_body, PS3DE::BodyMode p_mode) {
	MutexLock lock(mutex);
	ERR_FAIL_FREED();
	JoltBody3D *body = _get_body(p_body);
	ERR_FAIL_NULL(body);
	body->set_mode(p_mode);
}

void JoltPhysicsWorld3D::body_add_shape(int p_body, int p_shape, const Transform3D &p_transform, bool p_disabled) {
	MutexLock lock(mutex);
	ERR_FAIL_FREED();
	JoltBody3D *body = _get_body(p_body);
	ERR_FAIL_NULL(body);
	JoltShape3D *shape = _get_shape(p_shape);
	ERR_FAIL_NULL(shape);
	body->add_shape(shape, p_transform, p_disabled);
}

void JoltPhysicsWorld3D::body_set_param(int p_body, PS3DE::BodyParameter p_param, const Variant &p_value) {
	MutexLock lock(mutex);
	ERR_FAIL_FREED();
	JoltBody3D *body = _get_body(p_body);
	ERR_FAIL_NULL(body);
	body->set_param(p_param, p_value);
}

Variant JoltPhysicsWorld3D::body_get_param(int p_body, PS3DE::BodyParameter p_param) const {
	MutexLock lock(mutex);
	ERR_FAIL_FREED_V(Variant());
	const JoltBody3D *body = _get_body(p_body);
	ERR_FAIL_NULL_V(body, Variant());
	return body->get_param(p_param);
}

void JoltPhysicsWorld3D::body_set_state(int p_body, PS3DE::BodyState p_state, const Variant &p_value) {
	MutexLock lock(mutex);
	ERR_FAIL_FREED();
	JoltBody3D *body = _get_body(p_body);
	ERR_FAIL_NULL(body);
	body->set_state(p_state, p_value);
}

Variant JoltPhysicsWorld3D::body_get_state(int p_body, PS3DE::BodyState p_state) const {
	MutexLock lock(mutex);
	ERR_FAIL_FREED_V(Variant());
	const JoltBody3D *body = _get_body(p_body);
	ERR_FAIL_NULL_V(body, Variant());
	return body->get_state(p_state);
}

void JoltPhysicsWorld3D::body_set_enable_continuous_collision_detection(int p_body, bool p_enable) {
	MutexLock lock(mutex);
	ERR_FAIL_FREED();
	JoltBody3D *body = _get_body(p_body);
	ERR_FAIL_NULL(body);
	body->set_ccd_enabled(p_enable);
}

void JoltPhysicsWorld3D::body_set_in_space(int p_body, bool p_in_space) {
	MutexLock lock(mutex);
	ERR_FAIL_FREED();
	JoltBody3D *body = _get_body(p_body);
	ERR_FAIL_NULL(body);
	body->set_space(p_in_space ? space : nullptr);
}

int JoltPhysicsWorld3D::get_body_count() const {
	MutexLock lock(mutex);
	return (int)bodies.size();
}

TypedArray<Transform3D> JoltPhysicsWorld3D::get_body_transforms() const {
	MutexLock lock(mutex);
	TypedArray<Transform3D> transforms;
	ERR_FAIL_FREED_V(transforms);

	transforms.resize(bodies.size());
	for (uint32_t i = 0; i < bodies.size(); i++) {
		transforms[i] = bodies[i]->get_state(PS3DE::BODY_STATE_TRANSFORM);
	}

	return transforms;
}

int JoltPhysicsWorld3D::step(real_t p_delta, int p_count) {
	ERR_FAIL_COND_V_MSG(p_delta <= 0, 0, "Step delta must be greater than zero.");
	ERR_FAIL_COND_V_MSG(p_count < 0, 0, "Step count must not be negative.");

	MutexLock lock(mutex);
	ERR_FAIL_FREED_V(0);

	_update_job_system();
	_update_temp_allocator();

	int done = 0;

	while (done < p_count && !cancelled.load()) {
		// Bodies put in the space read as asleep until they are flushed, which the step itself does too
		// late for the check below.
		space->flush_pending_objects();

		if (steps_done.load() > 0 && _is_settled()) {
			break;
		}

		space->step((float)p_delta);
		space->call_queries();

		done++;
		steps_done.fetch_add(1);
	}

	return done;
}

int JoltPhysicsWorld3D::get_steps_done() const {
	return steps_done.load();
}

void JoltPhysicsWorld3D::cancel() {
	cancelled.store(true);
}

bool JoltPhysicsWorld3D::is_cancelled() const {
	return cancelled.load();
}

void JoltPhysicsWorld3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_thread_count", "count"), &JoltPhysicsWorld3D::set_thread_count);
	ClassDB::bind_method(D_METHOD("get_thread_count"), &JoltPhysicsWorld3D::get_thread_count);
	ClassDB::bind_method(D_METHOD("set_temp_memory_mib", "mib"), &JoltPhysicsWorld3D::set_temp_memory_mib);
	ClassDB::bind_method(D_METHOD("get_temp_memory_mib"), &JoltPhysicsWorld3D::get_temp_memory_mib);

	ClassDB::bind_method(D_METHOD("set_area_param", "param", "value"), &JoltPhysicsWorld3D::set_area_param);
	ClassDB::bind_method(D_METHOD("get_area_param", "param"), &JoltPhysicsWorld3D::get_area_param);

	ClassDB::bind_method(D_METHOD("shape_create", "type"), &JoltPhysicsWorld3D::shape_create);
	ClassDB::bind_method(D_METHOD("shape_set_data", "shape", "data"), &JoltPhysicsWorld3D::shape_set_data);

	ClassDB::bind_method(D_METHOD("body_create"), &JoltPhysicsWorld3D::body_create);
	ClassDB::bind_method(D_METHOD("body_set_mode", "body", "mode"), &JoltPhysicsWorld3D::body_set_mode);
	ClassDB::bind_method(D_METHOD("body_add_shape", "body", "shape", "transform", "disabled"), &JoltPhysicsWorld3D::body_add_shape, DEFVAL(Transform3D()), DEFVAL(false));
	ClassDB::bind_method(D_METHOD("body_set_param", "body", "param", "value"), &JoltPhysicsWorld3D::body_set_param);
	ClassDB::bind_method(D_METHOD("body_get_param", "body", "param"), &JoltPhysicsWorld3D::body_get_param);
	ClassDB::bind_method(D_METHOD("body_set_state", "body", "state", "value"), &JoltPhysicsWorld3D::body_set_state);
	ClassDB::bind_method(D_METHOD("body_get_state", "body", "state"), &JoltPhysicsWorld3D::body_get_state);
	ClassDB::bind_method(D_METHOD("body_set_enable_continuous_collision_detection", "body", "enable"), &JoltPhysicsWorld3D::body_set_enable_continuous_collision_detection);
	ClassDB::bind_method(D_METHOD("body_set_in_space", "body", "in_space"), &JoltPhysicsWorld3D::body_set_in_space);

	ClassDB::bind_method(D_METHOD("get_body_count"), &JoltPhysicsWorld3D::get_body_count);
	ClassDB::bind_method(D_METHOD("get_body_transforms"), &JoltPhysicsWorld3D::get_body_transforms);

	ClassDB::bind_method(D_METHOD("step", "delta", "count"), &JoltPhysicsWorld3D::step);
	ClassDB::bind_method(D_METHOD("get_steps_done"), &JoltPhysicsWorld3D::get_steps_done);
	ClassDB::bind_method(D_METHOD("cancel"), &JoltPhysicsWorld3D::cancel);
	ClassDB::bind_method(D_METHOD("is_cancelled"), &JoltPhysicsWorld3D::is_cancelled);

	ADD_PROPERTY(PropertyInfo(Variant::INT, "thread_count", PROPERTY_HINT_RANGE, "1,64,1,or_greater"), "set_thread_count", "get_thread_count");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "temp_memory_mib", PROPERTY_HINT_RANGE, "1,32,1,or_greater,suffix:MiB"), "set_temp_memory_mib", "get_temp_memory_mib");
}

JoltPhysicsWorld3D::JoltPhysicsWorld3D() :
		registry_element(this) {
	// What `JoltPhysicsServer3D::space_create` does, so that the default area's body is the first
	// in the space, as it is in a server space, and the bodies after it get the same IDs.
	space = memnew(JoltSpace3D(nullptr, nullptr));
	// Needed before the first step, as putting a body of several shapes in the space uses it.
	_update_temp_allocator();
	space->set_isolated(true);
	space->set_rid(_make_rid());

	JoltArea3D *default_area = memnew(JoltArea3D);
	default_area->set_rid(_make_rid());
	space->set_default_area(default_area);
	default_area->set_space(space);

	MutexLock registry_lock(registry_mutex);
	registry.add(&registry_element);
}

JoltPhysicsWorld3D::~JoltPhysicsWorld3D() {
	MutexLock registry_lock(registry_mutex);

	if (registry_element.in_list()) {
		registry.remove(&registry_element);
	}

	MutexLock lock(mutex);
	_free_jolt_state();
}
