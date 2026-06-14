"""面试版：Workflow（任务 + 依赖），支持 add_task / add_dependency / order / 深拷贝。"""

from collections import deque


class Workflow:
    def __init__(self):
        self.tasks = {}   # name -> task data（这里用 name 当 id）
        self.deps = {}    # name -> set(前置任务)，前置必须先执行

    def add_task(self, name):
        if name in self.tasks:
            raise ValueError(f"task already exists: {name}")
        self.tasks[name] = name
        self.deps[name] = set()

    def add_dependency(self, task, depends_on):
        # task 依赖 depends_on：depends_on 必须先执行
        if task not in self.tasks or depends_on not in self.tasks:
            raise ValueError("unknown task")
        if task == depends_on:
            raise ValueError("task can't depend on itself")
        self.deps[task].add(depends_on)

    def order(self):
        # 拓扑排序（Kahn）：入度 = 前置数量
        indeg = {t: len(self.deps[t]) for t in self.tasks}
        q = deque(sorted(t for t, d in indeg.items() if d == 0))
        res = []
        while q:
            t = q.popleft()
            res.append(t)
            for nxt in self.tasks:                 # 找出依赖 t 的任务
                if t in self.deps[nxt]:
                    indeg[nxt] -= 1
                    if indeg[nxt] == 0:
                        q.append(nxt)
        if len(res) != len(self.tasks):
            raise ValueError("cycle detected")
        return res

    def copy(self):
        # 手写深拷贝：新建对象，逐个复制 tasks 和 deps（set 也要新建）
        new = Workflow()
        new.tasks = dict(self.tasks)
        new.deps = {t: set(prereqs) for t, prereqs in self.deps.items()}
        return new


if __name__ == "__main__":
    w = Workflow()
    for t in ["compile", "test", "lint", "deploy"]:
        w.add_task(t)
    w.add_dependency("test", "compile")
    w.add_dependency("deploy", "test")
    w.add_dependency("deploy", "lint")

    print("order:", w.order())

    w2 = w.copy()                # 深拷贝
    w2.add_task("rollback")
    print("copy order:", w2.order())
    print("original unchanged:", "rollback" not in w.tasks)
