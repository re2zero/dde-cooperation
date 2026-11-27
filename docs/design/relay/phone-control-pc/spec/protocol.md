# 控制协议 v1（205–208）

状态：**B1 评审版**。本文件冻结手机与 PC 之间的控制消息；字段增删、错误码重编号
必须按 [README.md](README.md) 的变更规则升版本。

## 1. 传输与消息框架

| 项 | 冻结值 |
|---|---|
| 通道 | 现有 51598 协同会话（TLS 客户端/服务端） |
| 承载 | `SessionManager::sendRpcRequest` / `sendTunnelMessage`（仅隧道帧） |
| 编码 | UTF-8 JSON 对象，单条 ≤ 16 KiB |
| mask | 205 `APPLY_CONTROL`、206 `APPLY_CONTROL_RESULT`、207 `APPLY_CONTROL_STOP`、208 `APPLY_CONTROL_CANCELED` |
| 关联 | 手机生成 `controlId`（UUIDv4 小写），205–208 全程携带 |
| 协议版本 | 字段 `v`，v1 = 1 |

### 1.1 请求/响应语义

每条控制消息都是一次会话 RPC：

- 接收方在扩展消息回调中**同步**返回一个 JSON 响应（现有 `flag` 语义）；
- 异步结果（206/207/208）是**新的 RPC 请求**，不是上一条请求的响应；
- 发送方不依赖 RPC 层的重试/确认；控制层自己定义超时和幂等（见第 11 节）。

| 消息 | 方向 | 同步响应 |
|---|---|---|
| 205 | 手机 → PC | `{"v":1,"flag":20}`（DO_WAIT）表示已受理；JSON 可解析但字段非法返回 `{"v":1,"flag":22,"error":11}`；JSON 无法解析时由会话层回空响应 |
| 206 | PC → 手机 | `{"v":1,"flag":22}`（DO_DONE），手机忽略其余字段 |
| 207 | 双向 | `{"v":1,"flag":22}` |
| 208 | 双向 | `{"v":1,"flag":22}` |

旧版本收到未知 mask 时回调返回 `false`，会话层回 `mask=DO_SUCCESS` 的空 JSON；
JSON 无法解析时 `SessionWorker` 也会直接回空 JSON。手机把这两种情况都判定为
“PC 不支持控制”（见 8.1）。

### 1.2 通用字段

| 字段 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `v` | int | 是 | 协议版本，当前必须为 `1` |
| `flag` | int | 是 | 沿用 `ApplyFlag`：`ASK_NEEDCONFIRM=10`、`ASK_QUIET=12`、`DO_WAIT=20`、`DO_DONE=22`、`REPLY_ACCEPT=30`、`REPLY_REJECT=32` |
| `controlId` | string | 是 | 36 字符 UUIDv4 小写；205 由手机生成，206–208 原样回传 |
| `nick` | string | 否 | 设备名，≤128 字符，仅用于 UI/日志 |
| `selfIp` | string | 否 | 发送方 IP；PC 校验时必须与会话对端一致，不一致按 `PROTOCOL_ERROR` |
| `selfPort` | int | 否 | 固定 0；保留与 `ApplyMessage` 兼容 |
| `fingerprint` | string | 否 | 发送方的**会话设备指纹**，与 RDP 证书无关；可为空 |
| `tunnel` | bool | 205 必填 | v1 必须为 `true` |

未列出的字段一律忽略；接收方不得因为未知字段拒绝消息。解析必须做存在性与类型检查，
禁止对缺失字段直接取值（现有 `ApplyMessage::from_json` 的 `get()` 风格不能复用）。

## 2. 205 APPLY_CONTROL（手机 → PC）

手机请求把当前投屏切换为控制，或新发起控制。

```json
{
  "v": 1,
  "flag": 10,
  "controlId": "3f0c2a1e-8b7d-4c55-9a3e-7d2f6b1c9a40",
  "nick": "Xiaomi 14",
  "selfIp": "192.168.1.23",
  "selfPort": 0,
  "fingerprint": "",
  "tunnel": true
}
```

| 字段 | 规则 |
|---|---|
| `flag` | 本会话第一次控制用 `10`；PC 已在本会话授权过后用 `12` |
| `tunnel` | 必须 `true`；`false` 由 PC 以 `TUNNEL_UNAVAILABLE` 拒绝 |
| `controlId` | 每次“点击控制”生成一个新值；重传同一次请求时复用 |

PC 的处理顺序（完整状态见 [state-machine.md](state-machine.md)）：

1. JSON 无法解析或为空 → 会话层直接回空响应（回调不会执行），手机按 8.1 处理；
   可解析但字段/`controlId` 非法 → 同步返回 `{"v":1,"flag":22,"error":11}`，不产生 206。
2. `v != 1` → 同步 `DO_WAIT`，随后 206 `UNSUPPORTED`。
3. `tunnel != true` → 206 `TUNNEL_UNAVAILABLE`。
4. 屏幕宽 >2560 或高 >1440 → 206 `RESOLUTION_UNSUPPORTED`。
5. 控制功能被设置关闭 → 206 `DISABLED`。
6. 已有**不同** `controlId` 的控制 → 206 `ALREADY_ACTIVE`（不改动当前控制）。
7. 已有**相同** `controlId` 的控制 → 幂等：重发 206（凭据未过期时），不重复启动。
8. `flag=12` 但本会话未授权 → 按 `flag=10` 处理（仍然弹窗）。
9. 其余情况 → 同步 `DO_WAIT`，进入确认/启动流程。

> 205 的同步响应只表示“已受理”。拒绝、超时、启动失败全部通过 206/208 送达，
> 手机只维护一条结果路径。

## 3. 206 APPLY_CONTROL_RESULT（PC → 手机）

### 3.1 接受

```json
{
  "v": 1,
  "flag": 30,
  "controlId": "3f0c2a1e-8b7d-4c55-9a3e-7d2f6b1c9a40",
  "error": 0,
  "service": "rdp",
  "username": "coo-7f3a1c2e",
  "password": "Wq9_n2Kx4Tb8Lm5Rc1Yd6Hs3Pz0Vj7Fa",
  "certFingerprint": "sha256:9f2c...64位小写hex...",
  "certSubject": "CN=shadow",
  "width": 2560,
  "height": 1440,
  "fps": 30,
  "expiresAt": 1764315945678
}
```

| 字段 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `v` | int | 是 | 1 |
| `flag` | int | 是 | `30` 接受；`32` 拒绝 |
| `controlId` | string | 是 | 与 205 一致 |
| `error` | int | 是 | 0 或第 7 节错误码 |
| `service` | string | 接受时是 | 固定 `"rdp"`；手机用它申请隧道本地端口 |
| `username` | string | 接受时是 | 12 字符，`coo-` + 8 位小写 hex |
| `password` | string | 接受时是 | 32 字符，`[A-Za-z0-9_-]`，一次性 |
| `certFingerprint` | string | 接受时是 | `sha256:` + 64 位小写 hex（DER 证书摘要） |
| `certSubject` | string | 否 | 仅诊断/展示 |
| `width` / `height` | int | 接受时是 | PC 主屏原生像素；手机据此适配画面，不请求服务端缩放 |
| `fps` | int | 否 | 默认 30；仅提示，实际由 shadow 决定 |
| `expiresAt` | int64 | 接受时是 | Unix epoch 毫秒；超过后凭据不可用于新连接 |
| `detail` | string | 否 | 机器可读短原因（≤256），不用于 UI 文案 |

**不包含** `host`、`port`、`shadowPort`：手机只通过本地隧道端口连接，
PC 的 shadow 端口永不出现在会话消息里。

### 3.2 拒绝

```json
{
  "v": 1,
  "flag": 32,
  "controlId": "3f0c2a1e-8b7d-4c55-9a3e-7d2f6b1c9a40",
  "error": 2,
  "detail": "declined"
}
```

拒绝时不得携带 `username`/`password`/`certFingerprint`。手机收到拒绝后：
清理 `controlId`、保持/恢复投屏、提示对应文案。

### 3.3 手机校验规则

收到 206 后，手机必须依次校验，任一失败即发 208 `PROTOCOL_ERROR`（阶段 `apply`）：

1. `controlId` 与当前等待值一致，且状态为“等待结果”；
2. `v == 1`；
3. `flag == 30` 时 `service == "rdp"`、`username`/`password`/`certFingerprint` 非空；
4. `certFingerprint` 匹配 `^sha256:[0-9a-f]{64}$`；
5. `expiresAt > 当前时间`；
6. `width`/`height` 均在 `(0, 2560] x (0, 1440]`。

## 4. 207 APPLY_CONTROL_STOP（双向）

正常停止控制。发送方先做本地清理，再发 207；不等待对端确认。

```json
{
  "v": 1,
  "flag": 12,
  "controlId": "3f0c2a1e-8b7d-4c55-9a3e-7d2f6b1c9a40",
  "reason": "switch_back"
}
```

| `reason` | 发送方 | 含义 |
|---|---|---|
| `switch_back` | 手机 | 用户点“切回投屏” |
| `user` | PC | PC 用户点“断开控制” |
| `cast_resume` | 手机 | 恢复投屏前的主动停止 |
| `session_end` | 任一端 | 会话/设备断开前的尽力通知 |
| `timeout` | 任一端 | 控制层超时（208 更常用） |

接收方规则：

- `controlId` 匹配当前控制：停止 shadow/隧道/RDP，清理状态，**不回 208**；
- `controlId` 不匹配或已停止：只记日志并回 `DO_DONE`，不得影响当前控制；
- 207 与 208 交叉到达：按幂等处理，第二次只回 `DO_DONE`；
- 207 不携带凭据，不需要鉴权字段。

## 5. 208 APPLY_CONTROL_CANCELED（双向）

异常取消/失败。与 207 的区别：207 是正常停止，208 是失败或用户取消，UI 需要提示原因。

```json
{
  "v": 1,
  "flag": 12,
  "controlId": "3f0c2a1e-8b7d-4c55-9a3e-7d2f6b1c9a40",
  "error": 6,
  "stage": "connecting"
}
```

| 字段 | 规则 |
|---|---|
| `error` | 非 0，第 7 节错误码；`CANCELED` 表示用户主动取消 |
| `stage` | `apply`（确认/启动前）、`starting`（shadow/隧道启动）、`connecting`（RDP 建连）、`active`（控制中异常） |

接收方规则：

- 匹配当前 `controlId`：按阶段清理；手机回退投屏，PC 关闭状态窗口/停止 shadow；
- 不匹配：忽略；
- 不再回发 207/208，避免乒乓；
- PC 在确认阶段收到 208：关闭确认框，不启动 shadow。

## 6. 会话消息与现有投屏的关系

| 场景 | 消息 |
|---|---|
| 手机开始投屏 | 201 `APPLY_PROJECTION`（不变） |
| PC 同意/结果 | 202（现有路径，保持不变） |
| 手机停止投屏 | 203（不变） |
| 手机请求控制 | 205 |
| 控制结果 | 206 |
| 停止控制 | 207 |
| 控制失败/取消 | 208 |
| 切回投屏 | 手机在 RDP 断开后发 **201 + `ASK_QUIET`**；PC 仅在同一会话、同一设备、已授权投屏时免确认（D10） |

控制期间不发送 201/203，投屏窗口由 PC 在 RDP 连上时关闭（D11）。

## 7. 错误码

数值冻结，新增只能追加，禁止重排。

| 值 | 名称 | 含义 | 手机回退 | PC 清理 |
|---|---|---|---|---|
| 0 | `OK` | 成功 | — | — |
| 1 | `BUSY` | 会话/隧道被其他业务占用 | 回投屏 | 不启动 |
| 2 | `REJECTED` | PC 用户拒绝 | 回投屏 | 不启动 |
| 3 | `DISABLED` | 控制功能被设置关闭 | 回投屏 | 不启动 |
| 4 | `UNSUPPORTED` | 对端版本/平台不支持 | 回投屏 | 不启动 |
| 5 | `INTERNAL` | shadow/证书/凭据内部错误 | 回投屏 | 停止并清理 |
| 6 | `TIMEOUT` | 确认、启动或建连超时 | 回投屏 | 停止并清理 |
| 7 | `AUTH_FAILED` | 用户名/密码错误或尝试次数超限 | 回投屏 | 停止并清理 |
| 8 | `TLS_FAILED` | TLS 握手/证书指纹不匹配 | 回投屏 | 停止并清理 |
| 9 | `TUNNEL_UNAVAILABLE` | 隧道不可用/服务未注册 | 回投屏 | 不启动 |
| 10 | `NO_DISPLAY` | 无 X11 DISPLAY 或采集失败 | 回投屏 | 不启动 |
| 11 | `PROTOCOL_ERROR` | JSON/字段/版本非法 | 回投屏 | 按阶段清理 |
| 12 | `SESSION_LOST` | 控制中会话/客户端丢失且重连超时 | 回投屏 | 停止并清理 |
| 13 | `ALREADY_ACTIVE` | 已有另一个控制 | 回投屏 | 保持现有控制 |
| 14 | `RESOLUTION_UNSUPPORTED` | 屏幕超过 2560×1440 | 回投屏 | 不启动 |
| 15 | `CANCELED` | 用户主动取消 | 回投屏 | 按阶段清理 |

## 8. 兼容规则

### 8.1 新手机 + 旧 PC

1. 手机发 205，启动 3 s 同步响应计时；
2. 旧 PC 的扩展回调不识别 205 → 返回空 JSON（`mask=DO_SUCCESS`）；JSON 损坏时同样得到空响应；
3. 手机判定 `UNSUPPORTED`：不进入确认等待，直接保持投屏并提示“PC 版本不支持”；
4. 不得重试 205，避免旧 PC 日志被刷。

### 8.2 旧手机 + 新 PC

旧手机不会发 205–208；新 PC 只被动等待 201–203，行为不变。

### 8.3 版本与未知字段

- `v` 缺失或非 1：205 走 206 `UNSUPPORTED`；206 走手机 208 `PROTOCOL_ERROR`；
- 未知字段忽略；
- 未知 mask 仍按现有逻辑忽略，不返回错误风暴；
- 同一 `controlId` 的重复 205：按第 2 节的幂等规则处理；
- 不同 `controlId` 在控制中到达：206 `ALREADY_ACTIVE`，不影响现有控制。

## 9. 凭据与证书

### 9.1 一次性凭据

| 项 | 冻结值 |
|---|---|
| 用户名 | `coo-` + 8 位小写 hex（12 字符） |
| 密码 | 24 字节 CSPRNG → 32 字符 URL-safe Base64（`[A-Za-z0-9_-]`） |
| 生成 | 每次 205 受理后新生成；同 `controlId` 幂等重发时复用未过期凭据 |
| TTL | `expiresAt = 生成时刻 + 600 s` |
| 失效 | 207/208、shadow 停止、会话断开、PC 退出、认证失败 3 次 |
| 比较 | 常量时间比较用户名和密码；不记录明文 |
| 日志 | 只允许 `controlId`、对端 IP、错误码；禁止用户名/密码/指纹全文 |

### 9.2 证书

- 每个安装一份自签名证书，存放在 `QStandardPaths::AppConfigLocation + "/shadow/"`：
  `shadow.crt` / `shadow.key`；由 FreeRDP `shadow_server_init` 首次生成（`makecert -rdp -live -y 5`）；
- 私钥文件权限必须 `0600`；
- 指纹算法：证书 DER 的 SHA-256，输出 `sha256:` + 64 位**小写** hex；
- PC 在 206 中下发；手机在 TLS 证书回调中归一化（去冒号、转小写）后比较，
  不匹配立即断开并发 208 `TLS_FAILED`；
- 手机不得使用“忽略所有证书”模式；不持久化指纹到跨会话信任库（每次 206 重新固定）。

### 9.3 服务端安全设置

| 设置 | 值 |
|---|---|
| `server->authentication` | `TRUE` |
| `FreeRDP_NlaSecurity` | `FALSE` |
| `FreeRDP_TlsSecurity` | `TRUE` |
| `FreeRDP_RdpSecurity` | `FALSE` |
| `FreeRDP_UseRdpSecurityLayer` | `FALSE` |
| `FreeRDP_TlsSecLevel` | `>= 1`（TLS 1.2+） |
| 认证回调 | `subsystem->Authenticate` 替换为一次性凭据校验 |
| 监听 | `bind-address,127.0.0.1`，禁止 `0.0.0.0` |
| 客户端上限 | `maxClientsConnected = 1` |
| TCP keepalive | 开启，Delay 5 s / Interval 1 s / Retries 3（用于 10 s 重连窗口） |

会话 RPC 本身走 TLS（`ssl_client`/`ssl_server`），206 中的密码仍按一次性短 TTL 处理，
不因传输加密而放宽。

## 10. 隧道参数

| 项 | 冻结值 |
|---|---|
| 服务 ID | `"rdp"`（小写，固定） |
| PC 侧注册 | shadow 启动成功后 `registerService("rdp", "127.0.0.1", shadowPort)` |
| PC 侧注销 | shadow 停止/失败/会话断开时立即注销 |
| 手机侧 | `startLocalForward("rdp")` 得到 `127.0.0.1:<ephemeral>`，RDP 只连这个端口 |
| 隧道对端 | 必须是当前会话手机 IP；peer 不匹配 → `BUSY` |
| 流数量 | 控制只用 1 条流；允许底层多流，但同一时刻只有 1 个控制 |
| 帧限制 | 沿用 `TunnelManager`：16 KiB 分片、256 KiB 窗口、单帧 ≤64 KiB |
| 直连 | 不实现；隧道失败 → `TUNNEL_UNAVAILABLE` |

## 11. 定时器

| 计时器 | 起始 | 超时 | 超时动作 |
|---|---|---|---|
| 205 同步响应 | 手机发出 205 | 3 s | 手机判 `UNSUPPORTED`，回投屏 |
| PC 确认框 | 205 受理 | 60 s | 206 `TIMEOUT`，不启动 shadow |
| shadow 启动 | 用户确认 | 5 s | 208 `TIMEOUT`（stage `starting`） |
| 隧道本地转发 | 收到 206 接受 | 5 s | 208 `TUNNEL_UNAVAILABLE`（stage `connecting`） |
| RDP 建连 | 隧道端口就绪 | 5 s | 208 `TIMEOUT`（stage `connecting`） |
| PC 等待 RDP 客户端 | 206 已发 | 5 s | 208 `TIMEOUT`（stage `connecting`），停止 shadow |
| 异常断开重连窗口 | `ClientDisconnect` | 10 s | 208 `SESSION_LOST`（stage `active`），停止 shadow |
| 凭据 TTL | 生成 | 600 s | 新连接认证失败；现有 RDP 连接不强制断开 |
| 停止预算 | 收到 207/208 | 1 s | 记 `INTERNAL`，仍完成本地清理 |

## 12. 禁止项

- 不监听 `0.0.0.0`、不使用 shadow `-auth`（无认证）。
- 不在日志、崩溃报告、UI 中输出密码或私钥。
- 不允许手机/对端指定隧道目标 host/port；只允许注册过的服务 ID。
- 不长期忽略 RDP 证书；不做 TOFU 跨会话持久化。
- 不在 v1 引入剪贴板、音频、文件传输、多屏、4K、Wayland。
- 不用 205–208 承载投屏/文件传输语义；201–203 保持原样。

## 13. 编解码要求

1. 解析前检查消息大小 ≤16 KiB；
2. 所有字段先 `contains` 再取类型；`v`/`flag`/`error` 用 int64 校验范围；
3. `controlId` 严格 UUIDv4 格式；不接受空串/超长；
4. 字符串字段限制：`nick` ≤128、`detail` ≤256、`username` ≤32、`password` ≤64；
5. `expiresAt` 按 int64 毫秒解析，拒绝负数；
6. 序列化只输出本文件定义的字段；不输出未知字段；
7. 错误路径必须返回可解析 JSON，不能抛异常/崩溃；
8. 双端使用同一组测试向量（见 [test-matrix.md](test-matrix.md) 的 P-01–P-12）。
