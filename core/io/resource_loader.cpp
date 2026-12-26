/**************************************************************************/
/*  resource_loader.cpp                                                   */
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

#include "resource_loader.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/core_bind.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_importer.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/object/script_language.h"
#include "core/os/condition_variable.h"
#include "core/os/os.h"
#include "core/os/safe_binary_mutex.h"
#include "core/string/print_string.h"
#include "core/string/translation_server.h"
#include "core/templates/rb_set.h"
#include "core/variant/variant_parser.h"
#include "servers/rendering/rendering_server.h"

#ifdef DEBUG_LOAD_THREADED
#define print_lt(m_text) print_line(m_text)
#else
#define print_lt(m_text)
#endif

Ref<ResourceFormatLoader> ResourceLoader::loader[ResourceLoader::MAX_LOADERS];

int ResourceLoader::loader_count = 0;

bool ResourceFormatLoader::recognize_path(const String &p_path, const String &p_for_type) const {
	bool ret = false;
	if (GDVIRTUAL_CALL(_recognize_path, p_path, p_for_type, ret)) {
		return ret;
	}

	List<String> extensions;
	if (p_for_type.is_empty()) {
		get_recognized_extensions(&extensions);
	} else {
		get_recognized_extensions_for_type(p_for_type, &extensions);
	}

	for (const String &E : extensions) {
		const String ext = !E.begins_with(".") ? "." + E : E;
		if (p_path.right(ext.length()).nocasecmp_to(ext) == 0) {
			return true;
		}
	}

	return false;
}

bool ResourceFormatLoader::handles_type(const String &p_type) const {
	bool success = false;
	GDVIRTUAL_CALL(_handles_type, p_type, success);
	return success;
}

void ResourceFormatLoader::get_classes_used(const String &p_path, HashSet<StringName> *r_classes) {
	Vector<String> ret;
	if (GDVIRTUAL_CALL(_get_classes_used, p_path, ret)) {
		for (int i = 0; i < ret.size(); i++) {
			r_classes->insert(ret[i]);
		}
		return;
	}

	String res = get_resource_type(p_path);
	if (!res.is_empty()) {
		r_classes->insert(res);
	}
}

String ResourceFormatLoader::get_resource_type(const String &p_path) const {
	String ret;
	GDVIRTUAL_CALL(_get_resource_type, p_path, ret);
	return ret;
}

String ResourceFormatLoader::get_resource_script_class(const String &p_path) const {
	String ret;
	GDVIRTUAL_CALL(_get_resource_script_class, p_path, ret);
	return ret;
}

ResourceUID::ID ResourceFormatLoader::get_resource_uid(const String &p_path) const {
	int64_t uid = ResourceUID::INVALID_ID;
	if (has_custom_uid_support()) {
		GDVIRTUAL_CALL(_get_resource_uid, p_path, uid);
	} else {
		Ref<FileAccess> file = FileAccess::open(p_path + ".uid", FileAccess::READ);
		if (file.is_valid()) {
			uid = ResourceUID::get_singleton()->text_to_id(file->get_line());
		}
	}
	return uid;
}

bool ResourceFormatLoader::has_custom_uid_support() const {
	return GDVIRTUAL_IS_OVERRIDDEN(_get_resource_uid);
}

void ResourceFormatLoader::get_recognized_extensions_for_type(const String &p_type, List<String> *p_extensions) const {
	if (p_type.is_empty() || handles_type(p_type)) {
		get_recognized_extensions(p_extensions);
	}
}

void ResourceLoader::get_recognized_extensions_for_type(const String &p_type, List<String> *p_extensions) {
	for (int i = 0; i < loader_count; i++) {
		loader[i]->get_recognized_extensions_for_type(p_type, p_extensions);
	}
}

bool ResourceFormatLoader::exists(const String &p_path) const {
	bool success = false;
	if (GDVIRTUAL_CALL(_exists, p_path, success)) {
		return success;
	}
	return FileAccess::exists(p_path); // By default just check file.
}

void ResourceFormatLoader::get_recognized_extensions(List<String> *p_extensions) const {
	PackedStringArray exts;
	if (GDVIRTUAL_CALL(_get_recognized_extensions, exts)) {
		const String *r = exts.ptr();
		for (int i = 0; i < exts.size(); ++i) {
			p_extensions->push_back(r[i]);
		}
	}
}

Ref<Resource> ResourceFormatLoader::load(const String &p_path, const String &p_original_path, Error *r_error, bool p_use_sub_threads, float *r_progress, CacheMode p_cache_mode) {
	Variant res;
	if (GDVIRTUAL_CALL(_load, p_path, p_original_path, p_use_sub_threads, p_cache_mode, res)) {
		if (res.get_type() == Variant::INT) { // Error code, abort.
			if (r_error) {
				*r_error = (Error)res.operator int64_t();
			}
			return Ref<Resource>();
		} else { // Success, pass on result.
			if (r_error) {
				*r_error = OK;
			}
			return res;
		}
	}

	return Ref<Resource>();
}

void ResourceFormatLoader::get_dependencies(const String &p_path, List<String> *p_dependencies, bool p_add_types) {
	PackedStringArray deps;
	if (GDVIRTUAL_CALL(_get_dependencies, p_path, p_add_types, deps)) {
		const String *r = deps.ptr();
		for (int i = 0; i < deps.size(); ++i) {
			p_dependencies->push_back(r[i]);
		}
	}
}

Error ResourceFormatLoader::rename_dependencies(const String &p_path, const HashMap<String, String> &p_map) {
	Dictionary deps_dict;
	for (KeyValue<String, String> E : p_map) {
		deps_dict[E.key] = E.value;
	}

	Error err = OK;
	GDVIRTUAL_CALL(_rename_dependencies, p_path, deps_dict, err);
	return err;
}

void ResourceFormatLoader::_bind_methods() {
	BIND_ENUM_CONSTANT(CACHE_MODE_IGNORE);
	BIND_ENUM_CONSTANT(CACHE_MODE_REUSE);
	BIND_ENUM_CONSTANT(CACHE_MODE_REPLACE);
	BIND_ENUM_CONSTANT(CACHE_MODE_IGNORE_DEEP);
	BIND_ENUM_CONSTANT(CACHE_MODE_REPLACE_DEEP);

	GDVIRTUAL_BIND(_get_recognized_extensions);
	GDVIRTUAL_BIND(_recognize_path, "path", "type");
	GDVIRTUAL_BIND(_handles_type, "type");
	GDVIRTUAL_BIND(_get_resource_type, "path");
	GDVIRTUAL_BIND(_get_resource_script_class, "path");
	GDVIRTUAL_BIND(_get_resource_uid, "path");
	GDVIRTUAL_BIND(_get_dependencies, "path", "add_types");
	GDVIRTUAL_BIND(_rename_dependencies, "path", "renames");
	GDVIRTUAL_BIND(_exists, "path");
	GDVIRTUAL_BIND(_get_classes_used, "path");
	GDVIRTUAL_BIND(_load, "path", "original_path", "use_sub_threads", "cache_mode");
}

// This should be robust enough to be called redundantly without issues.
void ResourceLoader::LoadToken::clear() {
	WorkerThreadPool::TaskID task_to_await = 0;

	{
		MutexLock thread_load_lock(thread_load_mutex);
		// User-facing tokens shouldn't be deleted until completely claimed.
		DEV_ASSERT(user_rc == 0 && user_path.is_empty());

		if (!local_path.is_empty()) {
			if (task_if_unregistered) {
				memdelete(task_if_unregistered);
				task_if_unregistered = nullptr;
			} else {
				DEV_ASSERT(thread_load_tasks.has(local_path));
				ThreadLoadTask &load_task = thread_load_tasks[local_path];
				if (load_task.task_id && !load_task.awaited) {
					task_to_await = load_task.task_id;
				}
				// Removing a task which is still in progress would be catastrophic.
				// Tokens must be alive until the task thread function is done.
				DEV_ASSERT(load_task.status == THREAD_LOAD_FAILED || load_task.status == THREAD_LOAD_LOADED);
				thread_load_tasks.erase(local_path);
			}
			local_path.clear(); // Mark as already cleared.
			if (task_to_await) {
				for (KeyValue<String, ResourceLoader::ThreadLoadTask> &E : thread_load_tasks) {
					if (E.value.task_id == task_to_await) {
						task_to_await = 0;
						break; // Same task is reused by nested loads, do not wait for completion here.
					}
				}
			}
		}
	}

	// If task is unused, await it here, locally, now the token data is consistent.
	if (task_to_await) {
		int load_nesting_backup = load_nesting;
		load_nesting = 0;
		// A task run on top by the pool while waiting is not part of the current load.
		ThreadLoadTask *curr_load_task_backup = curr_load_task;
		curr_load_task = nullptr;
		WorkerThreadPool::get_singleton()->wait_for_task_completion(task_to_await);
		DEV_ASSERT(load_nesting == 0);
		load_nesting = load_nesting_backup;
		curr_load_task = curr_load_task_backup;
	}
}

ResourceLoader::LoadToken::~LoadToken() {
	clear();
}

Ref<Resource> ResourceLoader::_load(const String &p_path, const String &p_original_path, const String &p_type_hint, CacheMode p_cache_mode, Error *r_error, bool p_use_sub_threads, float *r_progress) {
	const String &original_path = p_original_path.is_empty() ? p_path : p_original_path;
	load_nesting++;

	print_verbose(vformat("Loading resource: %s remapped: %s", p_path, _path_remap(p_path)));

	// Try all loaders and pick the first match for the type hint
	bool found = false;
	Ref<Resource> res;
	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(p_path, p_type_hint)) {
			continue;
		}
		found = true;
		res = loader[i]->load(p_path, original_path, r_error, p_use_sub_threads, r_progress, p_cache_mode);
		if (res.is_valid()) {
			break;
		}
	}

	load_nesting--;

	if (res.is_valid()) {
		return res;
	} else {
		print_verbose(vformat("Failed loading resource: %s", p_path));
	}

#ifdef TOOLS_ENABLED
	if (Engine::get_singleton()->is_editor_hint()) {
		if (ResourceFormatImporter::get_singleton()->get_importer_by_file(p_path).is_valid()) {
			// The format is known to the editor, but the file hasn't been imported
			// (otherwise, ResourceFormatImporter would have been found as a suitable loader).
			found = true;
			if (r_error) {
				*r_error = ERR_FILE_NOT_FOUND;
			}
		}
	}
#endif

	ERR_FAIL_COND_V_MSG(found, Ref<Resource>(), vformat("Failed loading resource: %s.", p_path));

#ifdef TOOLS_ENABLED
	Ref<FileAccess> file_check = FileAccess::create(FileAccess::ACCESS_RESOURCES);
	if (!file_check->file_exists(p_path)) {
		if (r_error) {
			*r_error = ERR_FILE_NOT_FOUND;
		}
		ERR_FAIL_V_MSG(Ref<Resource>(), vformat("Resource file not found: %s (expected type: %s)", p_path, !p_type_hint.is_empty() ? p_type_hint : "unknown"));
	}
#endif

	if (r_error) {
		*r_error = ERR_FILE_UNRECOGNIZED;
	}
	ERR_FAIL_V_MSG(Ref<Resource>(), vformat("No loader found for resource: %s (expected type: %s)", p_path, !p_type_hint.is_empty() ? p_type_hint : "unknown"));
}

// Whether the target already waits for the waiter, directly or through other loads.
// These are the loads themselves, unlike thread_waiting_on: threads can also block each other
// without a cycle in the resources, and that can be solved by running a load again.
bool ResourceLoader::_is_cyclic_wait(const ThreadLoadTask *p_waiter, const ThreadLoadTask *p_target) {
	if (!p_waiter) {
		return false;
	}
	LocalVector<const ThreadLoadTask *> reached;
	reached.push_back(p_target);
	for (uint32_t i = 0; i < reached.size(); i++) {
		if (reached[i] == p_waiter) {
			return true;
		}
		for (const LoadWait &load_wait : load_waits) {
			if (load_wait.waiter == reached[i] && !reached.has(load_wait.target)) {
				reached.push_back(load_wait.target);
			}
		}
	}
	return false;
}

void ResourceLoader::_add_load_wait(const ThreadLoadTask *p_waiter, const ThreadLoadTask *p_target) {
	if (p_waiter) {
		load_waits.push_back({ p_waiter, p_target });
	}
}

void ResourceLoader::_remove_load_wait(const ThreadLoadTask *p_waiter, const ThreadLoadTask *p_target) {
	if (!p_waiter) {
		return;
	}
	for (uint32_t i = 0; i < load_waits.size(); i++) {
		if (load_waits[i].waiter == p_waiter && load_waits[i].target == p_target) {
			load_waits.remove_at_unordered(i);
			return;
		}
	}
}

// A finished load waits for nothing, and nothing has to wait for it.
void ResourceLoader::_remove_all_load_waits(const ThreadLoadTask *p_load_task) {
	for (uint32_t i = 0; i < load_waits.size();) {
		if (load_waits[i].waiter == p_load_task || load_waits[i].target == p_load_task) {
			load_waits.remove_at_unordered(i);
		} else {
			i++;
		}
	}
}

// The current load was given the dependency, which may be unfinished itself or have been given something that is.
void ResourceLoader::_add_incomplete_load(const String &p_dependency) {
	if (curr_load_task && (unfinished_loads.has(p_dependency) || incomplete_loads.has(p_dependency))) {
		incomplete_loads[curr_load_task->local_path].insert(p_dependency);
	}
}

bool ResourceLoader::_is_incomplete_load(const String &p_local_path) {
	if (unfinished_loads.is_empty()) {
		return false;
	}
	LocalVector<String> reached;
	reached.push_back(p_local_path);
	for (uint32_t i = 0; i < reached.size(); i++) {
		if (unfinished_loads.has(reached[i])) {
			return true;
		}
		HashMap<String, HashSet<String>>::ConstIterator E = incomplete_loads.find(reached[i]);
		if (E) {
			for (const String &dependency : E->value) {
				if (!reached.has(dependency)) {
					reached.push_back(dependency);
				}
			}
		}
	}
	return false;
}

// A load, or a task the pool runs on top of one, may be what the unfinished one needs to go on.
bool ResourceLoader::_can_wait_until_complete() {
	return !curr_load_task && load_nesting == 0 && WorkerThreadPool::get_singleton()->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID;
}

// For users, who must not get a resource that lacks something, such as a scene whose script is still being compiled.
void ResourceLoader::_wait_until_complete(const String &p_local_path) {
	if (!_can_wait_until_complete()) {
		return;
	}
	{
		MutexLock thread_load_lock(thread_load_mutex);
		if (!_is_incomplete_load(p_local_path)) {
			return;
		}
	}

	WorkerThreadPool::unlock_allowed_mutexes();
	while (true) {
		if (Thread::is_main_thread()) {
			_ensure_load_progress();
		}
		OS::get_singleton()->delay_usec(1000);

		MutexLock thread_load_lock(thread_load_mutex);
		if (cleaning_tasks || !_is_incomplete_load(p_local_path)) {
			break;
		}
	}
	WorkerThreadPool::relock_allowed_mutexes();
}

// What the worker pool runs for a load. Another thread may have done the load by then, and the
// load tasks may even have been cleared, so the pointer is only good if it is still registered.
void ResourceLoader::_run_queued_load_task(void *p_userdata) {
	ThreadLoadTask *load_task = (ThreadLoadTask *)p_userdata;
	LoadToken *load_token = nullptr;
	{
		MutexLock thread_load_lock(thread_load_mutex);
		if (!queued_load_tasks.erase(load_task)) {
			return;
		}
		load_tasks_in_use++;
		// Whoever drops the last reference may wait for this pool task with the mutex held,
		// so keep one until the mutex is not needed here anymore.
		load_token = load_task->load_token;
		load_token->reference();
	}

	// A pool thread that waits can run another task on top, so the previous value has to be restored.
	WorkerThreadPool::TaskID own_pool_task_backup = own_pool_task;
	own_pool_task = WorkerThreadPool::get_singleton()->get_caller_task_id();
	_run_load_task(load_task);
	own_pool_task = own_pool_task_backup;

	// Declared before the lock, so that the resources are freed after it is released.
	Ref<Resource> resource;
	LocalVector<Ref<Resource>> resource_dependencies;

	MutexLock thread_load_lock(thread_load_mutex);
	load_tasks_in_use--;
	if (load_token->unreference()) {
		SWAP(resource, load_task->resource);
		SWAP(resource_dependencies, load_task->resource_dependencies);
		load_task->awaited = true; // This is the pool task that would be awaited.
		memdelete(load_token); // Frees the load task as well.
	}
}

// This implementation must allow re-entrancy for a task that started awaiting in a deeper stack frame.
// The load task token must be manually re-referenced before this is called, which includes threaded runs.
void ResourceLoader::_run_load_task(void *p_userdata) {
	ThreadLoadTask &load_task = *(ThreadLoadTask *)p_userdata;
	int thread_index = WorkerThreadPool::get_singleton()->get_thread_index();
	ThreadLoadTask *thread_waiting_on_backup = nullptr;

	bool wait = false;
	{
		MutexLock thread_load_lock(thread_load_mutex);
		if (cleaning_tasks) {
			load_task.status = THREAD_LOAD_FAILED;
			return;
		}

		// A finished load must not run again, even on the thread that did it. One still in progress
		// on this thread has to, as waiting for it here would never end.
		if (load_task.started_load && (load_task.runner_id != Thread::get_caller_id() || load_task.status != THREAD_LOAD_IN_PROGRESS)) {
			// If we were already waiting for task completion in a previous
			// step make sure we don't clobber the old wait.
			// Threads outside the pool share an index, so what is there may be the wait of another one. They never nest waits.
			if (thread_index != -1 && thread_waiting_on.has(thread_index)) {
				thread_waiting_on_backup = thread_waiting_on[thread_index];
			}

			// One of them waiting for another says nothing about what blocks the load, and would hide a wait that does.
			if (thread_index != -1 || load_task.thread_index != -1) {
				thread_waiting_on[thread_index] = &load_task;
			}
			wait = true;
		} else {
			load_task.started_load = true;
			load_task.thread_index = thread_index;
			load_task.runner_id = Thread::get_caller_id();
		}
	}

	ThreadLoadTask *curr_load_task_backup = curr_load_task;
	curr_load_task = &load_task;

	if (wait) {
		// There are a couple of reasons why we got here:
		// 1) We re-started the task in _load_complete_inner but we also
		//    got started via the original task in the WorkerThreadPool
		// 2) There's a race between multiple threads in _load_complete_inner
		//    and more than one thread thought they had to restart

		// Threads outside the pool never yield, which is what lets go of the script lock for the others.
		if (thread_index == -1) {
			WorkerThreadPool::unlock_allowed_mutexes();
		}

		ThreadLoadStatus status;
		LocalVector<int> chain;

		// How many consecutive poll iterations (see the wait below) to allow before
		// assuming forward progress is not actually happening and escalating to a yield.
		constexpr uint32_t POLLS_BEFORE_YIELD = 1000; // ~1 second.
		uint32_t polls_without_yield = 0;

		// Upper bound on how long to stay parked in a single yield before re-checking
		// the status ourselves. See the yield call below for why this must be bounded.
		constexpr uint64_t YIELD_RECHECK_INTERVAL_USEC = 50000; // 50 ms.

		do {
			chain.clear();

			thread_load_mutex.lock();

			int waiting_on_thread = load_task.thread_index;
			int current_thread = waiting_on_thread;
			bool progress_blocked = thread_waiting_on.has(waiting_on_thread);

			ThreadLoadTask *waiting_on_task = nullptr;
			bool cycle_detected = false;

			// Try to figure out if we're in a dependency cycle, and what asset
			// we are ultimately waiting for.
			if (progress_blocked && thread_index != -1) {
				while (true) {
					ThreadLoadTask **waiting_on_ptr = thread_waiting_on.getptr(current_thread);
					if (!waiting_on_ptr) {
						break;
					}
					waiting_on_task = *waiting_on_ptr;

					// Record the cycle so we can determine whether we should be the one
					// to break it or not.
					int next_thread = waiting_on_task->thread_index;
					chain.push_back(current_thread);

					// We made it back to us, we're in a cycle.
					if (next_thread == thread_index || chain.has(next_thread)) {
						cycle_detected = true;
						break;
					}

					if (chain.size() > thread_waiting_on.size()) {
						ERR_PRINT(vformat("chain.size() > thread_waiting_on.size() for '%s' on thread %d",
								load_task.local_path, thread_index));
						cycle_detected = true;
						break;
					}

					current_thread = next_thread;
				}
			}

			status = load_task.status;

			if (status == THREAD_LOAD_IN_PROGRESS) {
				if (cycle_detected) {
					// Only do something if we're the lowest thread ID waiting,
					// if we didn't we'd run the risk of concurrently running
					// the resource load again.
					// Threads outside the pool (-1) never take over, so it can't be left to them.
					int lowest_waiting = thread_index;
					for (const int &link : chain) {
						if (link != -1 && link < lowest_waiting) {
							lowest_waiting = link;
						}
					}

					if (lowest_waiting == thread_index) {
						print_verbose(
								vformat("CYCLE: Stealing on thread %d for resource '%s' originally on thread %d",
										thread_index, load_task.local_path, waiting_on_task->thread_index));
						// Take over the task. The original thread was definitely
						// not going to make progress.
						load_task.thread_index = thread_index;
						load_task.runner_id = Thread::get_caller_id();
						thread_waiting_on.erase(thread_index);
						wait = false;
					}
				}
			} else {
				wait = false;
			}

			// Only yield if we ultimately found a task that we are waiting on.
			bool should_yield = progress_blocked && wait && waiting_on_task && thread_index != -1;

			// The cycle detection above can only see threads blocked inside the resource
			// loader, since that's all `thread_waiting_on` tracks. A thread we depend on
			// may instead be blocked on a lock *we* are holding, which is invisible here,
			// so `progress_blocked` stays false and we take the polling wait below --
			// forever, because we never release that lock.
			// The common case is the GDScript cache mutex: `GDScriptCache::get_full_script()`
			// holds it across `GDScript::reload()`, and analyzing a `preload()` re-enters
			// the resource loader from under it.
			// Escalate to a yield once polling has clearly stopped paying off. Yielding
			// runs the worker pool's unlock allowance zones, releasing such mutexes and
			// letting the thread we are waiting on finish, which in turn wakes us back up.
			if (!should_yield && wait && thread_index != -1 && polls_without_yield >= POLLS_BEFORE_YIELD) {
				should_yield = true;
			}

			if (should_yield) {
				// Deliberately not resetting `polls_without_yield` here: once polling has
				// been shown not to pay off, stay escalated. Dropping back to the polling
				// wait would re-acquire the locks we are holding for another second at a
				// time, which is the situation the escalation exists to get out of.
				// We need to make sure we yield on our actual current task. If we are
				// waiting we are certainly not the the task being ran.
				yielders.push_back(WorkerThreadPool::get_singleton()->get_caller_task_id());
			}

			thread_load_mutex.unlock();

			if (should_yield) {
				// We are blocked on some upstream task in our dependency chain. We
				// don't know how long it will take or what is needed to unblock it.
				// If we yield we give the WTP a free thread to solve the problem.
				curr_load_task = nullptr; // A task run on top meanwhile is not part of this load.
				int load_nesting_backup = load_nesting;
				load_nesting = 0;
				// Bounded on purpose. The only caller of `notify_yield_over()` for us is
				// the tail of this same function on another thread, so if every thread
				// holding a load task ends up parked here, there is nobody left to run a
				// task to completion and nobody left to wake us -- a state that sustains
				// itself. Re-checking the status on a timer costs a little latency and
				// makes liveness independent of any other thread still being runnable.
				WorkerThreadPool::get_singleton()->yield(YIELD_RECHECK_INTERVAL_USEC);
				DEV_ASSERT(load_nesting == 0);
				load_nesting = load_nesting_backup;
				curr_load_task = &load_task;

				thread_load_mutex.lock();
				yielders.erase(WorkerThreadPool::get_singleton()->get_caller_task_id());
				status = load_task.status;
				thread_load_mutex.unlock();
			} else if (wait) {
				// The load may need the script lock this thread holds, so never sleep with it.
				// Threads outside the pool have let go of it for the whole wait already.
				if (thread_index != -1) {
					WorkerThreadPool::unlock_allowed_mutexes();
				}
				// Forward progress is being made, just wait for task completion.
				// If we are not currently blocked more dependencies might block later,
				// so we cannot yield or wait on a task.
				// This is not the most optimal thing to do, but it is safe. Either the
				// dependency will complete soon, or will block soon when we can safely
				// yield.
				polls_without_yield++;
				OS::get_singleton()->delay_usec(1000);
				if (thread_index != -1) {
					WorkerThreadPool::relock_allowed_mutexes();
				}
			}
		} while (wait && status == THREAD_LOAD_IN_PROGRESS && !cleaning_tasks);

		if (cleaning_tasks || status != THREAD_LOAD_IN_PROGRESS) {
			curr_load_task = curr_load_task_backup;

			// The task may be freed once this returns, so others must not find it here anymore.
			MutexLock thread_load_lock(thread_load_mutex);
			if (thread_waiting_on_backup) {
				thread_waiting_on[thread_index] = thread_waiting_on_backup;
			} else {
				ThreadLoadTask **waiting_on_ptr = thread_waiting_on.getptr(thread_index);
				if (waiting_on_ptr && *waiting_on_ptr == &load_task) {
					thread_waiting_on.erase(thread_index);
				}
			}
		}

		if (thread_index == -1) {
			WorkerThreadPool::relock_allowed_mutexes();
		}

		if (cleaning_tasks) {
			load_task.status = THREAD_LOAD_FAILED;
			// Do not attempt to unreference the load token. Many things are
			// tearing down concurrently and our task might be dead already. If it is
			// the load token is already released.
			return;
		}

		if (status != THREAD_LOAD_IN_PROGRESS) {
			load_task.load_token->unreference();
			return;
		}

		// do it ourselves anyway
	}

	// Thread-safe either if it's the current thread or a brand new one.
	CallQueue *own_mq_override = nullptr;
	if (load_nesting == 0) {
		if (!Thread::is_main_thread()) {
			// Let the caller thread use its own, for added flexibility. Provide one otherwise.
			if (MessageQueue::get_singleton() == MessageQueue::get_main_singleton()) {
				own_mq_override = memnew(CallQueue);
				MessageQueue::set_thread_singleton_override(own_mq_override);
			}
			set_current_thread_safe_for_nodes(true);
		}
	}
	// --

	{
		MutexLock thread_load_lock(thread_load_mutex);
		load_task.runs++;
	}

	bool xl_remapped = false;
	const String &remapped_path = _path_remap(load_task.local_path, &xl_remapped);

	Error load_err = OK;
	Ref<Resource> res = _load(remapped_path, remapped_path != load_task.local_path ? load_task.local_path : String(), load_task.type_hint, load_task.cache_mode, &load_err, load_task.use_sub_threads, &load_task.progress);
	if (MessageQueue::get_singleton() != MessageQueue::get_main_singleton()) {
		MessageQueue::get_singleton()->flush();
	}

	bool ignoring = load_task.cache_mode == CACHE_MODE_IGNORE || load_task.cache_mode == CACHE_MODE_IGNORE_DEEP;
	bool replacing = load_task.cache_mode == CACHE_MODE_REPLACE || load_task.cache_mode == CACHE_MODE_REPLACE_DEEP;
	if (res.is_valid()) {
		// Another thread may be finishing the same load, so the task is left alone until the resource is set up.
		// Holding this thread's own reference meanwhile keeps the resource in the cache once it's registered.
		// Moreover, the mutex being unlocked is a requirement if some of the calls below
		// that set the resource up invoke code that in turn requests resource loading.
		if (!ignoring) {
			ResourceCache::lock.lock(); // Check and operations must happen atomically.
			bool pending_unlock = true;
			Ref<Resource> old_res = ResourceCache::get_ref(load_task.local_path);
			if (old_res.is_valid()) {
				if (old_res != res) {
					// Resource can already exists at this point for two reasons:
					// a) The load uses replace mode.
					// b) There were more than one load in flight for the same path because of deadlock prevention.
					// Either case, we want to keep the resource that was already there.
					ResourceCache::lock.unlock();
					pending_unlock = false;
					if (replacing) {
						old_res->copy_from(res);
					}
					res = old_res;
				}
			} else {
				res->set_path(load_task.local_path);
			}
			if (pending_unlock) {
				ResourceCache::lock.unlock();
			}
		} else {
			res->set_path_cache(load_task.local_path);
		}

		if (xl_remapped) {
			res->set_as_translation_remapped(true);
		}

#ifdef TOOLS_ENABLED
		res->set_edited(false);
		if (timestamp_on_load) {
			uint64_t mt = FileAccess::get_modified_time(remapped_path);
			//printf("mt %s: %lli\n",remapped_path.utf8().get_data(),mt);
			res->set_last_modified_time(mt);
		}
#endif

		if (_loaded_callback) {
			_loaded_callback(res, load_task.local_path);
		}
	} else if (!ignoring) {
		// Binary resources are in the cache while they load. If this was the last reference to one
		// that failed, it must leave the cache, or it would be found below half-filled.
		Ref<Resource> failed_ref_override;
		{
			MutexLock thread_load_lock(thread_load_mutex);
			SWAP(failed_ref_override, load_task.ref_override);
		}
		failed_ref_override.unref();

		res = ResourceCache::get_ref(load_task.local_path);
		if (res.is_valid()) {
			// If the load runs twice, the other run may still be filling the one in the cache.
			MutexLock thread_load_lock(thread_load_mutex);
			if (load_task.filled_resources.has(res->get_instance_id())) {
				failed_ref_override = res; // Freed after the mutex is released.
				res.unref();
			}
		}
		failed_ref_override.unref();
		if (res.is_valid() && _loaded_callback) {
			_loaded_callback(res, load_task.local_path);
		}
	}

	Ref<Resource> ref_override; // Freed after the mutex is released.

	thread_load_mutex.lock();

	// The script is compiled now, or never will be, so complete the resources that were given it before.
	while (load_task.runs == 1 && !load_task.postponed_properties.is_empty()) {
		LocalVector<Pair<Ref<Resource>, PostponedProperties>> postponed_properties;
		SWAP(postponed_properties, load_task.postponed_properties);
		const bool skip = cleaning_tasks;
		thread_load_mutex.unlock();
		for (const Pair<Ref<Resource>, PostponedProperties> &E : postponed_properties) {
			if (!skip) {
				if (_store_postponed_properties(E.first, E.second, &load_task)) {
					continue; // A script this one extends is still being compiled.
				}
				for (const Pair<StringName, Variant> &property : E.second) {
					_set_postponed_property(*E.first, property.first, property.second);
				}
			}
			E.first->set_script_pending(false);
		}
		postponed_properties.clear(); // May free resources, so not with the mutex held.
		thread_load_mutex.lock();
	}
	load_task.runs--;

	SWAP(ref_override, load_task.ref_override);
	_remove_all_load_waits(&load_task);

	// If another thread finished the same load first, its result stands, as it may be in use already.
	if (load_task.status == THREAD_LOAD_IN_PROGRESS || load_task.resource.is_null()) {
		load_task.resource = res;
		load_task.error = load_err;
	}
	load_task.progress = 1.0; // It was fully loaded at this point, so force progress to 1.0.

	if (!load_task.load_token->task_if_unregistered) {
		if (load_task.runs == 0) {
			unfinished_loads.erase(load_task.local_path);
			if (unfinished_loads.is_empty()) {
				incomplete_loads.clear();
			}
		} else {
			// An earlier run can't go on before this one returns, but still has to compile the script, or to fill
			// the binary resource, which was in the cache already and is the one used.
			unfinished_loads.insert(load_task.local_path);
		}
	}

	if (cleaning_tasks) {
		// If we are cleaning don't wake up yielders here.
		// And don't unreference the load token, it will get destroyed
		// with the task later.
		load_task.status = THREAD_LOAD_FAILED;
		thread_load_mutex.unlock();
		return;
	}

	if (load_task.error != OK) {
		load_task.status = THREAD_LOAD_FAILED;
	} else {
		load_task.status = THREAD_LOAD_LOADED;
	}

	if (load_task.cond_var && load_task.need_wait) {
		load_task.cond_var->notify_all();
	}
	load_task.need_wait = false;

	if (thread_waiting_on_backup) {
		thread_waiting_on[thread_index] = thread_waiting_on_backup;
	}

	for (int tid : yielders) {
		// Thundering herd, but not really an issue in practice. The
		// number of threads in the WorkerThreadPool is bound and
		// low.
		WorkerThreadPool::get_singleton()->notify_yield_over(tid);
	}

	thread_load_mutex.unlock();

	// It's safe now to let the task go in case no one else was grabbing the token.
	load_task.load_token->unreference();

	if (load_nesting == 0) {
		if (own_mq_override) {
			MessageQueue::set_thread_singleton_override(nullptr);
			memdelete(own_mq_override);
		}
	}

	curr_load_task = curr_load_task_backup;

	print_verbose(vformat("Completed load for: '%s' remapped '%s' at thread %d", load_task.local_path, remapped_path, thread_index));
}

String ResourceLoader::_validate_local_path(const String &p_path) {
	ResourceUID::ID uid = ResourceUID::get_singleton()->text_to_id(p_path);
	if (uid != ResourceUID::INVALID_ID) {
		return ResourceUID::get_singleton()->get_id_path(uid);
	} else if (p_path.is_relative_path()) {
		return ("res://" + p_path).simplify_path();
	} else {
		return ProjectSettings::get_singleton()->localize_path(p_path);
	}
}

Error ResourceLoader::load_threaded_request(const String &p_path, const String &p_type_hint, bool p_use_sub_threads, CacheMode p_cache_mode) {
	Ref<ResourceLoader::LoadToken> token = _load_start(p_path, p_type_hint, p_use_sub_threads ? LOAD_THREAD_DISTRIBUTE : LOAD_THREAD_SPAWN_SINGLE, p_cache_mode, true);
	return token.is_valid() ? OK : FAILED;
}

ResourceLoader::LoadToken *ResourceLoader::_load_threaded_request_reuse_user_token(const String &p_path) {
	HashMap<String, LoadToken *>::Iterator E = user_load_tokens.find(p_path);
	if (E) {
		print_verbose("load_threaded_request(): Another threaded load for resource path '" + p_path + "' has been initiated. Not an error.");
		LoadToken *token = E->value;
		token->user_rc++;
		return token;
	} else {
		return nullptr;
	}
}

void ResourceLoader::_load_threaded_request_setup_user_token(LoadToken *p_token, const String &p_path) {
	p_token->user_path = p_path;
	p_token->reference(); // Extra RC until all user requests have been gotten.
	p_token->user_rc = 1;
	user_load_tokens[p_path] = p_token;
	print_lt("REQUEST: user load tokens: " + itos(user_load_tokens.size()));
}

Ref<Resource> ResourceLoader::load(const String &p_path, const String &p_type_hint, CacheMode p_cache_mode, Error *r_error) {
	if (r_error) {
		*r_error = OK;
	}

	LoadThreadMode thread_mode = LOAD_THREAD_FROM_CURRENT;
	if (WorkerThreadPool::get_singleton()->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID) {
		// If user is initiating a single-threaded load from a WorkerThreadPool task,
		// we instead spawn a new task so there's a precondition that a load in a pool task
		// is always initiated by the engine. That makes certain aspects simpler, such as
		// cyclic load detection and awaiting.
		thread_mode = LOAD_THREAD_SPAWN_SINGLE;
	}
	Ref<LoadToken> load_token = _load_start(p_path, p_type_hint, thread_mode, p_cache_mode);
	if (load_token.is_null()) {
		if (r_error) {
			*r_error = FAILED;
		}
		return Ref<Resource>();
	}

	Ref<Resource> res = _load_complete(*load_token.ptr(), r_error);
	_wait_until_complete(load_token->local_path);
	return res;
}

Ref<ResourceLoader::LoadToken> ResourceLoader::_load_start(const String &p_path, const String &p_type_hint, LoadThreadMode p_thread_mode, CacheMode p_cache_mode, bool p_for_user, bool p_for_dependency) {
	String local_path = _validate_local_path(p_path);
	ERR_FAIL_COND_V(local_path.is_empty(), Ref<ResourceLoader::LoadToken>());

	bool ignoring_cache = p_cache_mode == CACHE_MODE_IGNORE || p_cache_mode == CACHE_MODE_IGNORE_DEEP;

	// Every level is a new load in this mode, so a cycle would never come back to a load in progress.
	Vector<String> ignore_deep_parents;
	if (p_cache_mode == CACHE_MODE_IGNORE_DEEP && curr_load_task) {
		ignore_deep_parents = curr_load_task->ignore_deep_parents;
		ignore_deep_parents.push_back(curr_load_task->local_path);
		if (ignore_deep_parents.has(local_path)) {
			print_verbose(vformat("CYCLE: '%s' needs '%s', which is waiting for it", curr_load_task->local_path, local_path));
			return Ref<LoadToken>();
		}
	}

	Ref<LoadToken> load_token;
	bool must_not_register = false;
	ThreadLoadTask *load_task_ptr = nullptr;
	{
		MutexLock thread_load_lock(thread_load_mutex);

		// The current load will wait for its dependencies sooner or later. That has to be known from the start,
		// or a dependency that needs the current load could begin to wait for it first.
		const bool is_dependency = p_for_dependency && curr_load_task && curr_load_task->status == THREAD_LOAD_IN_PROGRESS;

		if (exiting && (p_thread_mode != LOAD_THREAD_FROM_CURRENT || !Thread::is_main_thread())) {
			// Nothing would clean up after a load on another thread anymore. The main thread can still load for itself.
			return Ref<LoadToken>();
		}

		if (p_for_user) {
			LoadToken *existing_token = _load_threaded_request_reuse_user_token(p_path);
			if (existing_token) {
				return Ref<LoadToken>(existing_token);
			}
		}

		if (!ignoring_cache && thread_load_tasks.has(local_path)) {
			load_token = Ref<LoadToken>(thread_load_tasks[local_path].load_token);
			if (load_token.is_valid()) {
				if (p_for_user) {
					// Load task exists, with no user tokens at the moment.
					// Let's "attach" to it.
					_load_threaded_request_setup_user_token(load_token.ptr(), p_path);
				}
				const ThreadLoadTask *existing_task = &thread_load_tasks[local_path];
				// Of loads that need each other, only the one that closes the cycle may be refused.
				if (is_dependency && existing_task->status == THREAD_LOAD_IN_PROGRESS && !_is_cyclic_wait(curr_load_task, existing_task)) {
					_add_load_wait(curr_load_task, existing_task);
				}
				return load_token;
			} else {
				// The token is dying (reached 0 on another thread).
				// Ensure it's killed now so the path can be safely reused right away.
				thread_load_tasks[local_path].load_token->clear();
			}
		}

		load_token.instantiate();
		load_token->local_path = local_path;
		if (p_for_user) {
			_load_threaded_request_setup_user_token(load_token.ptr(), p_path);
		}

		//create load task
		{
			ThreadLoadTask load_task;

			load_task.load_token = load_token.ptr();
			load_task.local_path = local_path;
			load_task.type_hint = p_type_hint;
			load_task.cache_mode = p_cache_mode;
			load_task.use_sub_threads = p_thread_mode == LOAD_THREAD_DISTRIBUTE;
			load_task.ignore_deep_parents = ignore_deep_parents;
			if (p_cache_mode == CACHE_MODE_REUSE) {
				Ref<Resource> existing = ResourceCache::get_ref(local_path);
				if (existing.is_valid()) {
					//referencing is fine
					load_task.resource = existing;
					load_task.status = THREAD_LOAD_LOADED;
					load_task.progress = 1.0;
					DEV_ASSERT(!thread_load_tasks.has(local_path));
					thread_load_tasks[local_path] = load_task;
					return load_token;
				}
			}

			// Task hierarchy
			if (curr_load_task) {
				load_task.parent_task = curr_load_task;
				curr_load_task->sub_tasks.insert(load_task.local_path);
			}

			// If we want to ignore cache, but there's another task loading it, we can't add this one to the map.
			must_not_register = ignoring_cache && thread_load_tasks.has(local_path);
			if (must_not_register) {
				load_token->task_if_unregistered = memnew(ThreadLoadTask(load_task));
				load_task_ptr = load_token->task_if_unregistered;
			} else {
				DEV_ASSERT(!thread_load_tasks.has(local_path));
				HashMap<String, ResourceLoader::ThreadLoadTask>::Iterator E = thread_load_tasks.insert(local_path, load_task);
				load_task_ptr = &E->value;
			}
		}

		// It's important to keep the token alive because until the load completes,
		// which includes before the thread start, it may happen that no one is grabbing
		// the token anymore so it's released.
		load_task_ptr->load_token->reference();

		if (is_dependency) {
			_add_load_wait(curr_load_task, load_task_ptr);
		}

		if (p_thread_mode == LOAD_THREAD_FROM_CURRENT) {
			// The current thread may happen to be a thread from the pool.
			WorkerThreadPool::TaskID tid = WorkerThreadPool::get_singleton()->get_caller_task_id();
			if (tid != WorkerThreadPool::INVALID_TASK_ID) {
				load_task_ptr->task_id = tid;
				if (tid != own_pool_task) {
					// A pool task of someone else (e.g., a script) has taken over the outer load while waiting for it.
					// That task is not the loader's to wait for, as doing so would use up its ID.
					load_task_ptr->awaited = true;
				}
			} else {
				load_task_ptr->thread_id = Thread::get_caller_id();
			}
			_add_load_wait(curr_load_task, load_task_ptr);
		} else {
			queued_load_tasks.insert(load_task_ptr);
			load_task_ptr->task_id = WorkerThreadPool::get_singleton()->add_native_task(&ResourceLoader::_run_queued_load_task, load_task_ptr);
		}
	} // MutexLock(thread_load_mutex).

	if (p_thread_mode == LOAD_THREAD_FROM_CURRENT) {
		_run_load_task(load_task_ptr);

		MutexLock thread_load_lock(thread_load_mutex);
		_remove_load_wait(curr_load_task, load_task_ptr);
	}

	return load_token;
}

float ResourceLoader::_dependency_get_progress(const String &p_path) {
	if (thread_load_tasks.has(p_path)) {
		ThreadLoadTask &load_task = thread_load_tasks[p_path];
		if (load_task.in_progress_check) {
			// Given the fact that any resource loaded when an outer stack frame is
			// loading another one is considered a dependency of it, for progress
			// tracking purposes, a cycle can happen if even if the original resource
			// graphs involved have none. For instance, preload() can cause this.
			return load_task.max_reported_progress;
		}
		load_task.in_progress_check = true;
		float current_progress = 0.0;
		int dep_count = load_task.sub_tasks.size();
		if (dep_count > 0) {
			for (const String &E : load_task.sub_tasks) {
				current_progress += _dependency_get_progress(E);
			}
			current_progress /= float(dep_count);
			current_progress *= 0.5;
			current_progress += load_task.progress * 0.5;
		} else {
			current_progress = load_task.progress;
		}
		load_task.max_reported_progress = MAX(load_task.max_reported_progress, current_progress);
		load_task.in_progress_check = false;
		return load_task.max_reported_progress;
	} else {
		return 1.0; //assume finished loading it so it no longer exists
	}
}

ResourceLoader::ThreadLoadStatus ResourceLoader::load_threaded_get_status(const String &p_path, float *r_progress) {
	bool ensure_progress = false;
	ThreadLoadStatus status = THREAD_LOAD_IN_PROGRESS;
	{
		MutexLock thread_load_lock(thread_load_mutex);

		if (!user_load_tokens.has(p_path)) {
			print_verbose("load_threaded_get_status(): No threaded load for resource path '" + p_path + "' has been initiated or its result has already been collected.");
			return THREAD_LOAD_INVALID_RESOURCE;
		}

		String local_path = _validate_local_path(p_path);
		LoadToken *load_token = user_load_tokens[p_path];
		ThreadLoadTask *load_task_ptr;

		if (load_token->task_if_unregistered) {
			load_task_ptr = load_token->task_if_unregistered;
		} else {
			ERR_FAIL_COND_V_MSG(!thread_load_tasks.has(local_path), THREAD_LOAD_INVALID_RESOURCE, "Bug in ResourceLoader logic, please report.");
			load_task_ptr = &thread_load_tasks[local_path];
		}

		status = load_task_ptr->status;
		if (r_progress) {
			*r_progress = _dependency_get_progress(local_path);
		}

		if (status == THREAD_LOAD_LOADED && _can_wait_until_complete() && _is_incomplete_load(local_path)) {
			status = THREAD_LOAD_IN_PROGRESS;
		}

		// Support userland polling in a loop on the main thread.
		if (Thread::is_main_thread() && status == THREAD_LOAD_IN_PROGRESS) {
			uint64_t frame = Engine::get_singleton()->get_process_frames();
			if (frame == load_task_ptr->last_progress_check_main_thread_frame) {
				ensure_progress = true;
			} else {
				load_task_ptr->last_progress_check_main_thread_frame = frame;
			}
		}
	}

	if (ensure_progress) {
		_ensure_load_progress();
	}

	return status;
}

Ref<Resource> ResourceLoader::load_threaded_get(const String &p_path, Error *r_error) {
	if (r_error) {
		*r_error = OK;
	}

	Ref<Resource> res;
	String local_path;
	{
		MutexLock thread_load_lock(thread_load_mutex);

		if (!user_load_tokens.has(p_path)) {
			print_verbose("load_threaded_get(): No threaded load for resource path '" + p_path + "' has been initiated or its result has already been collected.");
			if (r_error) {
				*r_error = ERR_INVALID_PARAMETER;
			}
			return Ref<Resource>();
		}

		LoadToken *load_token = user_load_tokens[p_path];
		DEV_ASSERT(load_token->user_rc >= 1);
		local_path = load_token->local_path;

		// Support userland requesting on the main thread before the load is reported to be complete.
		if (Thread::is_main_thread() && !load_token->local_path.is_empty()) {
			ThreadLoadTask *load_task_ptr;

			if (load_token->task_if_unregistered) {
				load_task_ptr = load_token->task_if_unregistered;
			} else {
				if (!thread_load_tasks.has(load_token->local_path)) {
					print_error("Bug in ResourceLoader logic, please report.");
					if (r_error) {
						*r_error = ERR_BUG;
					}
					return Ref<Resource>();
				}

				load_task_ptr = &thread_load_tasks[load_token->local_path];
			}

			while (load_task_ptr->status == THREAD_LOAD_IN_PROGRESS) {
				thread_load_lock.temp_unlock();
				bool exit = !_ensure_load_progress();
				OS::get_singleton()->delay_usec(1000);
				if (MessageQueue::get_singleton()) {
					MessageQueue::get_singleton()->flush();
				}

				thread_load_lock.temp_relock();
				if (exit) {
					break;
				}
			}
		}

		res = _load_complete_inner(*load_token, r_error, thread_load_lock);

		load_token->user_rc--;
		if (load_token->user_rc == 0) {
			load_token->user_path.clear();
			user_load_tokens.erase(p_path);
			if (load_token->unreference()) {
				memdelete(load_token);
				load_token = nullptr;
			}
		}
	}

	print_lt("GET: user load tokens: " + itos(user_load_tokens.size()));

	_wait_until_complete(local_path);

	return res;
}

Ref<Resource> ResourceLoader::_load_complete(LoadToken &p_load_token, Error *r_error) {
	MutexLock thread_load_lock(thread_load_mutex);
	return _load_complete_inner(p_load_token, r_error, thread_load_lock);
}

void ResourceLoader::set_is_import_thread(bool p_import_thread) {
	import_thread = p_import_thread;
}

void ResourceLoader::notify_load_error(const String &p_err) {
	if (err_notify) {
		MessageQueue::get_main_singleton()->push_callable(callable_mp_static(err_notify).bind(p_err));
	}
}

void ResourceLoader::notify_dependency_error(const String &p_path, const String &p_dependency, const String &p_type) {
	if (dep_err_notify) {
		if (Thread::get_caller_id() == Thread::get_main_id()) {
			dep_err_notify(p_path, p_dependency, p_type);
		} else {
			MessageQueue::get_main_singleton()->push_callable(callable_mp_static(dep_err_notify).bind(p_path, p_dependency, p_type));
		}
	}
}

Ref<Resource> ResourceLoader::_load_complete_inner(LoadToken &p_load_token, Error *r_error, MutexLock<SafeBinaryMutex<BINARY_MUTEX_TAG>> &p_thread_load_lock) {
	if (r_error) {
		*r_error = OK;
	}

	ThreadLoadTask *load_task_ptr = nullptr;
	if (p_load_token.task_if_unregistered) {
		load_task_ptr = p_load_token.task_if_unregistered;
	} else {
		if (!thread_load_tasks.has(p_load_token.local_path)) {
			if (r_error) {
				*r_error = ERR_BUG;
			}
			ERR_FAIL_V_MSG(Ref<Resource>(), "Bug in ResourceLoader logic, please report.");
		}

		load_task_ptr = &thread_load_tasks[p_load_token.local_path];
	}

	// The caller holds the token, so an unregistered task stays alive as well while the mutex is unlocked.
	ThreadLoadTask &load_task = *load_task_ptr;

	if (load_task.status == THREAD_LOAD_IN_PROGRESS) {
		DEV_ASSERT((load_task.task_id == 0) != (load_task.thread_id == 0));

		if ((load_task.task_id != 0 && load_task.task_id == WorkerThreadPool::get_singleton()->get_caller_task_id()) ||
				(load_task.thread_id != 0 && load_task.thread_id == Thread::get_caller_id())) {
			// Load is in progress, but it's precisely this thread the one in charge.
			// That means this is a cyclic load.
			if (r_error) {
				*r_error = ERR_BUSY;
			}
			return Ref<Resource>();
		}

		if (_is_cyclic_wait(curr_load_task, &load_task)) {
			// Other threads are in charge, but they can't finish before the load on this one does.
			if (r_error) {
				*r_error = ERR_BUSY;
			}
			// Not an error by itself, as a scene may preload itself through its script. Loaders report what they can't do without.
			print_verbose(vformat("CYCLE: '%s' needs '%s', which is waiting for it", curr_load_task->local_path, load_task.local_path));
			return Ref<Resource>();
		}
		_add_load_wait(curr_load_task, &load_task);

		bool loader_is_wtp = load_task.task_id != 0;
		if (loader_is_wtp) {
			// Loading thread is in the worker pool.
			load_tasks_in_use++;
			p_thread_load_lock.temp_unlock();

			// The wtp won't let us wait on tasks that are older than us. But ResourceLoader has its own
			// deadlock detection and prevention in _run_load_task(), rely on that instead.
			load_task.load_token->reference();
			_run_load_task(&load_task);

			p_thread_load_lock.temp_relock();
			load_tasks_in_use--;
			load_task.awaited = true;
			// Mark nested loads with the same task id as awaited.
			for (KeyValue<String, ResourceLoader::ThreadLoadTask> &E : thread_load_tasks) {
				if (E.value.task_id == load_task.task_id) {
					E.value.awaited = true;
				}
			}

			DEV_ASSERT(load_task.status == THREAD_LOAD_FAILED || load_task.status == THREAD_LOAD_LOADED);
		} else if (load_task.need_wait) {
			// Loading thread is main or user thread.
			if (!load_task.cond_var) {
				load_task.cond_var = memnew(ConditionVariable);
			}
			load_task.awaiters_count++;
			load_tasks_in_use++;
			// The thread in charge may need a lock held here, such as the one of the script cache.
			WorkerThreadPool::unlock_allowed_mutexes();
			do {
				load_task.cond_var->wait(p_thread_load_lock);
				DEV_ASSERT((p_load_token.task_if_unregistered || thread_load_tasks.has(p_load_token.local_path)) && p_load_token.get_reference_count());
			} while (load_task.need_wait);
			// Never relock while holding the loader's own mutex, as others lock the two in the opposite order.
			p_thread_load_lock.temp_unlock();
			WorkerThreadPool::relock_allowed_mutexes();
			p_thread_load_lock.temp_relock();
			load_tasks_in_use--;
			load_task.awaiters_count--;
			if (load_task.awaiters_count == 0) {
				memdelete(load_task.cond_var);
				load_task.cond_var = nullptr;
			}

			DEV_ASSERT(load_task.status == THREAD_LOAD_FAILED || load_task.status == THREAD_LOAD_LOADED);
		}
		_remove_load_wait(curr_load_task, &load_task);
	}

	if (cleaning_tasks) {
		load_task.resource = Ref<Resource>();
		load_task.error = FAILED;
	}

	Ref<Resource> resource = load_task_ptr->resource;
	if (r_error) {
		*r_error = load_task_ptr->error;
	}
	_add_incomplete_load(load_task_ptr->local_path);

	if (resource.is_valid()) {
		if (load_task_ptr->parent_task) {
			if (!load_task_ptr->connections_propagated) {
				// A task awaiting another => Let the awaiter accumulate the resource changed connections.
				DEV_ASSERT(load_task_ptr->parent_task != load_task_ptr);
				for (const ThreadLoadTask::ResourceChangedConnection &rcc : load_task_ptr->resource_changed_connections) {
					load_task_ptr->parent_task->resource_changed_connections.push_back(rcc);
				}
				load_task_ptr->connections_propagated = true;
			}
		}
		if (!exiting || Thread::is_main_thread()) {
			// Make the resource changed connections, also if the task has a parent, as other threads
			// may get this resource before the outer load is done.
			// Signals are thread-safe, so any thread can migrate them to the standard signal mechanism.
			// Leaving it to the main thread would deadlock if that is waiting for this one.

			// The same path may still be loading on another thread, which can add connections and drop its
			// duplicate of the resource. So use a copy, and keep both ends of every connection alive.
			struct PendingConnection {
				Ref<Resource> source;
				Ref<RefCounted> target;
				Callable callable;
				uint32_t flags = 0;
			};
			LocalVector<PendingConnection> pending;
			for (const ThreadLoadTask::ResourceChangedConnection &rcc : load_task_ptr->resource_changed_connections) {
				pending.push_back({ Ref<Resource>(rcc.source), ObjectDB::get_ref<RefCounted>(rcc.callable.get_object_id()), rcc.callable, rcc.flags });
			}

			load_tasks_in_use++;
			p_thread_load_lock.temp_unlock();
			{
				// Another thread awaiting the same task may be making the same connections.
				static Mutex connect_mutex;
				MutexLock connect_lock(connect_mutex);

				for (const PendingConnection &pc : pending) {
					if (pc.source.is_null() || !pc.callable.is_valid()) {
						continue;
					}
					if (pc.target.is_null() && pc.callable.get_object_id().is_ref_counted()) {
						continue; // The target is being freed.
					}
					// An inner load may have made the connection already. Reference-counted ones must not be counted again.
					// Besides, connect_changed() would only collect them if this thread is in the middle of another load.
					if (!pc.source->is_connected(CoreStringName(changed), pc.callable)) {
						pc.source->connect(CoreStringName(changed), pc.callable, pc.flags);
					}
				}
			}
			pending.clear(); // May free resources, so not with the mutex held.
			p_thread_load_lock.temp_relock();
			load_tasks_in_use--;
		}
	}

	return resource;
}

bool ResourceLoader::_ensure_load_progress() {
	// Some servers may need a new engine iteration to allow the load to progress.
	// Since the only known one is the rendering server (in single thread mode), let's keep it simple and just sync it.
	// This may be refactored in the future to support other servers and have less coupling.
	if (OS::get_singleton()->is_separate_thread_rendering_enabled()) {
		return false; // Not needed.
	}
	RenderingServer::get_singleton()->sync();
	return true;
}

void ResourceLoader::resource_changed_connect(Resource *p_source, const Callable &p_callable, uint32_t p_flags) {
	print_lt(vformat("%d\t%ud:%s\t" FUNCTION_STR "\t%d", Thread::get_caller_id(), p_source->get_instance_id(), p_source->get_class(), p_callable.get_object_id()));

	MutexLock lock(thread_load_mutex);

	for (const ThreadLoadTask::ResourceChangedConnection &rcc : curr_load_task->resource_changed_connections) {
		if (unlikely(rcc.source == p_source && rcc.callable == p_callable)) {
			return;
		}
	}

	ThreadLoadTask::ResourceChangedConnection rcc;
	rcc.source = p_source;
	rcc.callable = p_callable;
	rcc.flags = p_flags;
	curr_load_task->resource_changed_connections.push_back(rcc);
	curr_load_task->resource_dependencies.push_back(p_source);
}

void ResourceLoader::resource_changed_disconnect(Resource *p_source, const Callable &p_callable) {
	print_lt(vformat("%d\t%ud:%s\t" FUNCTION_STR "t%d", Thread::get_caller_id(), p_source->get_instance_id(), p_source->get_class(), p_callable.get_object_id()));

	{
		MutexLock lock(thread_load_mutex);

		for (uint32_t i = 0; i < curr_load_task->resource_changed_connections.size(); ++i) {
			const ThreadLoadTask::ResourceChangedConnection &rcc = curr_load_task->resource_changed_connections[i];
			if (unlikely(rcc.source == p_source && rcc.callable == p_callable)) {
				curr_load_task->resource_dependencies.erase(p_source);
				curr_load_task->resource_changed_connections.remove_at_unordered(i);
				break;
			}
		}
	}

	// An inner load may have made the connection already.
	if (p_source->is_connected(CoreStringName(changed), p_callable)) {
		p_source->disconnect(CoreStringName(changed), p_callable);
	}
}

void ResourceLoader::resource_changed_emit(Resource *p_source) {
	print_lt(vformat("%d\t%ud:%s\t" FUNCTION_STR, Thread::get_caller_id(), p_source->get_instance_id(), p_source->get_class()));

	MutexLock lock(thread_load_mutex);

	for (const ThreadLoadTask::ResourceChangedConnection &rcc : curr_load_task->resource_changed_connections) {
		if (unlikely(rcc.source == p_source)) {
			rcc.callable.call();
		}
	}
}

// Gives a load the resource of an outer one that is still in progress, on whatever thread that one runs.
Ref<Resource> ResourceLoader::ensure_resource_ref_override_for_outer_load(const String &p_path, const String &p_res_type) {
	ERR_FAIL_COND_V(load_nesting == 0, Ref<Resource>()); // It makes no sense to use this from nesting level 0.
	const String local_path = _validate_local_path(p_path);

	// Not with the mutex held, as creating or freeing an object may run any code.
	Object *obj = ClassDB::instantiate(p_res_type);
	ERR_FAIL_NULL_V(obj, Ref<Resource>());
	Ref<Resource> placeholder(obj);
	if (placeholder.is_null()) {
		memdelete(obj);
		ERR_FAIL_V(Ref<Resource>());
	}
	placeholder->set_script_pending(true);

	{
		MutexLock thread_load_lock(thread_load_mutex);
		HashMap<String, ThreadLoadTask>::Iterator E = thread_load_tasks.find(local_path);
		if (E) {
			ThreadLoadTask &load_task = E->value;
			if (load_task.status == THREAD_LOAD_IN_PROGRESS) {
				if (load_task.ref_override.is_null()) {
					load_task.ref_override = placeholder;
				}
				if (load_task.runs > 0) {
					unfinished_loads.insert(local_path);
					_add_incomplete_load(local_path);
				}
				return load_task.ref_override;
			}
			if (load_task.resource.is_valid()) {
				return load_task.resource;
			}
		}
	}

	// The outer load has finished in the meantime, which can happen if it ran twice.
	return ResourceCache::get_ref(local_path);
}

// The object the current load has to fill if an inner one has asked for its resource already.
Ref<Resource> ResourceLoader::get_resource_ref_override(const String &p_path) {
	DEV_ASSERT(p_path == _validate_local_path(p_path));
	return claim_resource_ref_override(p_path, Ref<Resource>());
}

// Makes the object the current load is about to fill known to inner loads. If one of them was given
// another object in the meantime, that is returned, to be filled instead.
Ref<Resource> ResourceLoader::claim_resource_ref_override(const String &p_path, const Ref<Resource> &p_resource) {
	if (!curr_load_task || curr_load_task->local_path != p_path) {
		return p_resource;
	}

	MutexLock thread_load_lock(thread_load_mutex);
	Ref<Resource> to_fill = p_resource;
	// If the load runs twice, the other run must fill an object of its own.
	if (!curr_load_task->ref_override_taken && curr_load_task->status == THREAD_LOAD_IN_PROGRESS) {
		if (curr_load_task->ref_override.is_null()) {
			curr_load_task->ref_override = p_resource;
		}
		curr_load_task->ref_override_taken = curr_load_task->ref_override.is_valid();
		to_fill = curr_load_task->ref_override;
	}
	// One that has the path already was in the cache before, and is being replaced.
	if (to_fill.is_valid() && to_fill->get_path() != p_path) {
		curr_load_task->filled_resources.push_back(to_fill->get_instance_id());
	}
	return to_fill;
}

// For a load that was refused a script with ERR_BUSY, because the script is waiting for it.
// The script may not be compiled yet, which is fine for those who just store the reference. A resource that has it
// as its own script gets that later, see set_or_postpone_property().
// It may also be compiled, and still be waiting for the scripts it depends on.
Ref<Resource> ResourceLoader::get_unfinished_script(const String &p_path) {
	const String local_path = _validate_local_path(p_path);
	Ref<Resource> res;
	{
		MutexLock thread_load_lock(thread_load_mutex);
		HashMap<String, ThreadLoadTask>::Iterator E = thread_load_tasks.find(local_path);
		if (E) {
			// It may have finished in the meantime, if it ran twice.
			res = E->value.status == THREAD_LOAD_IN_PROGRESS ? E->value.ref_override : E->value.resource;
			if (E->value.runs > 0) {
				unfinished_loads.insert(local_path);
			}
			_add_incomplete_load(local_path);
		}
	}
	return Object::cast_to<Script>(res.ptr()) ? res : Ref<Resource>();
}

// A script is valid before the one it extends is compiled, and an instance made by then would lack the defaults of that one.
// Only a valid script is asked for its base, as others may be getting theirs.
static bool _is_script_valid_with_bases(const Script *p_script) {
	Ref<Script> base;
	for (const Script *script = p_script; script; script = base.ptr()) {
		if (!script->is_script_valid()) {
			return false;
		}
		base = script->get_base_script();
	}
	return true;
}

// For format loaders. A resource can only make its script instance once the script is compiled, and would lose the values
// for it otherwise. From such a script on, what the resource doesn't take by itself is collected instead.
void ResourceLoader::set_or_postpone_property(Resource *p_resource, const StringName &p_name, const Variant &p_value, PostponedProperties &r_postponed) {
	if (r_postponed.is_empty()) {
		const Script *script = p_name == CoreStringName(script) ? Object::cast_to<Script>(p_value) : nullptr;
		if (!script || _is_script_valid_with_bases(script)) {
			p_resource->set(p_name, p_value);
			return;
		}
	} else {
		bool valid = false;
		p_resource->set(p_name, p_value, &valid);
		if (valid) {
			return;
		}
	}
	r_postponed.push_back({ p_name, p_value });
}

// Leaves the properties to the load of a script they still have to wait for, which sets them when it ends. If there is none,
// everything is compiled, or has failed to be.
bool ResourceLoader::_store_postponed_properties(const Ref<Resource> &p_resource, const PostponedProperties &p_postponed, const ThreadLoadTask *p_ending_load) {
	MutexLock thread_load_lock(thread_load_mutex);

	ThreadLoadTask *load_task = nullptr;
	Ref<Script> base;
	for (const Script *script = Object::cast_to<Script>(p_postponed[0].second); script; script = base.ptr()) {
		HashMap<String, ThreadLoadTask>::Iterator E = thread_load_tasks.find(script->get_path());
		const bool running = E && E->value.runs > 0 && &E->value != p_ending_load;
		if (!script->is_script_valid()) {
			if (running) {
				load_task = &E->value;
			}
			// Otherwise, its load may not have begun. That of a script that extends it sees to that before it ends.
			if (!load_task) {
				return false;
			}
			load_task->postponed_properties.push_back({ p_resource, p_postponed });
			// Whoever waits for the current load has to wait for this too.
			unfinished_loads.insert(load_task->local_path);
			_add_incomplete_load(load_task->local_path);
			return true;
		}
		if (running && !load_task) {
			load_task = &E->value;
		}
		base = script->get_base_script();
	}
	return false;
}

void ResourceLoader::set_postponed_properties(const Ref<Resource> &p_resource, PostponedProperties &p_postponed) {
	if (p_postponed.is_empty()) {
		p_resource->set_script_pending(false);
		return;
	}

	if (_store_postponed_properties(p_resource, p_postponed, nullptr)) {
		return;
	}

	for (const Pair<StringName, Variant> &property : p_postponed) {
		_set_postponed_property(*p_resource, property.first, property.second);
	}
	p_resource->set_script_pending(false);
}

void ResourceLoader::_set_postponed_property(Resource *p_resource, const StringName &p_name, Variant p_value) {
	// As the format loaders do, which could not know the types before the resource had its script.
	if (p_value.get_type() == Variant::ARRAY) {
		const Array set_array = p_value;
		const Variant get_value = p_resource->get(p_name);
		if (get_value.get_type() == Variant::ARRAY) {
			const Array get_array = get_value;
			if (!set_array.is_same_typed(get_array)) {
				p_value = Array(set_array, get_array.get_element_type());
			}
		}
	} else if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary set_dict = p_value;
		const Variant get_value = p_resource->get(p_name);
		if (get_value.get_type() == Variant::DICTIONARY) {
			const Dictionary get_dict = get_value;
			if (!set_dict.is_same_typed(get_dict)) {
				p_value = Dictionary(set_dict, get_dict.get_key_type(), get_dict.get_value_type());
			}
		}
	}
	p_resource->set(p_name, p_value);
}

bool ResourceLoader::exists(const String &p_path, const String &p_type_hint) {
	String local_path = _validate_local_path(p_path);

	if (ResourceCache::has(local_path)) {
		return true; // If cached, it probably exists
	}

	String path = _path_remap(local_path);

	// Try all loaders and pick the first match for the type hint
	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(path, p_type_hint)) {
			continue;
		}

		if (loader[i]->exists(path)) {
			return true;
		}
	}

	return false;
}

void ResourceLoader::add_resource_format_loader(Ref<ResourceFormatLoader> p_format_loader, bool p_at_front) {
	ERR_FAIL_COND(p_format_loader.is_null());
	ERR_FAIL_COND(loader_count >= MAX_LOADERS);

	if (p_at_front) {
		for (int i = loader_count; i > 0; i--) {
			loader[i] = loader[i - 1];
		}
		loader[0] = p_format_loader;
		loader_count++;
	} else {
		loader[loader_count++] = p_format_loader;
	}
}

void ResourceLoader::remove_resource_format_loader(Ref<ResourceFormatLoader> p_format_loader) {
	ERR_FAIL_COND(p_format_loader.is_null());

	// Find loader
	int i = 0;
	for (; i < loader_count; ++i) {
		if (loader[i] == p_format_loader) {
			break;
		}
	}

	ERR_FAIL_COND(i >= loader_count); // Not found

	// Shift next loaders up
	for (; i < loader_count - 1; ++i) {
		loader[i] = loader[i + 1];
	}
	loader[loader_count - 1].unref();
	--loader_count;
}

String ResourceLoader::get_import_group_file(const String &p_path) {
	String local_path = _path_remap(_validate_local_path(p_path));

	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(local_path)) {
			continue;
		}

		return loader[i]->get_import_group_file(p_path);
	}

	return String(); //not found
}

bool ResourceLoader::is_import_valid(const String &p_path) {
	String local_path = _path_remap(_validate_local_path(p_path));

	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(local_path)) {
			continue;
		}

		return loader[i]->is_import_valid(p_path);
	}

	return false; //not found
}

bool ResourceLoader::is_imported(const String &p_path) {
	String local_path = _path_remap(_validate_local_path(p_path));

	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(local_path)) {
			continue;
		}

		return loader[i]->is_imported(p_path);
	}

	return false; //not found
}

void ResourceLoader::get_dependencies(const String &p_path, List<String> *p_dependencies, bool p_add_types) {
	String local_path = _path_remap(_validate_local_path(p_path));

	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(local_path)) {
			continue;
		}

		loader[i]->get_dependencies(local_path, p_dependencies, p_add_types);
	}
}

Error ResourceLoader::rename_dependencies(const String &p_path, const HashMap<String, String> &p_map) {
	String local_path = _path_remap(_validate_local_path(p_path));

	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(local_path)) {
			continue;
		}

		return loader[i]->rename_dependencies(local_path, p_map);
	}

	return OK; // ??
}

void ResourceLoader::get_classes_used(const String &p_path, HashSet<StringName> *r_classes) {
	String local_path = _validate_local_path(p_path);

	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(local_path)) {
			continue;
		}

		return loader[i]->get_classes_used(p_path, r_classes);
	}
}

String ResourceLoader::get_resource_type(const String &p_path) {
	String local_path = _validate_local_path(p_path);

	for (int i = 0; i < loader_count; i++) {
		String result = loader[i]->get_resource_type(local_path);
		if (!result.is_empty()) {
			return result;
		}
	}

	return "";
}

String ResourceLoader::get_resource_script_class(const String &p_path) {
	String local_path = _validate_local_path(p_path);

	for (int i = 0; i < loader_count; i++) {
		String result = loader[i]->get_resource_script_class(local_path);
		if (!result.is_empty()) {
			return result;
		}
	}

	return "";
}

ResourceUID::ID ResourceLoader::get_resource_uid(const String &p_path) {
	const String local_path = _validate_local_path(p_path);
	if (!Engine::get_singleton()->is_editor_hint()) {
		return ResourceUID::get_singleton()->get_path_id(local_path);
	}

	for (int i = 0; i < loader_count; i++) {
		ResourceUID::ID id = loader[i]->get_resource_uid(local_path);
		if (id != ResourceUID::INVALID_ID) {
			return id;
		}
	}

	return ResourceUID::INVALID_ID;
}

bool ResourceLoader::should_create_uid_file(const String &p_path) {
	const String local_path = _validate_local_path(p_path);
	if (FileAccess::exists(local_path + ".uid")) {
		return false;
	}

	for (int i = 0; i < loader_count; i++) {
		if (loader[i]->recognize_path(local_path)) {
			return !loader[i]->has_custom_uid_support();
		}
	}
	return false;
}

String ResourceLoader::_path_remap(const String &p_path, bool *r_translation_remapped) {
	String new_path = p_path;

	if (translation_remaps.has(p_path)) {
		// translation_remaps has the following format:
		//   { "res://path.png": PackedStringArray( "res://path-ru.png:ru", "res://path-de.png:de" ) }

		// To find the path of the remapped resource, we extract the locale name after
		// the last ':' to match the project locale.

		// An extra remap may still be necessary afterwards due to the text -> binary converter on export.

		String locale = TranslationServer::get_singleton()->get_locale();
		ERR_FAIL_COND_V_MSG(locale.length() < 2, p_path, vformat("Could not remap path '%s' for translation as configured locale '%s' is invalid.", p_path, locale));

		Vector<String> &res_remaps = *translation_remaps.getptr(new_path);

		int best_score = 0;
		for (int i = 0; i < res_remaps.size(); i++) {
			int split = res_remaps[i].rfind_char(':');
			if (split == -1) {
				continue;
			}
			String l = res_remaps[i].substr(split + 1).strip_edges();
			int score = TranslationServer::get_singleton()->compare_locales(locale, l);
			if (score > 0 && score >= best_score) {
				new_path = res_remaps[i].left(split);
				best_score = score;
				if (score == 10) {
					break; // Exact match, skip the rest.
				}
			}
		}

		if (r_translation_remapped) {
			*r_translation_remapped = true;
		}

		// Fallback to p_path if new_path does not exist.
		if (!FileAccess::exists(new_path + ".import") &&
				!FileAccess::exists(new_path + ".remap") &&
				!FileAccess::exists(new_path)) {
			WARN_PRINT(vformat("Translation remap '%s' does not exist. Falling back to '%s'.", new_path, p_path));
			new_path = p_path;
		}
	}

	// Usually, there's no remap file and FileAccess::exists() is faster than FileAccess::open().
	new_path = ResourceUID::ensure_path(new_path);
	if (FileAccess::exists(new_path + ".remap")) {
		Error err;
		Ref<FileAccess> f = FileAccess::open(new_path + ".remap", FileAccess::READ, &err);
		if (f.is_valid()) {
			VariantParser::StreamFile stream;
			stream.f = f;

			String assign;
			Variant value;
			VariantParser::Tag next_tag;

			int lines = 0;
			String error_text;
			while (true) {
				assign = Variant();
				next_tag.fields.clear();
				next_tag.name = String();

				err = VariantParser::parse_tag_assign_eof(&stream, lines, error_text, next_tag, assign, value, nullptr, true);
				if (err == ERR_FILE_EOF) {
					break;
				} else if (err != OK) {
					ERR_PRINT(vformat("Parse error: %s.remap:%d error: %s.", p_path, lines, error_text));
					break;
				}

				if (assign == "path") {
					new_path = value;
					break;
				} else if (next_tag.name != "remap") {
					break;
				}
			}
		}
	}

	return new_path;
}

String ResourceLoader::import_remap(const String &p_path) {
	if (ResourceFormatImporter::get_singleton()->recognize_path(p_path)) {
		return ResourceFormatImporter::get_singleton()->get_internal_resource_path(p_path);
	}

	return p_path;
}

String ResourceLoader::path_remap(const String &p_path) {
	return _path_remap(p_path);
}

void ResourceLoader::reload_translation_remaps() {
	List<Resource *> to_reload;

	{
		MutexLock lock(ResourceCache::lock);
		for (Resource &remapped : remapped_list) {
			to_reload.push_back(&remapped);
		}
	}

	//now just make sure to not delete any of these resources while changing locale..
	while (to_reload.front()) {
		to_reload.front()->get()->reload_from_file();
		to_reload.pop_front();
	}
}

void ResourceLoader::load_translation_remaps() {
	if (!ProjectSettings::get_singleton()->has_setting("internationalization/locale/translation_remaps")) {
		return;
	}

	Dictionary remaps = GLOBAL_GET("internationalization/locale/translation_remaps");
	for (const KeyValue<Variant, Variant> &kv : remaps) {
		Array langs = kv.value;
		Vector<String> lang_remaps;
		lang_remaps.resize(langs.size());
		String *lang_remaps_ptrw = lang_remaps.ptrw();
		for (const Variant &lang : langs) {
			*lang_remaps_ptrw++ = lang;
		}

		translation_remaps[String(kv.key)] = lang_remaps;
	}
}

void ResourceLoader::clear_translation_remaps() {
	translation_remaps.clear();
	while (remapped_list.first() != nullptr) {
		remapped_list.remove(remapped_list.first());
	}
}

void ResourceLoader::clear_thread_load_tasks() {
	// Bring the thing down as quickly as possible without causing deadlocks or leaks.

	MutexLock thread_load_lock(thread_load_mutex);
	cleaning_tasks = true;

	while (true) {
		// A load task may still be in use by a pool task or by a waiting thread after the load has finished.
		bool none_running = load_tasks_in_use == 0 && unfinished_loads.is_empty();
		for (int tid : yielders) {
			WorkerThreadPool::get_singleton()->notify_yield_over(tid);
		}
		if (thread_load_tasks.size()) {
			for (KeyValue<String, ResourceLoader::ThreadLoadTask> &E : thread_load_tasks) {
				if (E.value.status == THREAD_LOAD_IN_PROGRESS) {
					if (E.value.cond_var && E.value.need_wait) {
						E.value.cond_var->notify_all();
					}
					E.value.need_wait = false;
					none_running = false;
				}
			}
		}
		if (none_running) {
			break;
		}

		thread_load_lock.temp_unlock();

		if (MessageQueue::get_singleton()) {
			MessageQueue::get_singleton()->flush();
		}

		OS::get_singleton()->delay_usec(1000);

		thread_load_lock.temp_relock();
	}

	while (user_load_tokens.begin()) {
		LoadToken *user_token = user_load_tokens.begin()->value;
		user_load_tokens.remove(user_load_tokens.begin());
		DEV_ASSERT(user_token->user_rc > 0 && !user_token->user_path.is_empty());
		user_token->user_path.clear();
		user_token->user_rc = 0;
		user_token->unreference();
	}

	// Pool tasks for loads that another thread did may still be queued. Don't wait for them, since
	// the pool may be busy with tasks that only end later in the shutdown. Make them do nothing instead.
	queued_load_tasks.clear();
	thread_load_tasks.clear();
	thread_waiting_on.clear();
	load_waits.clear();
	// yielders is already guaranteed to be empty now

	cleaning_tasks = false;
	exiting = true;
}

void ResourceLoader::set_load_callback(ResourceLoadedCallback p_callback) {
	_loaded_callback = p_callback;
}

ResourceLoadedCallback ResourceLoader::_loaded_callback = nullptr;

Ref<ResourceFormatLoader> ResourceLoader::_find_custom_resource_format_loader(const String &p_path) {
	for (int i = 0; i < loader_count; ++i) {
		if (loader[i]->get_script_instance() && loader[i]->get_script_instance()->get_script()->get_path() == p_path) {
			return loader[i];
		}
	}
	return Ref<ResourceFormatLoader>();
}

bool ResourceLoader::add_custom_resource_format_loader(const String &p_script_path) {
	if (_find_custom_resource_format_loader(p_script_path).is_valid()) {
		return false;
	}

	Ref<Resource> res = ResourceLoader::load(p_script_path);
	ERR_FAIL_COND_V(res.is_null(), false);
	ERR_FAIL_COND_V(!res->is_class("Script"), false);

	Ref<Script> s = res;
	StringName ibt = s->get_instance_base_type();
	bool valid_type = ClassDB::is_parent_class(ibt, "ResourceFormatLoader");
	ERR_FAIL_COND_V_MSG(!valid_type, false, vformat("Failed to add a custom resource loader, script '%s' does not inherit 'ResourceFormatLoader'.", p_script_path));

	Object *obj = ClassDB::instantiate(ibt);
	ERR_FAIL_NULL_V_MSG(obj, false, vformat("Failed to add a custom resource loader, cannot instantiate '%s'.", ibt));

	Ref<ResourceFormatLoader> crl = Object::cast_to<ResourceFormatLoader>(obj);
	crl->set_script(s);
	ResourceLoader::add_resource_format_loader(crl);

	return true;
}

void ResourceLoader::set_create_missing_resources_if_class_unavailable(bool p_enable) {
	create_missing_resources_if_class_unavailable = p_enable;
}

void ResourceLoader::add_custom_loaders() {
	// Custom loaders registration exploits global class names

	String custom_loader_base_class = ResourceFormatLoader::get_class_static();

	LocalVector<StringName> global_classes;
	ScriptServer::get_global_class_list(global_classes);

	for (const StringName &class_name : global_classes) {
		StringName base_class = ScriptServer::get_global_class_native_base(class_name);

		if (base_class == custom_loader_base_class) {
			String path = ScriptServer::get_global_class_path(class_name);
			add_custom_resource_format_loader(path);
		}
	}
}

void ResourceLoader::remove_custom_loaders() {
	Vector<Ref<ResourceFormatLoader>> custom_loaders;
	for (int i = 0; i < loader_count; ++i) {
		if (loader[i]->get_script_instance()) {
			custom_loaders.push_back(loader[i]);
		}
	}

	for (int i = 0; i < custom_loaders.size(); ++i) {
		remove_resource_format_loader(custom_loaders[i]);
	}
}

bool ResourceLoader::is_cleaning_tasks() {
	MutexLock lock(thread_load_mutex);
	return cleaning_tasks;
}

Vector<String> ResourceLoader::list_directory(const String &p_directory) {
	RBSet<String> files_found;
	Ref<DirAccess> dir = DirAccess::open(p_directory);
	if (dir.is_null()) {
		return Vector<String>();
	}

	Error err = dir->list_dir_begin();
	if (err != OK) {
		return Vector<String>();
	}

	String d = dir->get_next();
	while (!d.is_empty()) {
		bool recognized = false;
		if (dir->current_is_dir()) {
			if (d != "." && d != "..") {
				d += "/";
				recognized = true;
			}
		} else {
			if (d.ends_with(".import") || d.ends_with(".remap") || d.ends_with(".uid")) {
				d = d.substr(0, d.rfind_char('.'));
			}

			if (d.ends_with(".gdc")) {
				d = d.substr(0, d.rfind_char('.'));
				d += ".gd";
			}

			const String full_path = p_directory.path_join(d);
			// Try all loaders and pick the first match for the type hint.
			for (int i = 0; i < loader_count; i++) {
				if (loader[i]->recognize_path(full_path)) {
					recognized = true;
					break;
				}
			}
		}

		if (recognized) {
			files_found.insert(d);
		}
		d = dir->get_next();
	}

	Vector<String> ret;
	for (const String &f : files_found) {
		ret.push_back(f);
	}

	return ret;
}

void ResourceLoader::initialize() {}

void ResourceLoader::finalize() {}

ResourceLoadErrorNotify ResourceLoader::err_notify = nullptr;
DependencyErrorNotify ResourceLoader::dep_err_notify = nullptr;

bool ResourceLoader::create_missing_resources_if_class_unavailable = false;
bool ResourceLoader::abort_on_missing_resource = true;
bool ResourceLoader::timestamp_on_load = false;

thread_local bool ResourceLoader::import_thread = false;
thread_local int ResourceLoader::load_nesting = 0;
thread_local ResourceLoader::ThreadLoadTask *ResourceLoader::curr_load_task = nullptr;
thread_local WorkerThreadPool::TaskID ResourceLoader::own_pool_task = WorkerThreadPool::INVALID_TASK_ID;

SafeBinaryMutex<ResourceLoader::BINARY_MUTEX_TAG> &_get_res_loader_mutex() {
	return ResourceLoader::thread_load_mutex;
}

template <>
thread_local SafeBinaryMutex<ResourceLoader::BINARY_MUTEX_TAG>::TLSData SafeBinaryMutex<ResourceLoader::BINARY_MUTEX_TAG>::tls_data(_get_res_loader_mutex());
SafeBinaryMutex<ResourceLoader::BINARY_MUTEX_TAG> ResourceLoader::thread_load_mutex;
HashMap<String, ResourceLoader::ThreadLoadTask> ResourceLoader::thread_load_tasks;
HashMap<int, ResourceLoader::ThreadLoadTask *> ResourceLoader::thread_waiting_on;
LocalVector<int> ResourceLoader::yielders;
LocalVector<ResourceLoader::LoadWait> ResourceLoader::load_waits;
HashSet<ResourceLoader::ThreadLoadTask *> ResourceLoader::queued_load_tasks;
uint32_t ResourceLoader::load_tasks_in_use = 0;

bool ResourceLoader::cleaning_tasks = false;
bool ResourceLoader::exiting = false;

HashSet<String> ResourceLoader::unfinished_loads;
HashMap<String, HashSet<String>> ResourceLoader::incomplete_loads;

HashMap<String, ResourceLoader::LoadToken *> ResourceLoader::user_load_tokens;

SelfList<Resource>::List ResourceLoader::remapped_list;
HashMap<String, Vector<String>> ResourceLoader::translation_remaps;

ResourceLoaderImport ResourceLoader::import = nullptr;
