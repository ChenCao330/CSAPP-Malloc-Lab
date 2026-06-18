# Multi-tenant Logging / 审计系统

## 题目
云服务多租户（customer → user）。为每次 DB 操作记录日志：谁（customer/user）、操作类型（SELECT/INSERT）、访问哪些表、成功/失败、性能（延迟/计数）。要可查询、聚合、长期保留。

## 题眼：把数据分成两类（最重要的判断）
| | 审计日志（Audit Log） | 性能指标（Metrics） |
|---|---|---|
| 内容 | 谁、什么操作、哪张表、成功失败、时间 | 延迟、请求数、错误率 |
| 要求 | **不能丢**、可查单条、长期保留、合规 | 高吞吐、**可采样/聚合**、看趋势 |
| 存储 | 可搜索结构化存储 + 冷归档 | 时序 DB（TSDB） |

> 两类需求完全不同 → 分两条管线、两种存储，共享采集层。混在一起两边都满足不了。

## 需求
**Functional**：每次操作记一条结构化日志；按 customer/user/table/时间查；聚合指标；保留与清理。
**Non-Functional**：P0 对主服务**零阻塞**、审计**不丢**、**多租户隔离**；P1 高吞吐、可查可聚合、成本可控。

## 容量估算
- 1000 customers × 1000 users = 1M users，峰值 100k ops/s。
- 每条 ~500B → 50MB/s ≈ 4.3TB/天，1 年 ~1.5PB → **必须分层存储**；指标要**预聚合**。

## 日志 Schema
```json
{ "log_id":"uuid", "timestamp":"...", "customer_id":"...", "user_id":"...",
  "operation":"SELECT", "tables":["orders","users"], "status":"SUCCESS",
  "error_code":null, "latency_ms":23, "rows_affected":150, "request_id":"..." }
```
- `customer_id` = 多租户分区/隔离键。
- 埋点放在 **DB 访问层 / interceptor**（天然知道 user 上下文、SQL、结果、耗时）。

## 架构
```
应用(DB拦截层产生日志)
  → 非阻塞 fire-and-forget → 本地有界 ring buffer + 批量异步
  → 本地 agent/sidecar(落盘防丢)
  → Kafka(削峰/解耦, 按 customer_id 分区)
       ├─ 审计流 → Audit Consumer(幂等写) → 热ES / 温Parquet / 冷Glacier
       └─ 指标流 → Aggregator(分钟/表/op rollup) → TSDB/ClickHouse
  → Query API(强制 customer 隔离) → Dashboard
```
为什么要 Kafka：削峰解耦（ES 慢不反压应用）、持久化防丢、一份数据多消费。

## Deep Dives

### 1. 不拖慢主服务
- 业务线程只把日志塞**本地有界 ring buffer**（O(1)），后台批量发。
- buffer 满了**按类别取舍**：审计 → 落本地磁盘 WAL 兜底（极端才有限背压）；指标 → 直接丢/降采样。
- 正常零阻塞，极端故障在"丢审计 vs 短暂背压"间选背压（合规优先，可配置）。

### 2. 审计不丢（端到端）
- SDK 落盘 WAL（崩溃补发）+ Kafka 副本 at-least-once + 消费端按 log_id **幂等去重** = effectively-once。

### 3. 多租户隔离（特色）
- **数据隔离**：所有存储按 customer_id 分区/分索引（ES routing / 独立 index）。
- **访问控制**：查询 API **服务端强制注入 customer_id 过滤**，绝不信任客户端传的值。
- **性能隔离（noisy neighbor）**：Kafka 按 customer 分区、单租户限流；大客户拆多分区或物理隔离（独立集群）。

### 4. 存储分层（成本）
- 热（几天）：OpenSearch/ES 检索；温（几月）：Parquet@对象存储 + Athena；冷（年，合规）：Glacier。
- 生命周期策略自动迁移 + 到期删。指标单独 TSDB/ClickHouse 预聚合。

### 5. 合规
- **GDPR 删除（被遗忘权）vs 审计不可变**：用 **crypto-shredding**——每用户专属密钥加密，删除=销毁密钥使密文不可解，保持存储 append-only。
- **防篡改**：WORM 存储（object lock）+ 哈希链/Merkle。

### 6. p99 延迟怎么算
- 不存每条排序，用**近似分位数算法**（t-digest / HdrHistogram）按维度维护直方图。

## 一句话总结
审计（完整/不丢/合规/可查/长期）和指标（高吞吐/可聚合/近似）拆两条管线两种存储；采集对主服务零阻塞（本地 buffer + 磁盘 WAL + Kafka，满时按类别取舍）；审计 at-least-once + 幂等去重；多租户 customer_id 分区 + 服务端强制过滤 + noisy-neighbor 隔离；存储热/温/冷分层；合规 crypto-shredding + WORM。
