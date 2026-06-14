# Workflow（面试版 · Python）

用一个有向无环图建模 workflow：节点是 **task**，边是 **dependency**。

| 操作          | 方法                                  | 说明                                  |
| ------------- | ------------------------------------- | ------------------------------------- |
| 添加任务      | `add_task(name)`                      | 名字即 id，重复会报错。               |
| 添加依赖      | `add_dependency(task, depends_on)`    | `task` 依赖 `depends_on`，后者先执行。 |
| 排序          | `order()`                             | 拓扑排序（Kahn），有环抛异常。        |
| 深拷贝        | `copy()`                              | 手写深拷贝（新建 dict/set），与原对象完全独立。 |

## 运行

```bash
python3 workflow.py
```
