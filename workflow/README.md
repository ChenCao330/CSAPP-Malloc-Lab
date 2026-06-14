# Workflow

A small C++17 library that models a **workflow** as a directed acyclic graph of
**tasks** connected by **dependencies**, with the four requested operations:

| Operation       | API                                            | Notes                                                         |
| --------------- | ---------------------------------------------- | ------------------------------------------------------------- |
| add task        | `int addTask(const std::string& name)`         | Returns a generated, stable task id.                          |
| add dependency  | `void addDependency(int taskId, int dependsOnId)` | `taskId` depends on `dependsOnId`; idempotent; validates ids. |
| order           | `std::vector<int> order() const`               | Topological sort (Kahn's algorithm); throws on cycles.        |
| deep copy       | copy ctor / `operator=` / `clone()`            | Fully independent duplicate of tasks and edges.               |

## Design

- `Task` — `{ id, name }`. Owned exclusively by its `Workflow` through
  `std::unique_ptr`.
- `Workflow` — owns the tasks (`id -> unique_ptr<Task>`) and an adjacency map
  (`id -> prerequisite ids`).

### Dependency semantics

`addDependency(A, B)` means *"A depends on B"*: `B` is a prerequisite and must
run before `A`. In `order()` a task's in-degree equals its number of
prerequisites; tasks are released only after all prerequisites complete. Ties
are broken by ascending id for deterministic output.

### Why deep copy is meaningful here

Because tasks are held by `unique_ptr`, the compiler-generated copy operations
are deleted. The explicit copy constructor / assignment allocate brand-new
`Task` objects and copy the edge map, so the source and the copy share no
storage — mutating one never affects the other. This invariant is verified in
the tests (including comparing object addresses).

## Build & run

```bash
cd workflow
make run
```

This compiles the library and runs the built-in test suite plus a small
end-to-end demo printing a valid execution plan.
