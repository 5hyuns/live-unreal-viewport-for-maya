#pragma once
// Tasks for Maya's idle queue. Maya keeps a queued task's function pointer
// even after the plug-in is unloaded, and there is no way to take it back:
// if the plug-in's code were gone by then, Maya would jump into freed memory.
// So tasks go through here: each one is counted, and unloading while a task
// still waits keeps the plug-in's code in memory (see plugin.cpp). A task
// clears its own "queued" state first, then returns when unloaded() is set,
// so a later load of the plug-in queues it again.

#include <maya/MGlobal.h>

#include <atomic>

namespace luv::idle {

using Task = void (*)();

inline std::atomic<int>& pendingCount() {
    static std::atomic<int> count{0};
    return count;
}

inline std::atomic<bool>& unloaded() {
    static std::atomic<bool> flag{false};
    return flag;
}

inline void runTask(void* data) {
    pendingCount().fetch_sub(1);
    reinterpret_cast<Task>(data)();
}

// Queues `task` to run once on Maya's idle queue.
inline void queue(Task task, MGlobal::MIdleTaskPriority priority = MGlobal::kHighIdlePriority) {
    pendingCount().fetch_add(1);
    MGlobal::executeTaskOnIdle(runTask, reinterpret_cast<void*>(task), priority);
}

}  // namespace luv::idle
