/**************************************************************************/
/*  jolt_physics_world_3d.h                                               */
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

#include "core/object/ref_counted.h"
#include "core/os/mutex.h"
#include "core/templates/local_vector.h"
#include "core/templates/self_list.h"
#include "core/variant/typed_array.h"
#include "servers/physics_3d/physics_server_3d.h"

#include <Jolt/Jolt.h>

#include <Jolt/Core/JobSystem.h>

#include <atomic>

class JoltBody3D;
class JoltShape3D;
class JoltSpace3D;
class JoltTempAllocator;

// A Jolt space of its own, with its own bodies, shapes, job system and temporary allocator, which
// the physics server knows nothing of. It is stepped by the same code as a server space, so the
// same bodies give the same result, but it may be built, stepped and read from any thread, such
// as a `WorkerThreadPool` task, and never waits for the main thread or the server.
class JoltPhysicsWorld3D : public RefCounted {
	GDCLASS(JoltPhysicsWorld3D, RefCounted);

	// Every world not yet freed, so that the module can free their Jolt state before Jolt is
	// deinitialized, should a script still hold one then.
	inline static BinaryMutex registry_mutex;
	inline static SelfList<JoltPhysicsWorld3D>::List registry;

	SelfList<JoltPhysicsWorld3D> registry_element;

	// Held by every method but `cancel` and `get_steps_done`, through a whole `step` too.
	mutable BinaryMutex mutex;

	JoltSpace3D *space = nullptr;
	LocalVector<JoltBody3D *> bodies;
	LocalVector<JoltShape3D *> shapes;

	JPH::JobSystem *job_system = nullptr;
	JoltTempAllocator *temp_allocator = nullptr;

	uint64_t next_rid = 1;
	int thread_count = 1;
	int job_system_thread_count = 0;
	int temp_memory_mib = 16;
	int temp_allocator_mib = 0;

	std::atomic<int> steps_done = 0;
	std::atomic<bool> cancelled = false;

	RID _make_rid();
	JoltBody3D *_get_body(int p_body) const;
	JoltShape3D *_get_shape(int p_shape) const;
	void _update_job_system();
	void _update_temp_allocator();
	bool _is_settled() const;
	void _free_jolt_state();

protected:
	static void _bind_methods();

public:
	static void free_all_worlds();

	void set_thread_count(int p_count);
	int get_thread_count() const;

	void set_temp_memory_mib(int p_mib);
	int get_temp_memory_mib() const;

	void set_area_param(PS3DE::AreaParameter p_param, const Variant &p_value);
	Variant get_area_param(PS3DE::AreaParameter p_param) const;

	int shape_create(PS3DE::ShapeType p_type);
	void shape_set_data(int p_shape, const Variant &p_data);

	int body_create();
	void body_set_mode(int p_body, PS3DE::BodyMode p_mode);
	void body_add_shape(int p_body, int p_shape, const Transform3D &p_transform = Transform3D(), bool p_disabled = false);
	void body_set_param(int p_body, PS3DE::BodyParameter p_param, const Variant &p_value);
	Variant body_get_param(int p_body, PS3DE::BodyParameter p_param) const;
	void body_set_state(int p_body, PS3DE::BodyState p_state, const Variant &p_value);
	Variant body_get_state(int p_body, PS3DE::BodyState p_state) const;
	void body_set_enable_continuous_collision_detection(int p_body, bool p_enable);
	void body_set_in_space(int p_body, bool p_in_space);

	int get_body_count() const;
	TypedArray<Transform3D> get_body_transforms() const;

	int step(real_t p_delta, int p_count);
	int get_steps_done() const;

	void cancel();
	bool is_cancelled() const;

	JoltPhysicsWorld3D();
	~JoltPhysicsWorld3D();
};
