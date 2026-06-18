# 高并发基础设施类 System Design 复盘

这套笔记整理了一组"被很多服务高频调用的基础设施型"系统设计题，以及它们共享的核心思维模式。适合面试前快速过一遍。

## 题目索引

| # | 题目 | 文件 | 核心考点 |
|---|---|---|---|
| 1 | Quota Enforcement / 存储配额 | [01-quota-enforcement.md](01-quota-enforcement.md) | 高并发 vs 一致性、TCC 补偿事务、lease、计费 |
| 2 | Distributed Rate Limiter | [02-rate-limiter.md](02-rate-limiter.md) | Token Bucket、Redis 原子、分片、fail-closed |
| 3 | Multi-tenant Logging / 审计 | [03-logging-system.md](03-logging-system.md) | 数据分类、非阻塞采集、多租户隔离 |
| 4 | Dedup Storage / De-dup Proxy | [04-dedup-storage.md](04-dedup-storage.md) | 内容寻址、CDC、引用计数、orphan GC、安全 |
| 5 | Distributed Job Scheduler | [05-job-scheduler.md](05-job-scheduler.md) | cron 调度、CAS 认领、SQS、长任务、可靠性 |
| - | 通用概念速查 | [06-concepts-cheatsheet.md](06-concepts-cheatsheet.md) | 分片/分区、leader/分片、CAS/lease、SDK/agent… |

## 贯穿所有题的核心思维模式

### 1. 先把"数据/路径"按需求分类，再分管线分存储
几乎每道题的第一步都是识别出"两类性质不同的东西"，然后解耦：

| 题目 | 解耦 A（快/近似/高并发） | 解耦 B（准/精确/兜底） |
|---|---|---|
| Quota | enforcement 限流（最终一致） | accounting 计费（精确，event log） |
| Rate Limiter | 限流判断（最终一致） | （无需精确账） |
| Logging | 性能指标（可采样聚合） | 审计日志（不丢、合规） |
| Dedup | refcount 引用计数（近似） | mark-and-sweep 对账（真相） |
| Scheduler | 执行流水（最终一致） | 调度决策（强一致认领） |

> 口诀：**控制面强一致、数据面最终一致；快路径近似、慢路径对账兜底。**

### 2. 一致性取舍的方向，因题而异（最容易答错）
- **Rate Limiter**：可以最终一致、放过几个无所谓 → 优先高并发/低延迟。
- **Quota（存储/计费）**：必须不超卖、关钱 → 强一致防超卖（但用 TCC 避免长锁，仍保并发）。
- **判断第一步**：这题"算错/超量"的代价是什么？无所谓 → 近似；关钱/超卖/数据丢失 → 强一致或保守。

### 3. "快路径近似 + 后台对账兜底" pattern
反复出现：
- Quota：lease 本地扣 + reconciliation 重算。
- Dedup：refcount + mark-and-sweep。
- Scheduler：内存 timing wheel + DB 真相。
- Logging：实时聚合 + event log 重放。

### 4. 并发原语怎么选
- **瞬时抢占 → CAS（乐观锁，无需 TTL）**。
- **持有一段时间 → lease（分布式锁 + TTL，崩了自动释放）**。
- **要单一决策者且单机够 → leader election**；**单机扛不住要扩展 → sharding**。

### 5. 故障降级方向由"代价"决定
- 超卖/数据损坏代价高（存储配额、限流防雪崩）→ **fail-closed**。
- 可用性 > 短暂失控（软保护）→ **fail-open**。

详见各题文件与 [概念速查](06-concepts-cheatsheet.md)。
