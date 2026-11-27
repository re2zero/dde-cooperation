# 接力日志

## 2026-11-27 — B0 初始化

- 范围：X11，1920×1080 / 2560×1440；4K、Wayland、剪贴板、音频、多屏、公网穿透不做。
- 架构：`RemoteControlServer` + FreeRDP Shadow（进程内嵌或 helper，G1 决定）+ 会话隧道 + aFreeRDP。
- 未创建 multica 任务；本目录为唯一交接状态。
- B1 `ready`；B2/B3/B4 `pending`。
- 预研基线：1080p 静态 23%、全屏变化 168%；1440p 静态 57%；4K 445%、RSS 850 MB。
- 基于 `master` 60c9b48c 创建分支 `feature/phone-control-pc`，提交设计文档与接力协议。
- 下一会话从 `state.yaml` 的 `current_baton: B1` 开始，先认领再改代码。

## 2026-11-27 — B1 规范冻结（评审版）

- 认领：`47674a11 relay(B1): claim specification freeze baton`，owner `zcode-f50a`。
- 交付：`spec/` 四份规范 + 索引，提交 `1b0ae852`。
  - `protocol.md`：205–208 字段、错误码 0–15、凭据/证书、隧道 `rdp`、定时器、兼容规则。
  - `state-machine.md`：PC/手机状态、迁移表、时序、竞态、不变量。
  - `interface.md`：`RemoteControlServer`/`FreeRdpShadowServer`、`PhoneControlManager`、
    Android JNI/`RdpActivity`/采集暂停/隧道接口、构建依赖与棒次边界。
  - `test-matrix.md`：协议/后端/状态机/Android/隧道/E2E/性能/安全/回归/兼容，含验收映射。
- 关键决定：G2 隧道唯一（无直连）；D4 TLS + 自定义 `Authenticate`（关闭 NLA）；
  D10 切回投屏复用 201+`ASK_QUIET`；D13 单客户端 + 10 s 重连窗口；
  `controlId` 幂等；凭据 TTL 600 s；证书指纹 `sha256:<64 hex 小写>`。
- 实测纠偏（FreeRDP 3.22 包/源码/头文件）：
  - X11 子系统入口是 `shadow_subsystem_set_entry_builtin("X11")`（`ShadowSubsystemName()` 实测）；
  - `shadow_server_start` 同步绑定端口，返回 0 即已监听；
  - 内嵌回环写法 `ipcSocket = "bind-address,127.0.0.1"`；
  - `find_package(FreeRDP-Shadow)` 成功后 target 为 `freerdp-shadow`/`freerdp-shadow-subsystem`，
    `if(TARGET ...)` 判断（连字符变量不能直接放 `if()`）。
- 测试：仅文档，`git diff --check` 通过；8 个 md 相对链接 0 broken；未跑代码测试。
- 门禁：G2=decided_tunnel；G4=pending_review；G1/G3 pending。
- 下一步：评审 `spec/`。通过后 B1 done、G4=go、释放 B2/B3/B4；未通过退回并写 blockers。

## 2026-11-27 — B1 评审通过，释放 B2/B3/B4

- 评审人 `re2zero` 确认：按推荐方案通过，D4/D10/D13 保持 v1，**不改协议**。
- B1 `done`；`last_good_commit=91a6a6a3`；G4=go；G2=decided_tunnel；G1/G3 pending。
- B2/B3/B4 置 `ready`；当前棒次 B2。
- 下一动作：B2 先做 RQ1（内嵌 shadow、证书/凭据、100 次启停、1080p 基线），
  记录 G1；随后实现 `RemoteControlServer`/`FreeRdpShadowServer` 与 205–208。

## 2026-11-27 — B2 认领

- 分支 `relay/b2-pc`，base `976a0d25`（B1 评审通过提交）。
- 顺序：RQ1（内嵌 shadow/证书/凭据/100 次启停/1080p）→ `RemoteControlServer`/
  `FreeRdpShadowServer` → 205–208 分发/状态机/UI → 测试与交接。
- 环境限制：本机未安装 `freerdp3-dev`/shadow 运行库，且无免密 sudo；
  RQ1 用下载的 `.deb` 解包 sysroot 编译验证，产品构建仍按系统依赖声明。
