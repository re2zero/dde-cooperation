# 控制状态机 v1

状态：**B1 评审版**。消息字段见 [protocol.md](protocol.md)，接口见 [interface.md](interface.md)。

## 1. 原则

1. **互斥**：投屏与控制在任一时刻只有一个处于活动态；RDP 连上时 PC 关闭投屏窗口。
2. **单一控制**：同一会话同一时刻只有一个 `controlId`；重复/过期消息幂等忽略。
3. **本地先行**：停止/失败先做本地清理，再尽力通知对端；不等待对端确认。
4. **失败回投屏**：控制链路任何一步失败，手机回到投屏；PC 保留或恢复投屏窗口。
5. **不重复授权**：MediaProjection/`MainService` 不销毁；控制只断开 VNC 客户端、暂停采集。

## 2. PC 状态

| 状态 | 含义 | 投屏窗口 | shadow | 隧道 `rdp` |
|---|---|---|---|---|
| `Idle` | 无投屏、无控制 | 无 | 无 | 无 |
| `Casting` | 手机投屏中 | 有 | 无 | 无 |
| `ControlPending` | 已受理 205，等待 PC 用户确认 | 保留 | 无 | 无 |
| `ControlStarting` | 已确认，shadow 启动/等待 RDP 客户端 | 保留 | 运行 | 已注册 |
| `Controlling` | RDP 客户端已连接 | 已关闭 | 运行 | 已注册 |
| `ControlReconnectWait` | 客户端异常断开，10 s 重连窗口 | 已关闭 | 运行 | 已注册 |
| `ControlStopping` | 正在停止（≤1 s） | 已关闭 | 停止中 | 注销中 |

`ControlStopping` 是瞬态；完成后按“控制前是否在投屏”回到 `Casting` 或 `Idle`。
实际实现可以合并状态枚举，但外部可观察行为必须与上表一致。

## 3. PC 事件与迁移

### 3.1 迁移表

| 当前状态 | 事件 | 守卫 | 动作 | 下一状态 |
|---|---|---|---|---|
| `Idle` / `Casting` | 收到 205 | 解析/版本/隧道/分辨率/开关通过 | 同步 `DO_WAIT`；需要确认则弹窗 | `ControlPending`（需确认）/ `ControlStarting`（已授权 `ASK_QUIET`） |
| `Idle` / `Casting` | 收到 205 | 同一 `controlId` 已在控制 | 重发未过期 206 | 不变 |
| `Idle` / `Casting` | 收到 205 | 不同 `controlId` 且已有控制 | 206 `ALREADY_ACTIVE` | 不变 |
| `ControlPending` | 用户确认 | — | 生成凭据；启动 shadow；注册隧道；发 206 接受 | `ControlStarting` |
| `ControlPending` | 用户拒绝 | — | 发 206 拒绝 `REJECTED` | 回 `Casting`/`Idle` |
| `ControlPending` | 确认超时 60 s | — | 发 206 拒绝 `TIMEOUT` | 回 `Casting`/`Idle` |
| `ControlPending` / `ControlStarting` | 收到 208 | `controlId` 匹配 | 关闭确认框；停止 shadow；注销隧道；不回消息 | 回 `Casting`/`Idle` |
| `ControlStarting` | shadow 启动失败 | — | 发 208 `INTERNAL`/`NO_DISPLAY`（stage `starting`） | 回 `Casting`/`Idle` |
| `ControlStarting` | 隧道注册失败 | — | 停止 shadow；发 208 `TUNNEL_UNAVAILABLE` | 回 `Casting`/`Idle` |
| `ControlStarting` | RDP 客户端连上 | 凭据有效 | 关闭投屏窗口；显示状态窗口 | `Controlling` |
| `ControlStarting` | 5 s 无客户端 | — | 停止 shadow；注销隧道；发 208 `TIMEOUT`（stage `connecting`） | 回 `Casting`/`Idle` |
| `Controlling` | 客户端断开 | — | 保留 shadow/隧道/状态窗口；启动 10 s 计时 | `ControlReconnectWait` |
| `ControlReconnectWait` | 客户端重连 | 凭据未过期 | 取消计时；恢复状态窗口 | `Controlling` |
| `ControlReconnectWait` | 10 s 超时 | — | 停止 shadow；注销隧道；发 208 `SESSION_LOST`（stage `active`） | 回 `Casting`/`Idle` |
| 任意控制态 | 收到 207 | `controlId` 匹配 | 停止 shadow；注销隧道；关闭状态窗口；不回 208 | `ControlStopping`→回退态 |
| 任意控制态 | 收到 208 | `controlId` 匹配 | 同上，按 `stage` 清理 | `ControlStopping`→回退态 |
| 任意控制态 | 会话/对端断开 | — | 停止 shadow；注销隧道；关闭窗口；不尝试发消息 | `Idle` |
| `Controlling` | PC 用户点“断开” | — | 本地停止；发 207 `user` | `ControlStopping`→回退态 |
| `Casting` | 收到 201 | 正常投屏申请 | 现有流程（首次确认/已授权免确认） | `Casting` |
| 任意控制态（非 `Controlling`） | 收到 201 | — | 视为手机放弃控制：停止 shadow，发 208 `CANCELED`，再处理投屏 | 按 201 流程 |
| `Controlling` / `ControlReconnectWait` | 收到 201 | — | 暂存 201，最多 5 s，等 207/208 停止后打开投屏 | 不变→`Casting` |
| `Casting` | 收到 203 | — | 关闭投屏窗口 | `Idle` |

### 3.2 PC 动作细节

**收到 205 时**

- 同步响应必须在会话工作线程完成，不能阻塞 UI：解析/版本/字段校验通过即回 `DO_WAIT`；
- 业务校验（开关、分辨率、占用）在主线程执行，结果走 206；
- 同一个 `controlId` 的重传不重复弹窗、不重复生成凭据；
- `controlId` 不同且已有控制：只回 206 `ALREADY_ACTIVE`，不打断现有控制。

**确认框**

- 60 s 超时自动拒绝（206 `TIMEOUT`）；
- 弹窗期间手机发 208/会话断开：立即关闭弹窗，不启动 shadow；
- `ASK_QUIET` 仅在本会话已授权时跳过弹窗；否则按首次处理（D9）。

**启动 shadow**

1. 生成凭据（见 protocol 9.1）；
2. 读/生成证书，计算指纹；
3. `FreeRdpShadowServer::start()`（内部完成 `shadow_server_new/init/start`，返回即已监听）；
4. 注册隧道服务 `rdp`；
5. 发 206；
6. 启动 5 s 等待客户端计时。

任一步失败：按上表发 208/206，注销已注册资源，凭据立即失效。

**RDP 客户端连上**

- 校验用户名/密码（shadow `Authenticate` 回调，常量时间）；
- 认证失败计入尝试次数；3 次失败停止 shadow 并发 208 `AUTH_FAILED`；
- 首个有效客户端连上：关闭投屏窗口、显示“手机正在控制本机”状态窗口；
- 状态窗口提供“断开控制”按钮，触发 207 `user`。

**重连窗口**

- 只在客户端异常断开且未收到 207/208 时进入；
- 窗口内允许同凭据重连（`maxClientsConnected=1`，旧连接必须已被 shadow 判定断开）；
- 超时发 208 `SESSION_LOST`；手机侧通常已先发 208，PC 收到后立即停止，不必等满 10 s。

## 4. 手机状态

| 状态 | 含义 | VNC 客户端 | VNC 服务/MediaProjection | RDP |
|---|---|---|---|---|
| `Idle` | 已连接 PC，未投屏未控制 | 无 | 未启动 | 无 |
| `Cast` | 投屏中 | 已连接 | 运行 | 无 |
| `ControlRequesting` | 已发 205，等待 206 | 保持连接 | 运行 | 无 |
| `ControlStarting` | 已收到 206 接受，准备隧道/RDP | 已断开 | 运行，采集暂停 | 启动中 |
| `Control` | RDP 已连接 | 已断开 | 运行，采集暂停 | 已连接 |
| `ControlStopping` | 正在停止（本地） | 无 | 运行，采集待恢复 | 断开中 |
| `CastResuming` | 已发 201，等待投屏恢复 | 正在重连 | 运行，采集中 | 无 |

`Cast`/`Idle` 的区分只影响控制结束后的回退目标；`wasCasting` 标志在进入控制时记录。

## 5. 手机事件与迁移

| 当前状态 | 事件 | 守卫 | 动作 | 下一状态 |
|---|---|---|---|---|
| `Idle`/`Cast` | 用户点“控制 PC” | 无进行中控制 | 生成 `controlId`；发 205；启动 3 s 响应计时 | `ControlRequesting` |
| `ControlRequesting` | 同步响应 `DO_WAIT` | — | 停止 3 s 计时；启动 60 s 结果计时；显示取消入口 | 不变 |
| `ControlRequesting` | 同步响应为空 | — | 判 `UNSUPPORTED`；提示；不重试 | 回 `Cast`/`Idle` |
| `ControlRequesting` | 同步响应 `error=11` | — | 判 `PROTOCOL_ERROR`；提示；不重试 | 回 `Cast`/`Idle` |
| `ControlRequesting` | 收到 206 接受 | 校验通过 | 记录凭据；断开 VNC 客户端；暂停采集；启动隧道转发 | `ControlStarting` |
| `ControlRequesting` | 收到 206 拒绝 | `controlId` 匹配 | 提示原因 | 回 `Cast`/`Idle` |
| `ControlRequesting` | 60 s 无 206 | — | 提示超时 | 回 `Cast`/`Idle` |
| `ControlRequesting` | 用户取消 | — | 发 208 `CANCELED`（stage `apply`） | 回 `Cast`/`Idle` |
| `ControlStarting` | 隧道端口就绪 | ≤5 s | 启动 `RdpActivity`；启动 5 s 建连计时 | 不变 |
| `ControlStarting` | 隧道失败/超时 | — | 发 208 `TUNNEL_UNAVAILABLE`；清理 | `ControlStopping`→`CastResuming`/`Idle` |
| `ControlStarting` | RDP 已连接 | ≤5 s | 停止计时；显示远程桌面和“切回投屏” | `Control` |
| `ControlStarting` | RDP 失败/超时 | — | 发 208 `TIMEOUT`/`TLS_FAILED`；清理 | `ControlStopping`→`CastResuming`/`Idle` |
| `Control` | 用户点“切回投屏” | — | 本地断开 RDP；发 207 `switch_back` | `ControlStopping` |
| `Control` | 收到 207 | `controlId` 匹配 | 本地断开 RDP；不发回复 | `ControlStopping` |
| `Control` | 收到 208 | `controlId` 匹配 | 本地断开 RDP；提示原因 | `ControlStopping` |
| `Control` | RDP 异常断开 | — | 发 208 `SESSION_LOST`（stage `active`） | `ControlStopping` |
| `Control` | 会话断开 | — | 本地清理；无法发消息 | `Idle` |
| `ControlStopping` | 本地清理完成 | 之前 `wasCasting` | 恢复采集；发 201 `ASK_QUIET`；启动 10 s 投屏恢复计时 | `CastResuming` |
| `ControlStopping` | 本地清理完成 | 之前未投屏 | — | `Idle` |
| `CastResuming` | 投屏恢复 | — | 清理控制上下文 | `Cast` |
| `CastResuming` | 10 s 未恢复 | — | 提示“投屏恢复失败”，保留手动重试入口 | `Idle` |
| `CastResuming` | 用户点“控制 PC” | — | 先取消恢复计时，按 `Idle` 发起控制 | `ControlRequesting` |

### 5.1 手机动作细节

**发起控制**

- 只在 `Idle`/`Cast`/`CastResuming` 可用；其他状态按钮禁用或忽略点击；
- `flag` = 本会话首次 `10`，之后 `12`；
- `tunnel` 恒为 `true`；
- 发送失败（会话不存在）→ 直接提示，状态不变。

**收到 206 接受后**

1. 断开 PC 的 VNC 客户端连接（不是关闭 VNC 服务）；
2. 暂停 VirtualDisplay 采集，保留 MediaProjection token 与 `MainService`；
3. `startLocalForward("rdp")`；
4. 用 `127.0.0.1:<localPort>`、206 凭据、`certFingerprint` 启动 RDP；
5. RDP 连接成功才进入 `Control`；任一步失败按上表回退。

**切回投屏**

1. 本地断开 RDP、停止隧道转发；
2. 恢复 VirtualDisplay 采集；
3. 发送 201 `ASK_QUIET`（PC 免确认，D10）；
4. 10 s 内未恢复则提示重试，不自动重复授权。

**控制中**

- 远程桌面必须可缩放适配手机屏幕，保持 PC 原生宽高比；
- 软键盘、触摸点击/拖动、滚轮、硬件键映射由 B3 实现；
- 不做剪贴板、音频、文件传输。

## 6. 关键时序

### 6.1 成功切换

```text
手机                                   PC
 |--205 APPLY_CONTROL----------------->|
 |<--DO_WAIT---------------------------|
 |                                     | [首次] 确认框
 |                                     | 生成凭据/启动 shadow
 |                                     | 注册隧道 rdp
 |<--206 REPLY_ACCEPT------------------|
 | 断开 VNC 客户端                     |
 | 暂停采集                            |
 | startLocalForward("rdp")            |
 |--TUNNEL_OPEN rdp------------------->|
 |<--TUNNEL_OPEN_ACK + 本地端口--------|
 |--RDP TLS (127.0.0.1)--------------->| Authenticate
 |<============ RDP 流 ===============>| ClientConnect
 |                                     | 关闭投屏窗口/显示状态窗口
 |                                     |
 |--207 STOP(switch_back)------------->| 停止 shadow/注销隧道
 | 停止 RDP/转发                       |
 | 恢复采集                            |
 |--201 APPLY_PROJECTION(ASK_QUIET)--->|
 |<--DO_WAIT---------------------------|
 |                                     | 打开投屏窗口
 |<============ VNC 流 ================|
```

### 6.2 PC 拒绝

```text
手机 --205--> PC --确认框--> 用户拒绝
手机 <--206 REPLY_REJECT(REJECTED)-- PC
手机回 Cast/Idle，不重试
```

### 6.3 确认/建连超时

```text
205 → 60 s 无确认 → 206 TIMEOUT → 手机回 Cast/Idle
205 → 确认 → 206 → 5 s 无 RDP 客户端 → 208 TIMEOUT(connecting) → 手机清理回退
```

### 6.4 控制中网络断开

```text
手机检测 RDP 断开 → 本地停止/恢复采集 → 208 SESSION_LOST(active) [可能发不出] → 回 Cast
PC 检测 ClientDisconnect → 10 s 重连窗口：
  - 手机重连 → 回 Controlling
  - 10 s 超时或收到 208 → 停止 shadow → 回 Casting/Idle
```

### 6.5 PC 主动断开

```text
PC 用户点断开 → 本地停止 shadow/注销隧道 → 207 STOP(user) → 关闭状态窗口
手机收到 207 → 断开 RDP/转发 → 恢复采集 → 201 ASK_QUIET → Cast
```

## 7. 竞态与幂等

| 场景 | 处理 |
|---|---|
| 重复 205（同 `controlId`） | `ControlPending`：不重复弹窗；`ControlStarting`：重发 206；`Controlling`：重发未过期 206 |
| 205 到达时正在停止 | 同步 `DO_WAIT`，停止完成后按新请求处理；超过 2 s 回 206 `BUSY` |
| 207/208 与 206 交叉 | 以 `controlId` 匹配者为准；已停止则忽略 |
| 207 和 208 同时到达 | 幂等；第二次只回 `DO_DONE` |
| 手机在确认阶段发 201 | PC 关闭确认框、停止控制、发 208 `CANCELED`，再处理投屏 |
| PC 在 206 发出后会话断开 | 停止 shadow；手机 60 s/建连超时回退 |
| 手机在 206 后崩溃 | PC 5 s 无客户端 → 208 `TIMEOUT`；或客户端连上后断开 → 10 s 重连窗口 |
| 隧道先断、RDP 后断 | 手机按 RDP 断开处理；PC 按 ClientDisconnect 处理 |
| 凭据过期时重连 | shadow 拒绝认证；手机收到 `AUTH_FAILED` → 回投屏，可重新发起 205 |
| 控制中收到 203 | 忽略（控制期间投屏已暂停） |

## 8. 不变量检查（测试断言）

1. `shadow != null` 时必定有有效凭据且隧道服务 `rdp` 已注册（停止中除外）。
2. `Controlling`/`ControlReconnectWait` 时 PC 投屏窗口必须已关闭。
3. `Control`/`ControlStarting` 时手机 VNC 客户端必须已断开、采集已暂停。
4. 任一时刻最多一个 `controlId` 处于活动态。
5. 207/208 处理后 1 s 内 shadow、隧道、状态窗口全部释放。
6. 20 次切换后 MediaProjection 授权次数仍为 1。
7. 旧 PC 场景下手机发送 205 的次数 ≤1。
