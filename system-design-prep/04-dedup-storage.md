# Dedup Storage Service / De-duplicating Proxy

## 题目变体
1. **基于 S3 的去重存储服务**：微服务、校对、metadata、跨组去重、delete 各情况、orphan、超大文件。
2. **De-dup Proxy**：`client → 去重代理 → S3`，对 client 透明（S3 兼容接口）。

## 定调：去重 = 内容寻址 + 引用计数
用内容哈希做 key，相同内容只存一份，多个逻辑文件通过引用指向同一份物理数据。所有难点（校对、删、GC）都源于"多引用共享一份数据"。

## 内容寻址存储（CAS, Content-Addressed Storage）
chunk 的 `SHA-256` 一身四职：
- **身份**（内容相同→哈希相同）
- **去重 key**（查哈希判重）
- **存储地址**（`s3://bucket/blobs/{hash}`）
- **校验和**（下载重算对比）

好处：去重天然成立、数据不可变（改内容=新哈希=新地址）、自校验、S3 key 哈希前缀均匀无热点。
注意：服务端必须**自己重算哈希**（不信 client）；碰撞实践中忽略。

## CDC（Content-Defined Chunking 内容定义分块）
**为什么不用定长分块**：插入 1 字节，固定位置的刀和内容错位 → 后面每块哈希全变 → 去重失效（boundary shift）。

**CDC**：用 **rolling hash（Rabin fingerprint）**滑动窗口扫文件，在"内容出现特征处"（`hash & mask == 0`）切块。边界跟着内容走 → 插入只影响局部块，其余自动重新对齐、仍命中去重。
- 配 min/max chunk size 防过大过小；平均块大小权衡"去重粒度 vs 元数据开销"。
- Dropbox/rsync/restic 都用 CDC。

## 超大文件
- CDC 分块 + 每块算哈希 + 逐块查重（命中跳过只加 refcount）。
- 并行上传、S3 Multipart；**断点续传 = 已传 chunk 命中去重的副产品**。
- 下载：读 manifest 有序哈希 → 并行取 chunk → 校验 → 流式拼装。

## 校对 / 完整性
1. **上传校验（防 poisoning）**：服务端重算哈希 == 声称值才入库。
   - "客户端为什么撒谎"：恶意客户端**哈希投毒**——抢先用受害者文件的哈希占住 key 存入恶意/垃圾内容，受害者上传真文件被"秒认"去重，下载到攻击者内容（数据污染/投放恶意软件）。也可能是 bug/传输损坏。→ **don't trust the client**。
2. **读取校验（端到端）**：下载重算哈希对比 manifest。
3. **后台 scrubbing**：周期重读 S3 重算哈希，发现并修复 bit rot。

## 跨租户去重 + 安全（高频追问）
跨租户去重省存储最多，但有**存在性侧信道（existence oracle）**：
- 若"client 报哈希、命中秒回免传"，攻击者靠"秒回 vs 要传"探测他人是否存过某文件，甚至暴力猜低熵内容。
- **解法**：① 服务端去重、client 总是上传（消除时间差）；② **Proof of Ownership**（随机挑字节让 client 回答，证明真拥有）；③ 高敏感数据限制在租户内去重。
- 取舍：**存储成本 vs 隐私**。代理层尤其要小心（横跨所有 client）。

### 上传协议（传哈希还是传内容）
| 方案 | 传什么 | 省什么 | 风险 |
|---|---|---|---|
| A 服务端去重 | 总传内容 | 省存储 | 安全，不省带宽 |
| B hash-first | 先传哈希，命中免传 | 省带宽 | 存在性侧信道 + 投毒 |
| C B + PoW | 哈希 + 所有权证明 | 省带宽 | 较安全 |
> 无论哪种，传了内容服务端都要重算哈希；哈希很小不是成本，关键是要不要传内容。

## Delete 各情况
- 删文件 = 删逻辑元数据 + 对 manifest 每个 chunk `refcount -= 1`。
- refcount > 0：不动 S3；refcount → 0：标记 orphan（不立即删）。
- 软删/回收站（30 天）、合规硬删（crypto-shredding 或敏感数据不参与跨用户去重）。

## Orphan GC（全题最难，核心 race）
**致命 race**：dedup 上传命中某 chunk 时，GC 正在删它 → manifest 指向已删 blob → 数据丢失。

**解法三件套**：
1. **原子计数**（防 lost update）。
2. **宽限期 + 两阶段删除**：refcount→0 只标记 orphan+时间戳；GC 只删"已超宽限期且仍 refcount=0"的；dedup 命中 orphan 则**复活**（清标记 +refcount）。
3. **引用前确认 blob 存在**：命中时校验 S3 还在，否则当未命中重传。

**兜底**：refcount 会漂移（崩溃/并发）→ 不能只信它。
- **mark-and-sweep**：扫所有 manifest 得**真实引用集合**（真相），删不在集合里的 chunk，并修正 refcount。
- 这是 quota 题 "lease + 对账" 的同款 pattern。
- mark-and-sweep 自身并发：用 **watermark**，只回收 sweep 开始前就已 orphan 的，之后新建的不碰。

**GC 黄金原则**：**宁漏删勿误删**（误删=数据丢失不可接受，漏删=多占存储可接受），所有决策偏保守。

## De-dup Proxy 特有设计点
- **S3 兼容接口**：client 用标准 SDK 改 endpoint，零侵入透明。
- **无状态代理**：状态全在 Metadata DB + S3，水平扩展。
- **流式处理**：5GB 文件不进内存——边收边分块边去重边推 S3，内存恒定（~一个 chunk）。下载边取边校验边吐。
- **关键路径可用性**：Metadata DB 要比代理更高可用（下载没 manifest 无法还原）；配 chunk 缓存压尾延迟（代理把"简单 GET"变成"查 manifest + 取 N chunk + 拼装"）。

## 数据模型
```
object_metadata: bucket/key → { manifest:[hashes], size, etag, version }
chunk_metadata:  hash → { s3_location, size, refcount }
```
选 DynamoDB/Cassandra；object 按 key 分片、chunk 按 hash 分片。

## 一句话总结
内容寻址（哈希=key=地址=校验和）+ CDC 分块（抗插入删除）+ manifest 引用 + refcount。校对靠自校验 + 服务端重算防投毒 + scrubbing。跨租户去重防存在性侧信道（服务端去重/PoW/限范围）。删除=减引用；orphan 用 refcount 快路径 + 宽限期防 race + mark-and-sweep 兜底，GC 保守。代理版强调透明 S3 接口、无状态、流式、关键路径可用性。
