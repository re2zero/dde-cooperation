# treeland 侧补丁（手机控制 PC · 虚拟指针）

本目录保存手机控制 PC 在 **treeland 0.12.2 原生 Wayland** 链路上对 treeland 侧的
全部源码改动。除本补丁外，ddm / dde-wlroots / treeland-protocols 均使用上游源码，
未打补丁；dde-cooperation 的 Android 客户端在 Wayland 工作中没有改动。

## 来源

| 项 | 值 |
|---|---|
| 测试机源码 | `uzero@10.8.15.62:~/work/repo/treeland` |
| 分支 | `feature/phone-control-virtual-pointer` |
| 上游基线 | treeland 0.12.2 源码导入（root commit `17925e8`，`chore: bump version to 0.12.2`） |
| 补丁提交 | `cb0c0b4`，`feat: expose virtual pointer protocol for phone control` |
| 补丁文件 | `0001-feat-expose-virtual-pointer-protocol-for-phone-control.patch` |
| SHA-256 | `de7bec5bf84036c795c677291256adb5ced1c33dc8f0cf3e84dd7cab0751e3c3` |
| 规模 | 7 个文件，+156 / −1 |

## 改动范围

补丁只改 **treeland 仓库**（含其内嵌的 `waylib/` 子目录）：

- `waylib/src/server/protocols/private/wvirtualpointerv1.{h,cpp}`（新增）：
  `WVirtualPointerManagerV1` 包装 `wlr_virtual_pointer_manager_v1`，对外暴露
  `zwlr_virtual_pointer_manager_v1`。
- `waylib/src/server/CMakeLists.txt`、`waylib/src/server/kernel/wlr_all.h`：
  注册新源文件/私有头，引入 `wlr_virtual_pointer_v1.h`。
- `src/session/sessionseatmanager.{h,cpp}`：把新虚拟指针作为 `WInputDevice`
  attach 到 `suggested_seat`（不可用时回退到默认 seat），并在析构时清理。
- `waylib/src/server/kernel/wcursor.cpp`：`detachInputDevice()` 不再调用
  `wlr_cursor_map_input_to_output(..., nullptr)`（设备已 detach，wlr 会告警）。

**未修改**：ddm 0.5.0、dde-wlroots 0.20.2（源码 tarball 构建，无 git 仓库）、
treeland-protocols 0.9.1 均为上游代码；dde-cooperation 的 `android/` 在 Wayland
工作中零改动（分支里的 Android 提交 `69fbf07b` 属于更早的 IME/放大镜需求）。

## 应用与构建

```bash
# 1) 取 treeland 0.12.2 上游源码，初始化为 git 仓库（或使用同基线 fork）
git am 0001-feat-expose-virtual-pointer-protocol-for-phone-control.patch

# 2) 先安装 dde-wlroots 0.20.2（静态库，build-only）
#    以及 ddm/libddm >= 0.5.0、treeland-protocols 0.9.1
cmake -S . -B build -G Ninja \
  -DWITH_SUBMODULE_WAYLIB=ON \
  -DTREELAND_FETCH_DDE_WLROOTS=OFF \
  -DTREELAND_INSTALL_DEV=OFF
cmake --build build -j16
cmake --install build

# 3) 运行包：treeland、treeland-data、treeland-wayland-session、treeland-wallpaper-factory
```

## 验证

- `vp-probe` / `vp-click`：虚拟指针创建/attach 成功，点击可切换应用标签。
- 真实会话：手机 205→206 `error=0`、`service=rdp`、1920×1080@30；FreeRDP 客户端
  激活，键鼠输入到达 PC；`WaylandInputTest` 4/4。
- 能力门禁：无 seat 的 treeland 0.11 headless 上 `backendAvailable=false`
  （`wl_seat missing`），205 阶段即拒绝，不会静默降级。
- 回归：`coop_tests` 637 项 628 通过 / 9 跳过 / 0 失败；X11 backend 9/9。

## 安全说明

PoC 阶段 `zwlr_virtual_pointer_manager_v1` 对会话内所有客户端无条件暴露。发布前需
按安全评审结论增加 gate（`wp_security_context` 白名单或 treeland dconfig 开关）；
详见 `../state.yaml` 的 `archive.known_issues` 与 `../wayland-treeland-plan.md`。
