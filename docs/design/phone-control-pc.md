+++
id = "phone-control-pc-design-20261127"
title = "Phone Control PC (FreeRDP) Technical Research and Implementation Plan"
status = "draft"
doc_version = "0.1"
audience = ["developers", "architects", "qa"]
last_updated = "2026-11-27"
tags = ["phone", "rdp", "freerdp", "remote-control", "design"]
+++

# 手机控制 PC（FreeRDP）技术调研与实施计划

## 1. 范围

目标：在同一 51598 会话内，手机「投屏到 PC」与「控制 PC」两种模式互斥切换。

本期支持：

- PC 端 X11（DDE/UOS V25），单主屏。
- 支持 1920×1080 与 2560×1440；4K 不支持。
- 手机端键鼠/触摸、软键盘、画面显示。
- 会话内切换：投屏 ↔ 控制；PC 端确认；失败回退投屏。

本期不做：

- Wayland/treeland。
- 剪贴板、音频、多屏选择、RDP 文件传输、公网穿透。
- 4K 及高刷。

兼容要求：

- 保留现有 `APPLY_PROJECTION`/VNC 投屏链路，不改语义。
- 新增 `APPLY_CONTROL*` 消息；旧版本收到未知消息按现有逻辑忽略。
- 投屏、文件传输、PC-PC 协同不回归。

## 2. 目标架构

```text
手机 (UOS助手)                                      PC (dde-cooperation)
┌──────────────────────────────────┐               ┌────────────────────────────────────┐
│ Cast: droidvnc-ng VNC Server      │  会话 :51598  │ Cast: libvncclient + 投屏窗口       │
│       MediaProjection 保活        │◀─────────────▶│                                    │
│ Control: aFreeRDP Client          │   RDP 流      │ Control: FreeRDP Shadow            │
│       (freeRDPCore SessionActivity)│◀─ tunnel ───▶│   (libfreerdp-shadow3 + X11)       │
│                                    │ 127.0.0.1     │   XTest 注入 / 一次性 token         │
└──────────────────────────────────┘               └────────────────────────────────────┘
```

组件：

| 侧 | 组件 | 职责 |
|---|---|---|
| PC | `RemoteControlServer` | 抽象 start/stop/auth/client 状态，隔离后端实现 |
| PC | `FreeRdpShadowServer` | 嵌入 `rdpShadowServer`，X11 子系统，自定义 `Authenticate`，证书管理 |
| PC | `TunnelManager` | 新增 `rdp` 服务；RDP 只监听 `127.0.0.1`，不开放入站端口 |
| PC | `PhoneControlHelper` | 会话消息、确认弹窗、状态窗口、错误回退 |
| 手机 | `freeRDPCore` | aFreeRDP 客户端库（SessionActivity/SessionView/JNI） |
| 手机 | `RdpActivity` | 启动/停止 RDP 会话，传入一次性凭据与证书指纹 |
| 手机 | Tunnel dialer | 在 Android session lib 中实现 OPEN/ACK/DATA/CLOSE，拿到本地端口 |
| 手机 | `MainService` | 保持 MediaProjection token 与 VNC 服务，切换时只暂停采集/断连 |

会话消息：

| mask | 方向 | 用途 |
|---|---|---|
| 201/202/203 | 手机↔PC | 现有投屏申请/结果/停止，保持不变 |
| 205 `APPLY_CONTROL` | 手机→PC | 请求控制 PC |
| 206 `APPLY_CONTROL_RESULT` | PC→手机 | 返回端口、一次性用户名/密码、证书指纹 |
| 207 `APPLY_CONTROL_STOP` | 双向 | 停止控制 |
| 208 `APPLY_CONTROL_CANCELED` | 双向 | 取消/失败 |

状态机：

```text
Idle ──投屏──▶ Cast ──切换──▶ Switching ──RDP 连上──▶ Control
  ▲              │                 │                    │
  │              │◀── 失败回退 ────┘                    │
  └──── 断开 ────┴────────────── 切回投屏 ◀─────────────┘
```

切换规则：

- 互斥模式，不双流。切到 Control 时 PC 关闭投屏窗口，避免手机画面里出现 PC 桌面套投屏窗口的镜像回环。
- 手机 `MainService`/MediaProjection 不销毁；只断开 VNC 客户端、暂停 VirtualDisplay 采集。
- Control 期间 PC 显示「手机正在控制本机」状态窗口和断开入口；手机显示远程桌面和「切回投屏」入口。
- 首次控制由 PC 弹窗确认；同一会话内后续切换自动放行。
- RDP 启动/连接超时 5 s，失败回退 Cast 并提示。

安全：

- RDP 只监听 `127.0.0.1`，经现有会话隧道到手机；不新增入站端口。
- 每次控制生成一次性随机用户名/密码，TTL 与会话绑定，停止即失效。
- TLS + 自定义 `Authenticate` 回调（关闭 NLA 时生效）；或 TLS+NLA+SAM v1。
- 自签名证书指纹随 `APPLY_CONTROL_RESULT` 下发，手机端固定后自动接受。
- 禁止在 LAN 上使用 `-auth`（无认证）。

## 3. 预研结论

| 项 | 结果 |
|---|---|
| FreeRDP 版本 | UOS V25 仓库 3.22.0；`freerdp3-shadow-x11`、`freerdp3-dev`、`winpr3-utils` 可用 |
| X11 采集/注入 | 可用；XTest 注入已验证（客户端 (100,100) → 目标 (100,100)） |
| Shadow 启动 | 约 74 ms；客户端 1 s 内连上 |
| 认证 | NLA+SAM v1 可用；NLA+SAM v2 MIC 校验失败；TLS+自定义回调可行 |
| 剪贴板 | 3.22 shadow 无 cliprdr；本期不做 |
| 音频 | shadow 有 rdpsnd/audin；本期不做 |
| 缩放 | 无服务端缩放；客户端桌面等于 PC 屏幕分辨率 |
| 1080p CPU | 静态约 23%，全屏变化约 168%（Xvfb，单客户端） |
| 1440p CPU | 静态约 57%；本期性能上限，需真机复核 |
| 4K CPU | 约 445%，RSS 约 850 MB；不支持 |
| X11 后端 | 3.22 关闭 XShm/XDamage，16 fps 全屏 `XGetImage` 轮询 |
| 手机客户端 | `freeRDPCore` 可复用（39 个 Java 文件，约 374 KB）；默认 `WITH_MEDIACODEC=0`，可开启 |
| Wayland | treeland 有 capture 协议，无虚拟键鼠；本期不做 |

## 4. 技术调研计划

| ID | 问题 | 方法 | 通过标准 | 产出 | 工期 |
|---|---|---|---|---|---|
| RQ1 | 能否在 dde-cooperation 进程内嵌入 shadow | 链接 `FreeRDP-Shadow3`，启动 X11 子系统，接管 `Authenticate`/`ClientConnect`，100 次 start/stop、带客户端 stop、max-connections=1 | 无 fd/线程泄漏（100 次 RSS 增长 ≤5 MB）；错误 token 被拒；1080p 典型 CPU ≤50%；stop <1 s | spike 分支 + API 备忘 + 测量数据 | 5 d |
| RQ2 | Android 能否稳定集成 aFreeRDP | 构建 arm64/armeabi-v7a 原生库（`WITH_MEDIACODEC=1`），引入 `freeRDPCore`，启动 SessionActivity，验证输入/软键盘/证书/重连 | 1080p/1440p 30 fps 稳定 30 min；输入延迟 <100 ms；APK 增量 ≤15 MB；构建可复现 | Android spike 模块 + 构建脚本 + 测量 | 7 d |
| RQ3 | Android 隧道是否可用 | 移植 `TunnelManager` dialer 到 Android session lib，PC 注册 `rdp` 服务，RDP 走 127.0.0.1 | 1080p/1440p RDP over tunnel 稳定 30 min；额外开销 <10%；文件传输/协同无回归；断网重连 <5 s | Android tunnel 实现 + 回归报告 | 5 d |
| RQ4 | 真实 DDE X11 的性能与兼容 | 真机 1080p/1440p，DDE 应用内 XTest 注入；静态/局部/全屏变化；锁屏、分辨率切换、barrier 共存 | 1080p 典型 ≤50% 单核；1440p 静态 ≤100%、局部变化 ≤250%；无 X grab 冲突；无客户端时 CPU≈0；输入正常 | 性能/兼容报告 + 调优结论 | 4 d |
| RQ5 | 切换是否可闭环 | 20 次投屏↔控制切换；MediaProjection 不重复授权；RDP 失败回退；网络中断 | 切换 <2 s；20 次无泄漏；无重复授权；状态一致；失败回退 Cast | 状态机 + 时序图 + 测试记录 | 3 d |

决策门：

- G1（RQ1 后）：进程内嵌 vs 独立 helper。嵌入失败或崩溃风险不可接受时，用 helper 进程承载 shadow，协议不变。
- G2（RQ3 后）：隧道为默认路径。隧道不可行时才评估直连 + NLA + 防火墙放行，需安全评审。
- G3（RQ4 后）：1080p/1440p 性能是否达标。不达标先调 fps/codec（AVC444→RFX/Progressive）或补 XShm/Damage；1440p 仍不达标则降 24 fps 或 900p，并记录。全屏视频不作为 1440p 验收场景。
- G4（RQ2/RQ5 后）：GO/NO-GO；GO 才进入 P1。

## 5. 实施计划

按最终架构实现，不设临时 MVP。

| 阶段 | 内容 | 产出 | 工期 | 依赖 |
|---|---|---|---|---|
| P0 | 冻结协议、状态机、错误码、接口、测试矩阵 | 本文档评审版 + 头文件/接口 | 3 d | G4 |
| P1 | PC 端：`RemoteControlServer`、`FreeRdpShadowServer`、token/cert、会话处理、确认/状态 UI | PC 代码 + 单测/集成测试 | 10 d | P0、G1 |
| P2 | Android 端：FreeRDP 构建、`freeRDPCore` 模块、`RdpActivity`、开关 UI、MediaProjection 保活 | Android 代码 + 构建脚本 | 12 d | P0、G4 |
| P3 | Android 隧道：dialer、`rdp` 服务、流生命周期、重连 | 隧道代码 + 回归测试 | 7 d | P0、G2 |
| P4 | 联调：投屏↔控制、失败回退、网络中断、状态同步 | 集成测试 | 5 d | P1/P2/P3 |
| P5 | 硬化：1080p/1440p 性能、内存/线程/fd、崩溃恢复、安全评审、打包依赖、翻译 | 测试报告 + 发布包 | 8 d | P4 |
| P6 | QA/发布：冒烟、兼容、文档、变更记录 | 发布 | 3 d | P5 |

调研约 3 周（RQ1/RQ2 可并行）；实施串行 7～8 周，PC/Android 并行 5～6 周。整体约 10～11 周（并行 8～9 周）。

## 6. 接力

| 棒次 | 内容 | 输入 | 交接物 | 验收 | 下一棒 |
|---|---|---|---|---|---|
| B1 | 规范冻结 | 本文档 | 协议/状态机/接口/测试矩阵 | 评审通过 | B2/B3/B4 |
| B2 | PC 服务端 | B1、RQ1 | `RemoteControlServer` + shadow 封装 + 测试 | token/证书/start/stop/1080p+1440p | B5 |
| B3 | Android 客户端 | B1、RQ2 | `freeRDPCore` 模块 + `RdpActivity` + 构建脚本 | 连接/输入/证书/30 min | B5 |
| B4 | Android 隧道 | B1、RQ3 | tunnel dialer + `rdp` 服务 | 1080p/1440p/30 min/断网重连 | B5 |
| B5 | 切换联调 | B2/B3/B4、RQ5 | 端到端切换 + 时序图 | 20 次切换/无重复授权/失败回退 | B6 |
| B6 | 硬化 | B5 | 性能/安全/打包报告 | 验收指标全过 | B7 |
| B7 | QA/发布 | B6 | 发布包 + 文档 | 冒烟/兼容通过 | — |

交接要求：

- 每棒独立分支，交接说明包含：改动范围、测试命令、测量数据、已知限制。
- 不改 `APPLY_PROJECTION` 语义；不动文件传输/协同路径；未知消息保持忽略。
- B2/B3 可并行；B4 只依赖 B1，不阻塞 B3 的独立调试。
- B6 前不做 4K/Wayland/剪贴板/音频相关代码。

## 7. 验收指标

| 指标 | 目标 |
|---|---|
| 分辨率 | 1920×1080、2560×1440 |
| 帧率 | 手机端 1080p/1440p 30 fps |
| PC CPU | 1080p 典型 ≤50% 单核、全屏变化 ≤200%；1440p 静态 ≤100% 单核、局部变化 ≤250%（本机基线，无机型门槛） |
| PC RSS | ≤300 MB（1080p）；≤500 MB（1440p） |
| 输入延迟 | LAN <100 ms |
| 切换耗时 | <2 s |
| 切换稳定性 | 20 次无泄漏、无重复 MediaProjection 授权 |
| 断网恢复 | <5 s 回退 Cast，重连后状态一致 |
| 安全 | 无入站 RDP 端口；错误 token 拒绝；证书指纹固定 |
| 回归 | 投屏、文件传输、PC-PC 协同测试全过 |

本期不验收：4K、Wayland、剪贴板、音频。

## 8. 风险与预案

| 风险 | 预案 |
|---|---|
| RQ1 嵌入不稳定/崩溃 | 改 helper 进程承载 shadow（仍为最终架构，非临时方案）；协议/UI 不变 |
| RQ3 隧道复杂或性能不足 | 评估直连 + NLA + 防火墙放行，需安全评审；或简化流中继 |
| 1080p 性能不达标 | 调 fps/codec；补 XShm/Damage；必要时 900p |
| 1440p CPU 偏高 | 静态实测 57%；调 fps/codec（AVC444→RFX/Progressive）、补 XShm/Damage；必要时 24 fps 或 900p |
| Android 原生构建不可复现 | 固定 NDK/FreeRDP 版本；提交预编译 .so 或内部制品 |
| 中文输入不完整 | 记录限制；PC 端输入法键码映射或粘贴兜底 |
| MediaProjection 重复授权 | 保活 `MainService`，只暂停 VirtualDisplay |
| NLA v2/SAM 问题 | 用 NLA v1 或 TLS+自定义 `Authenticate` |
| 会话 PIN 硬编码 | 本期沿用；单独安全事项跟踪 |

## 9. 基线与确认

本机基线：i7-10700（16 线程）/ Quadro P600 / X11 / 1920×1080 与 2560×1440 屏幕。性能以本机实测记录，不设最低机型门槛；跨机型指标另议。

已确认：

- 2560×1440 纳入支持；4K 不支持。
- 无目标机型，性能以本机基线为准。
- 接受 helper 进程作为 RQ1 的通过形态。

## 10. 实施与接力

- B1 冻结规范：[relay/phone-control-pc/spec/README.md](relay/phone-control-pc/spec/README.md)
- 接力协议：[relay/phone-control-pc/README.md](relay/phone-control-pc/README.md)
- 当前状态：[relay/phone-control-pc/state.yaml](relay/phone-control-pc/state.yaml)
- 交接日志：[relay/phone-control-pc/log.md](relay/phone-control-pc/log.md)
- B7 技术调研报告：[完整版 HTML](relay/phone-control-pc/report/手机控制PC-技术调研报告.html) · [精简版 Markdown](relay/phone-control-pc/report/手机控制PC-技术调研报告.md)
