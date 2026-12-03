# 手机控制 PC：本机接力协议

本目录是本机交接的唯一状态源，不建 multica 任务。设计、范围、验收见 [../../phone-control-pc.md](../../phone-control-pc.md)；Treeland 0.12.2 原生 Wayland 后端实施计划见 [wayland-treeland-plan.md](wayland-treeland-plan.md)，同样采用本机 relay。

> **状态：已完成并归档（2026-12-03，最终提交 `e93b4547`）。** X11（B1–B7）与 Treeland 原生 Wayland（W0–W5）全部通过验收；post-release 项见 `state.yaml` 的 `archive` 段。

## 文件

| 文件 | 作用 |
|---|---|
| `state.yaml` | 当前棒次、分支、提交、门禁、测量、阻塞、下一步 |
| `log.md` | 只追加的交接日志 |
| `README.md` | 协议与操作步骤 |
| `wayland-treeland-plan.md` | Treeland 0.12.2 原生 Wayland 后端实施计划（W0–W5；测试机 fork 源码编译安装） |
| `spec/` | B1 冻结规范：协议、状态机、接口、测试矩阵 |
| `report/手机控制PC-技术调研报告.html` | B7 技术调研报告：背景、现状、方案、验证、五性、小结（内联 SVG） |
| `report/手机控制PC-技术调研报告.md` | 精简版：背景/现状/方案/实验/效果/五性/结论（表格 + SVG 图） |

## 棒次

| 棒次 | 内容 | 依赖 | 默认分支 |
|---|---|---|---|
| B1 | 规范冻结：协议/状态机/接口/测试矩阵 | — | `feature/phone-control-pc` |
| B2 | PC 服务端：`RemoteControlServer` + shadow | B1、RQ1 | `relay/b2-pc` |
| B3 | Android 客户端：FreeRDP 构建 + `freeRDPCore` + `RdpActivity` | B1、RQ2 | `relay/b3-android` |
| B4 | Android 隧道：dialer + `rdp` 服务 | B1、RQ3 | `relay/b4-tunnel` |
| B5 | 切换联调 | B2/B3/B4、RQ5 | `feature/phone-control-pc` |
| B6 | 硬化：性能/安全/打包 | B5 | `feature/phone-control-pc` |
| B7 | QA/发布 | B6 | `feature/phone-control-pc` |

B2、B3 可并行；B4 只依赖 B1。并行棒次用独立分支或 `git worktree`，在 B5 前合入集成分支。

Treeland 原生 Wayland 另走 W0–W5（见 [wayland-treeland-plan.md](wayland-treeland-plan.md)）：W0–W5 已完成并通过真机验收（headless 0.12.2 + 真实 Treeland 会话 205→RDP→输入→207），2026-12-03 归档；它不再是 X11 协议里的排除项。

## 接力步骤

1. 读 `state.yaml` 和 `log.md` 最后两条；读设计文档对应章节。
2. 校验工作区：
   ```bash
   git status --short
   git rev-parse HEAD
   git branch --show-current
   ```
   `last_commit` 与 HEAD 不一致时先查日志，不要直接改代码。
3. 认领：把 `state.yaml` 的 `current_baton`、`status: in_progress`、`owner`、`branch`、`base_commit`、`started_at` 更新，提交一次 `relay(Bx): claim`。
4. 实施：只改本棒范围；跑对应测试；记录测量数据。禁止顺手改传输/协同/投屏语义。
5. 交接：提交代码后更新 `state.yaml`：
   - `status: ready`、`last_commit`、`tests`、`measurements`、`known_issues`、`next_actions`
   - 下一棒 `status: ready`
   - 追加 `log.md` 一条
   - 提交 `relay(Bx): handoff`
6. 下一棒验证交接物；不满足验收则退回上一棒，状态置 `blocked` 并写 `blockers`。

## 状态机

```text
pending ──▶ ready ──▶ in_progress ──▶ ready（交接）──▶ done
                         │
                         └──▶ blocked（写 blockers，不交接）
```

- `in_progress` 且 owner 不是当前执行者：不要抢占；先看日志确认是否超时/失联。
- 阻塞超过 1 天或需要范围决策：在 `log.md` 记录，状态置 `blocked`，等待决策。
- 回滚：`state.yaml` 的 `last_good_commit` 是最后通过验收的提交；失败时回退到该提交并在日志记录原因。

## 提交约定

- 代码提交：`relay(Bx): <一句话>`。
- 状态/日志提交：`relay(Bx): handoff`。
- 按仓库规范加 `Log:` trailer；本线不使用 `PMS`/`multica` 字段。
- 每棒提交前至少跑：
  - PC：对应单元/集成测试 + 构建
  - Android：对应 Gradle 构建 + 仪器/手工测试记录
  - 协议：双端编解码测试 + 旧版本兼容用例

## 交接清单

每次交接必须包含：

- 分支、`last_commit`、`last_good_commit`
- 测试命令与结果
- 测量数据（1080p/1440p CPU、RSS、延迟、切换耗时）
- 已知限制/未覆盖项
- 下一棒的第一个动作
- 是否触发门禁 G1～G4

## 门禁

| 门禁 | 决策 | 责任棒 |
|---|---|---|
| G1 | 进程内嵌 shadow 还是 helper 进程 | B2 前，B1 记录 |
| G2 | 会话隧道为默认；直连仅作预案 | B4 前，B1 记录 |
| G3 | 1080p/1440p 性能是否达标 | B6 前，B5 记录 |
| G4 | GO/NO-GO 进入 P1 | B1 结束 |

## 新会话恢复

1. `git switch feature/phone-control-pc`（或 `state.yaml` 的 `branch`）。
2. 读 `state.yaml`，确认 `current_baton` 和 `status`。
3. 读 `log.md` 最后两条，确认没有未记录的阻塞。
4. 校验 HEAD 与 `last_commit`。
5. 按“接力步骤”认领下一棒。

## 禁止项

- 不建 multica 任务；不以聊天记录作为交接依据。
- 不做 4K、剪贴板、音频、多屏、公网穿透。
- Wayland 只走 treeland 0.12.2 原生链路；Weston、XWayland、uinput 不作为产品路径。
- 不改 `APPLY_PROJECTION` 语义；不动文件传输/PC-PC 协同路径。
- 不在 LAN 上使用 shadow `-auth`。
- 不把未通过验收的棒次标记为 `ready`。
