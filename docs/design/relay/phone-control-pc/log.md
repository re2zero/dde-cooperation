# 接力日志

## 2026-11-27 — B0 初始化

- 范围：X11，1920×1080 / 2560×1440；4K、Wayland、剪贴板、音频、多屏、公网穿透不做。
- 架构：`RemoteControlServer` + FreeRDP Shadow（进程内嵌或 helper，G1 决定）+ 会话隧道 + aFreeRDP。
- 未创建 multica 任务；本目录为唯一交接状态。
- B1 `ready`；B2/B3/B4 `pending`。
- 预研基线：1080p 静态 23%、全屏变化 168%；1440p 静态 57%；4K 445%、RSS 850 MB。
- 基于 `master` 60c9b48c 创建分支 `feature/phone-control-pc`，提交设计文档与接力协议。
- 下一会话从 `state.yaml` 的 `current_baton: B1` 开始，先认领再改代码。
