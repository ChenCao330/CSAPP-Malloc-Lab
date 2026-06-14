#ifndef WORKFLOW_H
#define WORKFLOW_H

#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace wf {

// A single unit of work in a Workflow.
//
// Tasks are owned exclusively by the Workflow that creates them (via
// std::unique_ptr). This ownership model is what makes deep copy a real,
// observable operation: copying a Workflow must duplicate every Task it owns
// rather than sharing pointers with the source.
struct Task {
    int id;            // stable identifier, unique within a Workflow
    std::string name;  // human readable label

    Task(int id, std::string name) : id(id), name(std::move(name)) {}
};

// Raised when a dependency edge would create a cycle, making a valid
// execution order impossible.
class CycleError : public std::runtime_error {
public:
    explicit CycleError(const std::string& msg) : std::runtime_error(msg) {}
};

// A directed acyclic graph of Tasks connected by dependency edges.
//
// Dependency semantics: addDependency(A, B) means "A depends on B", i.e. B is a
// prerequisite of A and must run before A in any valid order.
class Workflow {
public:
    Workflow() = default;

    // --- Deep copy -----------------------------------------------------------
    // Because Tasks are owned through unique_ptr, the compiler-generated copy
    // operations are deleted. We provide an explicit deep copy: the new
    // Workflow owns brand new Task objects and an independent dependency graph,
    // so mutating one Workflow never affects the other.
    Workflow(const Workflow& other);
    Workflow& operator=(const Workflow& other);

    // Moves are cheap and safe to default.
    Workflow(Workflow&&) noexcept = default;
    Workflow& operator=(Workflow&&) noexcept = default;

    ~Workflow() = default;

    // Convenience alias for an explicit deep copy.
    Workflow clone() const { return *this; }

    // --- Mutators ------------------------------------------------------------

    // Create a new task with the given name and return its generated id.
    int addTask(const std::string& name);

    // Declare that `taskId` depends on `dependsOnId` (the prerequisite).
    // Throws std::invalid_argument if either id is unknown or if the edge is a
    // self-dependency. Duplicate edges are ignored (idempotent).
    void addDependency(int taskId, int dependsOnId);

    // --- Queries -------------------------------------------------------------

    // Return a valid execution order: a list of task ids such that every
    // prerequisite appears before the task that depends on it (topological
    // sort via Kahn's algorithm). Throws CycleError if the graph has a cycle.
    // Ties are broken by ascending task id for deterministic output.
    std::vector<int> order() const;

    bool hasTask(int taskId) const { return tasks_.find(taskId) != tasks_.end(); }
    std::size_t taskCount() const { return tasks_.size(); }
    const Task& task(int taskId) const;

    // Prerequisite ids of a task (the tasks it directly depends on).
    const std::vector<int>& dependencies(int taskId) const;

private:
    int nextId_ = 0;
    // id -> owned Task
    std::unordered_map<int, std::unique_ptr<Task>> tasks_;
    // id -> list of prerequisite ids (edges: prerequisite must precede key)
    std::unordered_map<int, std::vector<int>> deps_;

    void requireTask(int taskId) const;
    void copyFrom(const Workflow& other);
};

}  // namespace wf

#endif  // WORKFLOW_H
