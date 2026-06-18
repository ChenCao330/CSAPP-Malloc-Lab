# Distributed Job Scheduler（分布式任务调度器）

## 题目
cron 风格周期任务；worker 容量近乎无限（弹性）；`pause(job_id)`（停新 run，已运行的跑完）/ `resume(job_id)`（恢复未来调度）。覆盖 API、数据模型、调度逻辑、执行流、崩溃/多实例可靠性。

## 两条主线
1. **两层解耦**：Job 定义 vs Execution 运行；调度 vs 执行。
2. **控制面强一致（调度决策）、数据面最终一致（执行流水）**。

## 澄清要点
- 执行语义：默认 **at-least-once + 幂等 = effectively-once**（真 exactly-once 做不到）。
- misfire（错过补不补）：可配置，默认补最近一次。
- 规模：决定 leader（小）还是分片（大）。

## API
```
POST /v1/jobs {name, cron, timezone, payload, target, retry_policy,
               misfire_policy, idempotent} -> {job_id, next_run_time}
GET/PUT/DELETE /v1/jobs/{job_id}
POST /v1/jobs/{job_id}/pause      # 停新run, 不影响在跑的
POST /v1/jobs/{job_id}/resume     # 恢复未来调度
GET  /v1/jobs/{job_id}/executions
```

## 数据模型（两表分离是关键）
```
jobs (定义, 读多写少):
  job_id(PK) | cron | timezone | payload | target
  status: ACTIVE|PAUSED          ← pause/resume 改这个
  next_run_time(索引)            ← 调度核心
  shard_id=hash(job_id) | version(CAS) | retry_policy | misfire_policy | idempotent

executions (运行, 海量):
  execution_id(PK)=hash(job_id+scheduled_time)  ← 确定性幂等键!
  job_id | scheduled_time | status(PENDING/RUNNING/SUCCESS/FAILED)
  worker_id | attempt | lease_expiry
```
- Job/Execution 分离 → pause 只影响"未来要不要建新 run"，不影响在跑的 execution。
- execution_id 确定性 + 唯一约束 → 多调度器不重复执行。

## 架构（调度面 vs 执行面分离）
```
API → jobs表
Scheduler Cluster(按 shard 分片) 轮询到点 job → CAS认领 → 建execution → 入SQS → 推进next_run
  → SQS(可见性超时削峰) → Worker Pool(无限弹性) → 回写 executions
```

## Deep Dives（完整地图）

### DD1. 高效找到点的 job
| 方案 | 做法 |
|---|---|
| A 索引轮询 | next_run_time 索引，每秒查（基线） |
| B 时间分桶 | 按分钟桶，只扫当前桶 |
| C 内存 timing wheel | 预加载未来窗口进内存优先队列，DB 兜底（最低延迟） |
> DB 永远是真相，内存只是加速；崩溃从 DB 重载。

### DD2. 多调度器不重复（三重防线）
1. **分片**：hash(job_id)，同一 job 一个实例负责。
2. **CAS 认领**：`UPDATE jobs SET next_run=下次 WHERE job_id=X AND version=N`，认领+推进同一原子操作，赢者影响 1 行、输者 0 行放弃。
3. **execution_id 唯一约束**：兜底，重复插入失败。

### DD3. 崩溃恢复不漏跑
- 调度器无状态，状态全在 DB。
- 崩溃实例的 shard 由 **etcd/ZooKeeper 重分配**（lease + TTL：实例崩 lease 过期自动重分配）。
- 新实例扫积压的到点任务，按 misfire_policy 处理。

### DD4. 执行可靠性（SQS）
- **生命周期**：Send→Receive（进 in-flight 隐身 + visibility timeout）→Process→Delete(ack)。
- worker 崩没 Delete → 超时复活 → 重投（at-least-once，不漏）。
- 长任务 `ChangeMessageVisibility` 续租防误复活；毒消息超 maxReceiveCount 进 **DLQ**。
- Standard（高吞吐扛惊群）+ execution_id 幂等 = effectively-once。
- 拉取≠删除；ack 只在成功后；真 exactly-once 做不到。

### DD5. 超长任务（几小时/天）
矛盾：分不清"还在跑"还是"崩了"。
1. **心跳续租**：活着就续 lease，崩了停续很快被检测重投。
2. **异步解耦（最关键）**：worker 只**启动**到长跑后端（K8s Job / AWS Batch / Step Functions / Temporal），转异步追踪状态，不阻塞 worker。
3. **防重叠**：allow_overlap=false 时派发前查有无 RUNNING（per-job 锁/状态互斥）。
4. **检查点 + 幂等**：重跑从断点恢复。
5. **最大时限**：超时强杀防僵尸。
6. **长短任务队列/worker 池隔离**。

### DD6. pause / resume 语义
- 只改 `jobs.status='PAUSED'` → 调度器轮询 `status='ACTIVE'` 过滤掉 → 不建新 run。
- 在跑的 execution 不读 job.status → 自然跑完，完成时只更新 **executions.status**（结果回写），不碰 job.status、不触发下一次。
- resume：status='ACTIVE' + 重算 next_run；错过的按 misfire（默认不补）。
- 关键：**两个 status 解耦**——job.status 管未来调度，execution.status 管这次结果。

### DD7. Task Storage
| | jobs（控制状态） | executions（运行流水） |
|---|---|---|
| 选型 | 关系型 DB | Cassandra/DynamoDB |
| 理由 | next_run 索引范围查 + 强一致 CAS | 高写吞吐 + 按 job_id 分区时序 + TTL |
| 一致性 | 强一致 | 最终一致 |
- executions 需**冷热分层**（无限增长 + 新热旧冷 + 保留）：热(近期可查)/温(对象存储)/冷(Glacier)。

### DD8. 整点惊群（thundering herd）
cron 爱设整点 → 海量任务同一秒触发。
- **jitter**（触发加随机偏移，摊平尖峰）+ **队列削峰**（蓄水池，进快出稳）+ **分桶打散** + **worker 弹性扩**。

### DD9. 并发原语怎么选
| 原语 | 用在哪 | TTL |
|---|---|---|
| CAS 乐观锁 | job 认领、推进 next_run | ❌ 瞬时无持有 |
| Lease（锁+TTL） | worker 持执行权、防重叠 | ✅ 持有期会崩 |
| Leader election | 小规模单 leader / shard 归属 | ✅ |
| Sharding | 大规模扩展 | — |
> 瞬时用 CAS（无 TTL）；持有用 lease（必须 TTL，崩了自动释放）。

### DD10. 分布式锁 + TTL 出现的地方
| 位置 | 形式 | 为什么要 TTL |
|---|---|---|
| worker 执行 | SQS 可见性超时 / execution lease | 崩了自动重投 |
| shard 归属/leader | etcd lease / ZK ephemeral node | 实例崩了重分配/选新 |
| 防重叠 | per-job 锁 | 执行崩了锁自动释放 |
> 分布式锁几乎都要 TTL，本质=崩了自动释放。

## 一句话总结
Job/Execution 解耦 + 调度/执行解耦；调度器无状态分片，CAS 认领 + execution_id 唯一约束防重复；shard 重分配（lease+TTL）+ 到点扫描补跑防漏；SQS（可见性超时 + DLQ）+ 幂等做 effectively-once；长任务异步解耦到长跑后端 + 心跳续租 + 检查点；存储分 jobs(关系型强一致)/executions(KV + 冷热分层)；整点惊群用 jitter + 队列削峰。
