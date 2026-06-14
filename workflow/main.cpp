#include <cassert>
#include <iostream>
#include <string>
#include <unordered_map>

#include "workflow.h"

using wf::CycleError;
using wf::Workflow;

namespace {

// Verify that for the produced order, every prerequisite appears before the
// task that depends on it.
bool isValidOrder(const Workflow& w, const std::vector<int>& order) {
    std::unordered_map<int, int> position;
    for (int i = 0; i < static_cast<int>(order.size()); ++i) {
        position[order[i]] = i;
    }
    if (position.size() != w.taskCount()) {
        return false;  // missing or duplicate tasks
    }
    for (int id : order) {
        for (int prereq : w.dependencies(id)) {
            if (position[prereq] >= position[id]) {
                return false;
            }
        }
    }
    return true;
}

void testAddTaskAndDependency() {
    Workflow w;
    int a = w.addTask("a");
    int b = w.addTask("b");
    assert(w.taskCount() == 2);
    assert(w.task(a).name == "a");

    w.addDependency(b, a);  // b depends on a
    assert(w.dependencies(b).size() == 1);

    // Idempotent: adding the same edge twice does not duplicate it.
    w.addDependency(b, a);
    assert(w.dependencies(b).size() == 1);

    // Validation.
    bool threw = false;
    try {
        w.addDependency(b, b);  // self-dependency
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    assert(threw);

    threw = false;
    try {
        w.addDependency(b, 999);  // unknown id
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    assert(threw);
    std::cout << "[ok] addTask / addDependency\n";
}

void testOrder() {
    Workflow w;
    int compile = w.addTask("compile");
    int test = w.addTask("test");
    int lint = w.addTask("lint");
    int deploy = w.addTask("deploy");

    w.addDependency(test, compile);    // test needs compile
    w.addDependency(deploy, test);      // deploy needs test
    w.addDependency(deploy, lint);      // deploy needs lint

    auto ord = w.order();
    assert(ord.size() == 4);
    assert(isValidOrder(w, ord));

    std::cout << "[ok] order: ";
    for (int id : ord) std::cout << w.task(id).name << " ";
    std::cout << "\n";
}

void testCycleDetection() {
    Workflow w;
    int x = w.addTask("x");
    int y = w.addTask("y");
    int z = w.addTask("z");
    w.addDependency(y, x);
    w.addDependency(z, y);
    w.addDependency(x, z);  // closes the loop

    bool threw = false;
    try {
        w.order();
    } catch (const CycleError&) {
        threw = true;
    }
    assert(threw);
    std::cout << "[ok] cycle detection\n";
}

void testDeepCopy() {
    Workflow original;
    int a = original.addTask("a");
    int b = original.addTask("b");
    original.addDependency(b, a);

    Workflow copy = original.clone();  // deep copy

    // The copy starts identical.
    assert(copy.taskCount() == 2);
    assert(copy.task(a).name == "a");
    assert(copy.dependencies(b).size() == 1);

    // Distinct Task storage: addresses must differ between the two graphs.
    assert(&original.task(a) != &copy.task(a));

    // Mutating the copy must not affect the original.
    int c = copy.addTask("c");
    copy.addDependency(c, b);
    assert(copy.taskCount() == 3);
    assert(original.taskCount() == 2);
    assert(!original.hasTask(c));

    // Mutating the original must not affect the copy.
    original.addDependency(a, b);
    assert(original.dependencies(a).size() == 1);
    assert(copy.dependencies(a).empty());

    std::cout << "[ok] deep copy independence\n";
}

}  // namespace

int main() {
    testAddTaskAndDependency();
    testOrder();
    testCycleDetection();
    testDeepCopy();

    // Small end-to-end demo.
    Workflow build;
    int src = build.addTask("fetch-source");
    int deps = build.addTask("install-deps");
    int comp = build.addTask("compile");
    int unit = build.addTask("unit-tests");
    int pkg = build.addTask("package");
    build.addDependency(comp, src);
    build.addDependency(comp, deps);
    build.addDependency(unit, comp);
    build.addDependency(pkg, unit);

    std::cout << "\nExecution plan:\n";
    int step = 1;
    for (int id : build.order()) {
        std::cout << "  " << step++ << ". " << build.task(id).name << "\n";
    }

    std::cout << "\nAll tests passed.\n";
    return 0;
}
