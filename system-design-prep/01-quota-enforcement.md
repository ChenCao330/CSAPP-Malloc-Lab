# Quota Enforcement System（配额执行 / 存储配额）

## 题目
设计一个被多个后端服务高频调用的配额系统：
- API quota（限流型，每窗口 N 次）或 storage quota（总量型，如共享 100GB）。
- 例：用户 100GB 总配额，Drive 用 30GB、Photo 用 20GB，跨服务共享，**防止超额**。
- 强调**高并发、低延迟**。

## 题眼：先理清 NFR（这是常见翻车点）
面试官强调"多服务、很多 request" = 优先 **高并发 + 低延迟**，而不是无脑追求强一致。

| 优先级 | NFR | 理由 |
|---|---|---|
| P0 | 低延迟 / 高吞吐 | 在所有上游 hot path 上，它慢全慢 |
| P0 | 高可用 + 降级 | 挂了不能拖垮所有业务 |
| P1 | 正确性：有界最终一致 | 允许短暂小幅超额，但要可 bound、可用于计费 |
| P1 | 计费数据 durable & 最终精确 | 不能丢 |

**核心认知**：Quota 是"近似限流 + 异步精确计量"，不是银行账本。
**enforcement 路径要快且近似，billing/accounting 路径才需要精确** → 两条路径解耦。

## 限流型 vs 总量型的关键区别
- **API quota（限流型）**：窗口计数，只增、到期重置。危险方向是 over-count，可接受近似。
- **Storage quota（总量型）**：可增可减（删文件释放），是"余额"。危险方向是**超卖**，所以更偏强一致；代价不是超额而是 **under-utilization**（额度被 lease 锁着没用）。

## 高并发架构

### 方案 A：本地 lease + 异步对账（最高并发）
```
Service 实例 ── 本地 headroom lease（持有一批额度）── 本地原子扣减，0 网络
                    │ 快用完才向中央批发
                    ▼
            中央 Quota Service（按 user 分片）
                    │
                    ▼
            Usage Store（分片）── 异步 ── Kafka ── Billing/对账
```
- enforcement 在本地内存做，sub-ms、高吞吐。
- 中央只"批发额度"，QPS = 总QPS / lease 大小。

### 方案 B：分片计数器（Redis）
- key 按 `quota:{user}:{shard}` 分片，避免单 key 热点。
- 单 shard 内用 **Redis Lua 原子 check-and-incr**（单线程原子，天然无需分布式锁）。

### 高并发必答点
1. **不要分布式锁**：用原子操作 / Lua / 本地 lease。
2. **读写分离**：enforcement（热）vs billing（冷）。
3. **靠近上限时缩小 lease 粒度**：远端大块批发（高并发），逼近上限切中央强一致（不超卖、不浪费）。
4. **降级**：存储 fail-closed（超卖=真实成本）；限流可 fail-open。

## 一致性 & 计费（高频追问）

### 拆成两个独立问题
| | Enforcement | Billing |
|---|---|---|
| 一致性 | 有界最终一致 | 最终精确 |
| 依据 | Redis 近似计数 / 本地 lease | 独立 usage event log |

**"超额那部分怎么收钱？"** → 计费不依赖最终一致的限流计数器，而依赖**独立、完整、幂等的 usage event log**。超出的也有 event，照样精确入账。eventual consistency 只影响"何时拦住"，不影响"算多少账"。

处理超额三选项：
1. **软配额 + 实际用量计费**（云厂商主流）：超额照实收。
2. **平台吸收**：误差上界 `max_overshoot = lease_size × num_instances`，小额不收。
3. **硬配额临界切强一致**：99% 走快路径，临界请求走中央原子扣减。

## 分布式事务视角（这题的另一主线：TCC）

文件上传/操作和配额更新在不同服务，且操作可能 long-running → **分布式事务**。

- **不用 2PC**：prepare 持锁直到 commit，上传 30 分钟就锁 30 分钟 → 其他请求被 block。
- **用 TCC（Try-Confirm-Cancel）**：把"长事务的占用"从 DB 锁降级成业务状态。

| TCC | 配额动作 |
|---|---|
| Try | `Reserve(bytes)` 预扣，available→reserved（短事务） |
| Confirm | `Commit` 落实，reserved→committed |
| Cancel | `Release` 回滚，reserved→available |

**TCC 优于 Saga 的理由：隔离性**。Try 把额度冻结到 reserved，对其他请求不可见 → 天然防止并发超卖。Saga 无隔离，中间态可见，严格不超额场景有风险。

### TCC 状态机
```
[INIT] --Reserve--> [RESERVED] --Confirm--> [COMMITTED](终态)
                        │ --Cancel/TTL--> [CANCELLED](终态)
不变式: available + reserved + committed = limit  (恒成立 → 不超卖)
```

### TCC 三大失败处理（面试爱考）
1. **空回滚（empty rollback）**：Cancel 先到（Reserve 丢了）→ 写 CANCELLED 标记，不报错。
2. **悬挂（hanging）**：迟到的 Reserve 撞上已 CANCELLED → 拒绝，不创建预留（防孤儿泄漏）。
3. **幂等**：Try/Confirm/Cancel 按 txn_id 去重，重复 no-op。

### timeout 处理（核心）
**timeout ≠ failure，是"状态未知"**：
- **Try 超时**：状态未知（可能已预留）→ 同 txn_id 幂等重试；放弃时防御性发 Cancel。
- **Confirm/Cancel 超时**：意图已定 → 幂等重试到成功（走 outbox）。

### 协调者是谁
- **协调者 = Quota Client（调用方服务里的 SDK）**——只有它知道上传结果，才能决定 Confirm/Cancel。
- **参与者 = 中央 Quota Service**——被动执行，拥有配额资源、按 user 分片防超卖。
- **恢复两层**：Client 持久化意图主动续驱（能 Confirm）；中央用预留 TTL 兜底（只能 Cancel 孤儿）。

## Quota Client SDK 内部有 TCC 吗
- **协调逻辑**：Client 一定有（它是 orchestrator）。
- **资源操作**：默认在中央；用 lease 时 Client 还成为"本地资源管理器"，对 headroom 跑**本地 TCC**。
- 于是分两层：细粒度本地 TCC（每次上传，0 网络）+ 粗粒度中央 TCC（申请/归还 headroom）。

## 扇出查询（Fanout）只用于对账，不用于热路径
- 各服务私有 Metadata DB 才是真相（`SUM(size)`），但实时扇出查询会打垮下游、延迟爆炸。
- 正确：**Quota Service 增量维护预聚合 committed**（热路径读）；**后台 Reconciler 周期扇出查询重算真值、修正漂移**（对账）。

## 数据模型
```
quota_config: { user_id, limit }            # 配置，读多写少，全缓存
account_usage: { user_id, committed, reserved, version }  # 权威，CAS
service_usage: { user_id, service, committed }            # breakdown
usage_event:  { event_id, user, service, delta, type, ts } # append-only → 计费
```

## 一句话总结
把高并发的近似 enforcement 和精确的异步 accounting 解耦：热路径靠本地 lease + 分片原子操作做到高 QPS/低延迟；正确性用有界最终一致 + 独立 event log + 对账保证；跨服务一致用 **TCC 补偿事务**（隔离性防超卖、避免 2PC 长锁）；故障 fail-closed 优先正确性。
