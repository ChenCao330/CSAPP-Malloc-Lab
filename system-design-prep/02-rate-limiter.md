# Distributed Rate Limiter（分布式限流器）

> 基于 hellointerview 框架整理。社交平台 API 请求级限流。

## 需求
**Functional**
1. 按 user ID / IP / API key 识别客户端，套用规则。
2. 基于可配置规则限流（如 100 req/min/user），多层规则取最严格。
3. 超限返回 **HTTP 429** + headers（remaining、reset）。

**Non-Functional**
1. 低延迟（< 10ms 检查开销）。
2. 高可用，**可接受最终一致**（节点间略有延迟无妨）。
3. 1M req/s，100M DAU。

**关键取舍**：限流是为保护后端，不是记账 → **主动用一致性换低延迟和可用性**，不做跨节点强一致。

## 核心实体 & 接口
- Rule（策略）、Client（被限主体）、Request（请求）。
```
isRequestAllowed(clientId, ruleId) -> { passes, remaining, resetTime }
```

## 限流器放哪
| 方案 | 评价 |
|---|---|
| In-process（进程内本地计数） | ❌ 每台只看局部流量，全局不准 |
| Dedicated Service（独立服务） | ⚠️ 全局准，但每请求多一次 RPC |
| **API Gateway / 边缘** | ✅ 选这个，超限直接 429 不进后端，像门口保安 |

代价：Gateway 只能看 HTTP 信息（header/IP/token）；premium 等级编码进 JWT 解决。

## 算法选择
| 算法 | 优点 | 缺点 |
|---|---|---|
| Fixed Window | 最简单 | 边界突刺（12:00:59 + 12:01:00 = 2秒200个） |
| Sliding Window Log | 精确 | 内存爆炸（存每个时间戳） |
| Sliding Window Counter | 内存小、较准 | 近似 |
| **Token Bucket** | 处理持续速率 + 突发，状态小 | 调参 |

**选 Token Bucket**：每 client 存 `(tokens, last_refill_time)`，桶容量管突发、填充率管速率。Stripe 在用。

## 存储 & 原子性
- 状态存 **Redis**（不能存 Gateway 本地，否则各 Gateway 各看一部分）。
- 流程：HMGET 读 → 算补充 token → 更新 → 决定。
- **race condition**：`MULTI/EXEC` 里 HMGET（读）在事务外 → 两请求读到同值都放行。
- **解法：Redis Lua 脚本**——把 read-modify-write 整个塞进一个原子操作。
  > Pattern：解决竞争 = 把原子边界扩大到覆盖整个读-改-写。

## 429 响应
- **fail fast**，不排队（队列吃内存、用户重试、延迟不可控）。
- headers：`X-RateLimit-Limit/Remaining/Reset`、`Retry-After`。

## Deep Dives

### 1. 扩到 1M req/s
- 单 Redis ~50k-100k 检查/s → 需分片。
- **一致性哈希**按 client（user/IP/key）分片，**同一 client 永远同一 shard**（否则状态被劈开）。
- 生产用 **Redis Cluster**（16384 hash slot 自动路由），~10 shard 扛 1M。

### 2. 高可用 / fail-open vs fail-closed
- **fail-open**：保可用，但失去保护；Redis 因高负载挂时 fail-open 会把全部流量灌后端 → 级联雪崩。
- **fail-closed**：拒绝所有，API 基本下线，但防雪崩。
- **社交平台选 fail-closed**：限流失效常和流量高峰耦合，宁可短暂拒绝也不级联崩盘。金融同理。
- 预防 > 选择故障模式：**Redis master-replica + 自动 failover**。

### 3. 降低延迟
- **连接池**（最重要，省 TCP 握手 20-50ms）。
- **地理分布**（多 region，可接受跨 region 最终一致）。
- 本地缓存有风险（stale 误判）；Lua/pipeline 批量；通常前两个够。

### 4. 热点 key（viral）
- **合法高流量**：客户端限流、请求批处理、premium 层。
- **滥用**：自动封禁（触限多次加黑名单）、DDoS 防护（Cloudflare/Shield）。
- IP 限流设更高阈值（NAT/公共 WiFi 共享 IP）。

### 5. 动态规则配置
- **Poll-based**（轮询 DB，30s 延迟）：简单，覆盖大多数。
- **Push-based**（ZooKeeper / Redis pub-sub）：秒级生效，复杂。
- 默认 poll + 紧急降额用 push。

## 一句话总结
限流器放 API Gateway 边缘；Token Bucket + Redis（Lua 原子消除 race）；Redis Cluster 按 client 分片扛 1M；社交场景 fail-closed + master-replica failover；连接池 + 地理分布降延迟；热点区分合法/滥用；配置 poll 为主 push 应急。核心取舍：**最终一致换低延迟和可用性**。

## ⚠️ 和 Quota 题的关键区别
| | Rate Limiter | Quota（存储） |
|---|---|---|
| 一致性 | **最终一致换延迟**（限流只是保护） | **强一致防超卖**（关计费） |
| 机制 | Token Bucket + Redis Lua | TCC 预留 + 分片单用户串行 |

**最大区别**：rate limiter 放过几个无所谓；quota 必须不超卖。这两类题"一致性取舍方向相反"，面试第一步就要判断对。
