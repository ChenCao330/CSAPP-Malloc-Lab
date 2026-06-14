#include "workflow.h"

#include <algorithm>
#include <queue>

namespace wf {

void Workflow::copyFrom(const Workflow& other) {
    nextId_ = other.nextId_;
    tasks_.clear();
    tasks_.reserve(other.tasks_.size());
    for (const auto& [id, taskPtr] : other.tasks_) {
        // Allocate a fresh Task so the copy owns independent storage.
        tasks_[id] = std::make_unique<Task>(taskPtr->id, taskPtr->name);
    }
    // The dependency map holds plain values, so a straight copy is deep enough.
    deps_ = other.deps_;
}

Workflow::Workflow(const Workflow& other) { copyFrom(other); }

Workflow& Workflow::operator=(const Workflow& other) {
    if (this != &other) {
        copyFrom(other);
    }
    return *this;
}

int Workflow::addTask(const std::string& name) {
    int id = nextId_++;
    tasks_[id] = std::make_unique<Task>(id, name);
    deps_[id];  // ensure an (empty) adjacency entry exists
    return id;
}

void Workflow::requireTask(int taskId) const {
    if (tasks_.find(taskId) == tasks_.end()) {
        throw std::invalid_argument("unknown task id: " + std::to_string(taskId));
    }
}

void Workflow::addDependency(int taskId, int dependsOnId) {
    requireTask(taskId);
    requireTask(dependsOnId);
    if (taskId == dependsOnId) {
        throw std::invalid_argument("a task cannot depend on itself: " +
                                    std::to_string(taskId));
    }
    auto& prereqs = deps_[taskId];
    if (std::find(prereqs.begin(), prereqs.end(), dependsOnId) == prereqs.end()) {
        prereqs.push_back(dependsOnId);
    }
}

const Task& Workflow::task(int taskId) const {
    requireTask(taskId);
    return *tasks_.at(taskId);
}

const std::vector<int>& Workflow::dependencies(int taskId) const {
    requireTask(taskId);
    return deps_.at(taskId);
}

std::vector<int> Workflow::order() const {
    // Kahn's algorithm. in-degree(task) = number of prerequisites still pending.
    std::unordered_map<int, int> indegree;
    indegree.reserve(tasks_.size());
    for (const auto& [id, _] : tasks_) {
        indegree[id] = 0;
    }
    // prerequisite -> dependents (reverse of deps_) for relaxation.
    std::unordered_map<int, std::vector<int>> dependents;
    for (const auto& [taskId, prereqs] : deps_) {
        indegree[taskId] += static_cast<int>(prereqs.size());
        for (int prereq : prereqs) {
            dependents[prereq].push_back(taskId);
        }
    }

    // Min-heap on id keeps the output deterministic across runs/platforms.
    std::priority_queue<int, std::vector<int>, std::greater<int>> ready;
    for (const auto& [id, deg] : indegree) {
        if (deg == 0) {
            ready.push(id);
        }
    }

    std::vector<int> result;
    result.reserve(tasks_.size());
    while (!ready.empty()) {
        int id = ready.top();
        ready.pop();
        result.push_back(id);
        auto it = dependents.find(id);
        if (it == dependents.end()) {
            continue;
        }
        for (int dependent : it->second) {
            if (--indegree[dependent] == 0) {
                ready.push(dependent);
            }
        }
    }

    if (result.size() != tasks_.size()) {
        throw CycleError("workflow contains a cycle; no valid order exists");
    }
    return result;
}

}  // namespace wf
