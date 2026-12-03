+++
id = "phone-control-wayland-treeland-plan-20261202"
title = "Phone Control PC: Treeland 0.12.2 Native Wayland Implementation Plan"
status = "w4-done-w5-pending"
doc_version = "0.4"
audience = ["developers", "architects", "qa"]
last_updated = "2026-12-02"
tags = ["phone", "wayland", "treeland", "freerdp", "remote-control", "plan"]
+++

# 手机控制 PC：Treeland 0.12.2 原生 Wayland 实施计划

## 1. 目标与范围

目标态只有一个：**treeland 0.12.2 原生 Wayland** 下的手机控制 PC，完整替换当前 X11 shadow 后端。

- 采集：treeland 原生 capture 协议（`ext_image_copy_capture` 优先，`wlr-screencopy` 兜底），不经过 X11/XWayland/Weston。
- 键盘：`zwp_virtual_keyboard_manager_v1`（treeland 0.12.2 已暴露）。
- 指针：**treeland/waylib 补丁新增 `zwlr_virtual_pointer_manager_v1`**；不使用 uinput。
- 集成：dde-cooperation 内实现自定义 FreeRDP `rdpShadowSubsystem`，复用现有 RDP 端口/认证/隧道/状态机/UI。
- X11 路径保留，运行时按平台选择后端，不影响现有 X11 功能。

**不设产品中间阶段**：不引入 Weston、XWayland、uinput、treeland-debug 作为降级路径；W0–W5 只是依赖构建与验证顺序，不是分批交付的过渡产品。

## 2. 实施环境与方式（已确认）

| 项 | 约定 |
|---|---|
| 测试环境 | 测试机 `uzero@10.8.15.62`（UOS V25），SSH 密钥登录；sudo 凭据由用户提供，**不写入仓库/文档** |
| 源码方式 | 上游 0.12.2 栈 + **fork 源码**：在测试机 `~/work/repo/treeland` 维护 treeland fork（分支 `feature/phone-control-virtual-pointer`），依赖源码在 `~/work/fork/`；treeland 补丁分支，waylib 补丁落在 treeland 内嵌的 `waylib/`；ddm、dde-wlroots、treeland-protocols 尽量使用上游 tag，除非构建必须打补丁 |
| 构建产物 | 按 ddm → dde-wlroots → treeland-protocols → treeland 顺序构建；.deb 统一放 `~/work/fork/dist/`；安装前保留 0.11/0.7/0.4 回滚包 |
| 安装方式 | `dpkg -i` 安装二进制包到系统（或 `cmake --install` 做临时验证，最终以 .deb 为准） |
| 自动化环境 | 默认使用 **headless treeland**（`WLR_BACKENDS=headless` + 私有 `XDG_RUNTIME_DIR`/DBus），不碰 :0，不影响 AT |
| 真实会话 | 需要真实 treeland 会话验收时，**由用户手动切换会话**；agent 不自动切换 :0。切换前 agent 告知用户，并确认 AT 已停止/允许切换 |
| 禁止项 | Weston、XWayland 中间方案、uinput、treeland-debug 作为产品通道 |

**会话切换约定**：headless 阶段 agent 自行完成；需要验真实 DRM 会话、DDM 登录、真实多应用窗口时，agent 先在 headless 做到可复现，再向用户发出“请手动切换到 treeland”的请求，得到确认后再要求用户操作。agent 不执行 `loginctl`/VT 切换/停止 X11 会话等动作。

## 3. 版本矩阵与前置依赖

| 组件 | 目标 | 测试机现状 | 处理 |
|---|---|---|---|
| treeland | **0.12.2**（源码，`CMakeLists.txt` VERSION 0.12.2） | 0.11.0 | fork 源码构建 |
| treeland-protocols | **>= 0.9.0**（当前上游 clone 0.9.1） | 0.7.0 | 源码构建 |
| waylib | **0.6.13**，treeland 内嵌（`WITH_SUBMODULE_WAYLIB=ON`） | — | 不单独安装 |
| dde-wlroots | **0.20.2 静态库**（build-only） | `dde-wlroots-dev` 不在仓库 | 源码构建 |
| ddm / libddm | **libddm-dev >= 0.5.0**；runtime 推荐 ddm >= 0.5.0 | 0.4.0 | 源码构建/升级 |
| Qt | >= 6.8.0 | 6.8.0 dev 已装 | 满足 |
| FreeRDP | 3.22（dde-cooperation 现有） | 3.22 | 满足 |
| treeland-protocols 依赖声明 | `find_package(TreelandProtocols 0.9.0)`（`CMakeLists.txt:192`） | — | 0.9.1 可满足 |

**构建顺序（硬依赖）**：

1. ddm 0.5.0 / libddm-dev（仓库只有 0.4.0）
2. dde-wlroots 0.20.2 → `dde-wlroots-dev`（静态库，build-only；`cmake -S . -B build -G Ninja -DCMAKE_INSTALL_PREFIX=/usr`，`dpkg-buildpackage -b`）
3. treeland-protocols 0.9.1（`LANGUAGES NONE`，安装 XML/CMake config）
4. treeland 0.12.2 + 虚拟指针补丁（`-DWITH_SUBMODULE_WAYLIB=ON -DTREELAND_FETCH_DDE_WLROOTS=OFF -DTREELAND_INSTALL_DEV=OFF`；依赖已安装的 `dde-wlroots-dev`）
5. 运行包：`treeland`、`treeland-data`、`treeland-wayland-session`、`treeland-wallpaper-factory`；ddm >= 0.5.0 为推荐运行依赖

构建建议在干净 chroot/容器内完成，测试机只安装二进制包，避免污染 AT 所用的 X11/LightDM 环境；保留回滚包。

## 4. 能力矩阵（0.12.2 源码 + 0.11 headless 实测）

| 能力 | 结论 | 依据 |
|---|---|---|
| 屏幕采集 | ✅ 原生可用 | 0.12.2 `src/session/sessionprotocols.cpp:249-251` 挂载 `zwlr_screencopy_manager_v1`、`ext_image_copy_capture_manager_v1` + output source；0.11 headless 实测存在这些 globals |
| 键盘注入 | ✅ 原生可用 | `zwp_virtual_keyboard_manager_v1` per-session attach（`src/session/sessionseatmanager.cpp:107-122`）；`WInputMethodHelper::handleNewVKV1` 把 `wlr_virtual_keyboard_v1` 作为 `WInputDevice` attach 到客户端指定的 seat（`waylib/src/server/protocols/winputmethodhelper.cpp:441-469`） |
| 指针注入 | ❌ 需补丁 | 0.12.2 无 `zwlr_virtual_pointer_manager_v1`；`treeland_input_manager_v1` 只做设备配置，明确不含 virtual-pointer/keyboard |
| headless 测试 | ✅ | `WLR_BACKENDS=headless` 可跑真实 treeland；0.11 已验证，0.12.2 部署后复验 |
| treeland-debug | ⚠️ 仅诊断 | release 下 debug socket root-only（chmod 0000 + polkit），不作为产品路径 |

## 5. 架构

```text
手机 ──隧道──▶ dde-cooperation
                  │
                  └─ FreeRDP Shadow（复用认证/端口/隧道/状态机/UI）
                       └─ WaylandShadowSubsystem（新增，替换 X11 subsystem）
                            ├─ ext-image-copy-capture（主）/ wlr-screencopy（备）
                            │     └─ wl_shm 帧 ──▶ server->surface ──▶ RDP 编码
                            ├─ zwp_virtual_keyboard ──▶ treeland seat
                            └─ zwlr_virtual_pointer（treeland 补丁）──▶ treeland seat
```

## 6. treeland 补丁设计（指针）

关键事实：dde-wlroots 0.20.2 中 `wlr_virtual_pointer_v1` 内嵌 `struct wlr_pointer`（含 `wlr_input_device base`），`wlr_pointer_init` 设 `WLR_INPUT_DEVICE_POINTER`；waylib 的 `WSeat::attachInputDevice` → `WCursor::attachInputDevice` → `wlr_cursor_attach_input_device` 会自动处理 motion/absolute/button/axis/frame，`QWlrootsIntegration` 会为 pointer 创建 `QPointingDevice`。因此补丁不需要手写事件转发，**复用虚拟键盘的 attach 模式**即可。

### 6.1 waylib：`WVirtualPointerManagerV1`

- 模板：`waylib/src/server/protocols/private/wvirtualkeyboardv1_p.h/.cpp`
- interface：`zwlr_virtual_pointer_manager_v1`
- `create()`：`wlr_virtual_pointer_manager_v1_create(server->handle())`，监听 `events.new_virtual_pointer`
- 信号需携带 `suggested_seat` / `suggested_output`（`wlr_virtual_pointer_v1_new_pointer_event` 是栈上事件，处理器必须立即取值）
- 构建：`waylib/src/server/CMakeLists.txt:209/380/542` 对应位置加入源文件/私有头

### 6.2 treeland：`SessionSeatManager` 接入

- 位置：`src/session/sessionseatmanager.cpp:107-122`（`createInputMethodProtocols`，建议改名 `createInputProtocols`）
- attach `WVirtualPointerManagerV1`，连接 `newVirtualPointer`
- 处理器（镜像 `WInputMethodHelper::handleNewVKV1`）：

```cpp
WSeat *seat = suggestedSeat ? WSeat::fromHandle(suggestedSeat) : fallbackSeat();
if (!seat && !m_seats.isEmpty())
    seat = m_seats.first();
if (!seat)
    return;
auto *device = new WInputDevice(&vp->pointer.base, true);
m_virtualPointers.append(device);
seat->attachInputDevice(device);
// 监听 vp->pointer.base.events.destroy：
//   seat->detachInputDevice(device); m_virtualPointers.removeOne(device); delete device;
```

- 析构时清理 `m_virtualPointers`（参照 `WInputMethodHelper` 的 virtualKeyboards 清理）
- 绝对坐标：客户端发送 `x, y, x_extent, y_extent`；wlroots 归一化后由 `wlr_cursor` 映射到 layout。首版单主屏、scale=1，`x_extent/y_extent = 输出分辨率`
- 安全：treeland 已暴露 virtual keyboard 与 screencopy；增加虚拟指针与现有模型一致。发布前建议加 gate（`wp_security_context` 白名单或 treeland dconfig 开关），PoC 可先无条件暴露并记录风险

预计补丁规模：waylib 新增类 + treeland 接入与生命周期，约 100–150 行（不含构建/打包）。

## 7. FreeRDP Wayland subsystem 设计

FreeRDP 侧不改本体：`shadow_subsystem_set_entry(pfnShadowSubsystemEntry)`（`freerdp/server/shadow.h:310-311`）注册自定义 subsystem；`shadow_subsystem_frame_update` 由 `libfreerdp-shadow3` 导出；`shadow_server_init` 先调 subsystem `Init`（可设置 monitors），`shadow_server_start` 才创建 surface（`shadow_screen.c:40-90`）。

### 7.1 模块

| 模块 | 职责 |
|---|---|
| `waylandshadowsubsystem.{h,cpp}` | `RDP_SHADOW_ENTRY_POINTS` New/Free/Init/Uninit/Start/Stop/EnumMonitors；`Init` 连接 Wayland、枚举 `wl_output`、设置 `numMonitors/monitors/virtualScreen`；`Start` 启动事件线程；`New` 设置输入回调，**不覆盖 Authenticate** |
| `waylandcapture.{h,cpp}` | `ext_image_copy_capture`（主）/ `wlr-screencopy`（备）；`wl_shm` 双缓冲；按 `captureFrameRate` 节流；拷贝到 `server->surface`；全帧/脏矩形比较后 `shadow_subsystem_frame_update` |
| `waylandinput.{h,cpp}` | 虚拟键盘（keymap、scancode→evdev、Unicode spare keycode）；虚拟指针（motion_absolute/motion/button/axis/frame）；输入事件队列 |

### 7.2 关键实现点

- 采集格式优先 `XRGB8888` / `PIXEL_FORMAT_BGRX32`；处理 stride、y-inverted；光标首版不叠加（手机端自绘指针）。
- 键盘：xkbcommon 生成默认 US keymap；RDP scancode → Linux evdev keycode 静态表（含 0xE0 扩展键）；Unicode 复用 X11 的 spare-keycode + 临时 keymap 思路；中文/IME 单独测。
- 指针：绝对坐标带 `x_extent/y_extent = 输出宽高`；相对移动、按键、滚轮、frame 批量发送。
- 线程：FreeRDP 输入回调在 shadow server 线程，不直接调 libwayland；用无锁队列/eventfd 投递到 Wayland 事件线程统一发送。采集线程同属该事件线程，`shadow_subsystem_frame_update` 在其上调用。
- 生命周期：`Start` 等待首帧；`Stop` 停线程/销毁对象/断开 display；100 次 start/stop 无 fd/线程泄漏。

## 8. dde-cooperation 集成

- `src/lib/cooperation/core/net/control/freerdpshadowserver.cpp`
  - `:341-360` `backendAvailable()`：改为后端探测
    - `platformName()=="xcb"` + `DISPLAY` → X11
    - `platformName()=="wayland"` + `WAYLAND_DISPLAY` → 临时连接检查 treeland 关键 globals（capture、virtual keyboard、virtual pointer）；缺失返回 `CONTROL_UNSUPPORTED` 并记录 reason
  - `:419`：按后端选择 `shadow_subsystem_set_entry_builtin("X11")` 或 `shadow_subsystem_set_entry(&waylandEntry)`
  - `:535`：`UnicodeKeyboardEvent` 的 XTest 覆盖只在 X11 设置；Wayland 交给新 subsystem
  - 错误码复用 `CONTROL_UNSUPPORTED`，不新增 205–208 协议字段；具体缺失项写日志/UI reason
- X11 路径与现有测试完全保留；新增 `ENABLE_WAYLAND_SHADOW`（Linux）构建开关。

## 9. 测试与验收

### 9.1 环境

- 自动化：测试机 headless treeland 0.12.2，私有 runtime/DBus，不碰 :0。
- 真实会话：用户手动切换到 treeland；agent 提前告知并确认 AT 已停止；不自动切 VT。

### 9.2 测试矩阵

- 采集：1080p/1440p、静态/全屏变化、帧率/CPU/RSS、y-inverted/stride。
- 键盘：字母、组合键、Ctrl/Alt/Shift、功能键、中文/IME、Unicode。
- 指针：绝对/相对移动、左/右/中键、滚轮、点击 treeland 客户端按钮。
- 生命周期：100 次 start/stop、客户端带连接停止、App 退出、断线重连。
- 兼容：X11 全量回归；205–208 协议不变；旧客户端。
- 安全：能力探测拒绝非 treeland Wayland；虚拟指针 gate（如启用）；无 root helper。

### 9.3 验收标准（建议）

1080p 16fps 稳定 30min；输入延迟 <100ms；1440p 可用并记录余量；100 次 start/stop 无 fd/线程泄漏；X11 测试全绿；无 uinput/root 依赖。

## 10. 实施顺序（依赖/验证顺序，非产品阶段）

| 棒次 | 内容 | 依赖 | 粗估 |
|---|---|---|---|
| W0 | 0.12.2 依赖栈构建/安装：ddm 0.5、dde-wlroots 0.20.2、protocols 0.9.1、treeland 0.12.2；headless 冒烟 + globals 枚举 | 测试机/构建 chroot | 4–6 天 |
| W1 | treeland 虚拟指针补丁：waylib 类 + SessionSeatManager 接入 + 打包；协议探针验证 motion/absolute/button/axis | W0 | 3–5 天 |
| W2 | WaylandShadowSubsystem：骨架/lifecycle + capture（screencopy/ext-image-copy-capture）+ surface；headless 采集验证 | 可与 W0/W1 并行（0.11 headless 开发） | 8–10 天 |
| W3 | 键盘/Unicode + 指针客户端；headless E2E | W2、W1 | 6–8 天 |
| W4 | App 后端选择/能力探测/错误提示；X11 回归 | W3 | 4–6 天 |
| W5 | 真实 treeland 会话验收：1080p/1440p、30min soak、100 次 start/stop、重连、性能、安全 gate、X11 回归 | W4 | 8–10 天 |

总计约 5–7 周；所有棒次都指向同一目标态，不交付 Weston/XWayland/uinput 过渡版本。

## 11. 风险与待确认

| 风险 | 影响 | 缓解 |
|---|---|---|
| 0.12.2 依赖栈（ddm 0.5、dde-wlroots-dev、protocols 0.9.1 不在仓库） | 部署延期，最高风险 | W0 先做；干净 chroot/容器；源码构建 + 回滚包 |
| 虚拟指针安全面 | 任意 session 客户端可控制指针 | 发布前加 `wp_security_context`/dconfig gate；安全评审 |
| `ext-image-copy-capture` 是 staging 协议 | 上游 API 可能变化 | `wlr-screencopy` 备路径；抽象 capture backend |
| Unicode/IME 映射 | 中文/emoji 可能不完整 | 复用 X11 spare-keycode；单独测试矩阵 |
| 性能/延迟 | 1080p/1440p CPU 可能偏高 | 16fps + 全帧 diff 起步；后续脏矩形/双缓冲优化 |
| 多屏/缩放/光标 | 首版未覆盖 | 明确单主屏/scale=1/手机端画指针；后续补 |
| 上游接受度 | 补丁可能不能进 waylib/treeland | UOS fork 维护；同时提交上游 MR |
| 0.12.2 本地补丁差异 | 文件行号/结构可能不同 | 以实际 0.12.2 源码复核落点 |
| FreeRDP 内部符号 | `shadow_subsystem_frame_update` 非安装头文件 | 3.22 已导出；加编译/运行期校验，必要时本地声明 |

**待确认**：

1. ddm 0.5.0 源码/包是否已有（W0 硬前置）。
2. 虚拟指针安全策略：首版无条件暴露，还是从一开始加 security context/config gate。
3. 首版范围确认：单主屏、scale=1、不采集远端光标。
4. 补丁策略：UOS fork 维护，还是先提 waylib/treeland 上游 MR。
5. 测试机部署方式：chroot/容器构建 + 二进制包，是否需要保留回滚包。

## 12. 执行方式建议

**推荐：本地 relay 接力，不使用 multica 作为主线。**

理由：

1. 关键路径是环境构建与调试（4 个上游组件、版本冲突、treeland 补丁编译、协议探针、headless/真实会话），需要 SSH 登录、看日志、改代码、重试；multica 任务无法交互调试。
2. 本目录既有 phone-control 线已经采用本地 relay（`state.yaml` + `log.md` + 交接协议），并明确“不建 multica 任务”；沿用同一套协议，上下文和回滚成本最低。
3. 任务周期约 5–7 周，跨多个会话；relay 的 handoff/journal 能保存当前棒次、构建产物、测量与阻塞，避免上下文丢失。
4. multica 适合接口冻结后、可独立验收的并行子任务（例如 capture backend、keyboard mapping、UI 文案）；可在 W4 之后按需拆单，但不适合当前主线。

建议以本文件为 W0–W5 的计划源，按既有 relay 协议维护 `state.yaml`/`log.md`；每棒交接更新构建产物、测试命令、测量数据和下一步。若采用 `session-relay` skill，则在 `.relay/PLAN.md` 中登记同一组棒次与门禁。

## 13. 实施进展（2026-12-02，headless）

状态：**W0–W4 已在测试机 headless treeland 0.12.2 上完成；W5 真实会话待用户手动切换后验收。**
本轮改动尚未提交到仓库（工作区 `feature/phone-control-pc` 为 dirty 状态）。

### W0 依赖栈

- 测试机私有前缀：`~/work/fork/prefix`；源码：`~/work/repo/treeland`（fork，旧路径 `~/work/fork/treeland` 保留 symlink）、`~/work/fork/{dde-wlroots,dde-coop}`。
- 已构建/安装：ddm 0.5.0、dde-wlroots 0.20.2.1、treeland-protocols 0.9.1、treeland 0.12.2（内嵌 waylib）。
- 启动方式：`WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 QT_QUICK_BACKEND=software`，私有 `XDG_RUNTIME_DIR` + `dbus-run-session`，不触碰 :0。
- headless 输出：`HEADLESS-1`，1280x720；已枚举 `zwlr_screencopy_manager_v1` v3、`ext_image_copy_capture_manager_v1`、`zwp_virtual_keyboard_manager_v1`、补丁后的 `zwlr_virtual_pointer_manager_v1` v2。

### W1 treeland 虚拟指针补丁

- waylib 新增 `WVirtualPointerManagerV1`（`waylib/src/server/protocols/private/wvirtualpointerv1.{h,cpp}`），并在 `waylib/src/server/CMakeLists.txt`、`wlr_all.h` 接入。
- treeland `SessionSeatManager` 创建 manager、监听 `newVirtualPointer`，把 `wlr_virtual_pointer_v1` 包装为 `WInputDevice` 并 attach 到 seat；销毁时 detach/delete。
- 协议探针 `vp-probe` 成功；`vp-click` 可移动/点击。
- 修正 waylib `WCursor::detachInputDevice()` 在 detach 后调用 `wlr_cursor_map_input_to_output()` 产生的 “not found in this cursor” 错误：本实现不做单设备输出映射，直接去掉多余 unmap。
- 清理了调试期间在 `WSeat`/`EventItem`/`CompositorInputFilter` 加的日志，补丁只保留正式逻辑。
- 补丁提交：treeland fork `feature/phone-control-virtual-pointer` @ `cb0c0b4`（waylib + SessionSeatManager + WCursor）。

### W2 WaylandShadowSubsystem + 采集

- 新增 `waylandconnection`、`waylandcapture`、`waylandinput`、`waylandshadowsubsystem`；`freerdpshadowserver.cpp` 在非 xcb 平台注册自定义 subsystem；CMake 用 `wayland-scanner` 生成协议代码并定义 `ENABLE_WAYLAND_SHADOW`。
- 实测链路：headless treeland → `wlr-screencopy` → `wl_shm`（XRGB8888，1280x720，stride 5120）→ `shadow_capture_compare_with_format`/`freerdp_image_copy_no_overlap` → `shadow_subsystem_frame_update` → `xfreerdp3` 客户端完整显示应用界面。
- 修掉的真实缺陷：
  1. `wl_output` 绑 v4 但监听器只有 4 个回调，compositor 发 `name` 时 libwayland 因 NULL listener slot abort；改为绑 v3（本实现不需要 name/description）。
  2. `onBufferDone` 没有发 `zwlr_screencopy_frame_v1.copy`，采集永远停在 buffer 阶段；已补。
  3. 在 `surface->lock` 内调用 `shadow_subsystem_frame_update()`，客户端消费通知时等锁，首帧即死锁；改为锁内 compare/copy + union，解锁后 publish，再重新加锁清 invalidRegion（对齐 X11 subsystem）。
- 当前采集只实现 `wlr-screencopy`；`ext-image-copy-capture` 已绑定但尚未作为主路径实现。单输出、未叠加光标。

### W3 输入 E2E

- 虚拟指针：`vp-click` 在 pointer 创建后等待 300 ms 再发 motion/button，应用从“电脑协同”切到“手机协同”；证明 `WCursor → WSeat → wl_pointer` 全链路可用。注意：若在创建 pointer 的同一批请求里立刻发 button，客户端还没收到 capabilities/绑定 `wl_pointer`，button 会被丢弃；这是测试探针的时序问题，产品输入发生在绑定之后。
- 虚拟键盘：RDP scancode 映射实测正确：`a → xkb 38/evdev 30`、`F4 → 70/62`、`Alt → 64/56`；应用 `wl_keyboard.key` 收到对应 keycode。
- Unicode：US keymap 直接复用；中文等布局外字符用临时 keymap 把 `<I255>` 映射到 Unicode keysym，上传后 flush/roundtrip 再发 key，最后恢复原 keymap。实测在搜索框输入 `中`（U+4E2D）成功。
- RDP 鼠标输入已到达 `WaylandInput::sendMouse()` 并可注入；但测试用 `xfreerdp3` + Xvfb 的 XTest motion 出现 y 恒为 0 的客户端侧坐标异常，未能在本环境完成 RDP 鼠标点击应用的闭环。真实 Android FreeRDP 客户端坐标正常，留 W5 真机复核。

### W4 App 后端选择与 X11 回归

- `FreeRdpShadowServer::backendAvailable()`：平台为 `xcb` 时要求 `DISPLAY`；平台为 `wayland*` 时要求 `WAYLAND_DISPLAY` 并打开独立连接探测 capture + seat + virtual keyboard + virtual pointer，缺任何一项都返回可读原因；其他平台报 `unsupported platform`。
- `FreeRdpShadowServer::start()`：只在 Wayland 平台注册自定义 subsystem，X11 仍用 `shadow_subsystem_set_entry_builtin("X11")`；XTest Unicode 覆盖只在 X11 安装，Wayland 由 subsystem 自己处理。
- `subsystemInit()` 同步要求 capture + input，避免 `shadow_server_start()` 已返回成功、异步线程才发现无输入协议；`WaylandInput::init()` 现在要求 keyboard/keymap/pointer 全部创建成功，不再静默降级为只能看不能控。
- 生命周期修正：FreeRDP 在 drained clients 之前就调用 subsystem `Stop`，客户端线程仍可能投递输入；把 capture/input/connection 的销毁从采集线程和 `Stop` 移到 `subsystemUninit()`，`Stop` 只负责 join 采集线程，避免 use-after-free。
- 采集加固：`buffer_done` 时若 shm buffer 创建失败，主动结束该帧而不是永久 pending；鼠标滚轮按 RDP flags 低字节（120/格）换算 Wayland axis，不再固定 ±10。
- 构建：Wayland 后端在 `build-wayland` Release 全量构建通过；`tests/coop/CMakeLists.txt` 补上 `X11/Xtst` 链接（`freerdpshadowserver.cpp` 的 XTest Unicode 路径需要），并在 Linux 上把 Wayland 源码/生成协议编译进 `coop_tests`，使 205 接受/拒绝路径可在 Wayland 测试。
- App 级 205/206：`PhoneControlManagerTest.AcceptPathPublishesComplete206` 在 headless treeland 0.12.2 下通过（真实 `PhoneControlManager` → `FreeRdpShadowServer` → 206 完整字段）；`ValidRequestWithoutBackendRejects206` 在无 seat 的系统 treeland 0.11 下通过，实际 206 为 `{"error":4,"detail":"wl_seat missing","flag":32}`。
- 边界用例发现并修复：RDP 客户端断开后重连时画面全黑。原因是 FreeRDP 在 client activate 时向 subsystem `MsgPipe->In` 投递 `SHADOW_MSG_IN_REFRESH_REQUEST_ID`，Wayland 采集线程没有泵消息，屏幕无变化时不会重新发布 surface。现在每轮采集循环非阻塞 `MessageQueue_Peek`，收到 refresh request 直接 `shadow_subsystem_frame_update()`；修复后首连、断线重连均能拿到完整画面（截图验证）。

### 产物与限制

- 测试机：`~/work/repo/treeland`（源码）、`~/work/fork/prefix`（treeland/waylib）、`~/work/fork/dde-coop/build-wayland`（dde-cooperation）、`~/tmp/treeland-0122/{harness,probe,shadow-config}`（验收 harness/探针）。
- 生命周期：headless 下最终代码 `harness --cycles 100` 完成 **100/100** 次 start/stop，无失败；fds 22–23、threads 5–6，无持续泄漏。
- X11 回归：同一 `FreeRdpShadowServer` 在 `DISPLAY=:99 QT_QPA_PLATFORM=xcb` 下仍走 X11 builtin subsystem；`xfreerdp3` 在 :98 收到 Xvfb 的 red root + xmessage 画面，`RDP client connected: "test"`。
- 测试：`coop_tests` 632 项 **623 通过 / 9 跳过 / 0 失败**；跳过项为需要 `COO_TEST_FREERDP=1` 的真实 shadow 套件。在 `DISPLAY=:99` 下单独跑 `FreeRdpShadowServerTest.*` + `PhoneControlManagerTest.AcceptPathPublishesComplete206`，**9/9 通过**。
- 能力探测：headless treeland 0.12.2 上 `backendAvailable()` 为 `true`；系统 treeland 0.11 headless（无 seat）上为 `false "wl_seat missing"`，证明缺少输入能力时 App 会在 205 阶段拒绝（准确文案需有 seat 的真实 0.11 会话复验）。
- 真实会话（2026-12-03）：DDM 启动原生 Treeland session 5（wayland/Treeland，tty2，1920x1080）。真机手机 205→206 成功（`error=0`、`rdp`、1920x1080@30），FreeRDP 客户端激活，桌面变化时隧道帧字节增长。
- 真机输入问题与修复：手机鼠标始终在屏幕顶部左右移动。gdb 跟踪确认 `onMouse y=561 → postMouse y=561 → sendMouse y=0`；根因是 `WaylandInput::postMouse()`/`postExtended()` 把 y 写入 `Event.dx`，`dispatch()` 读取 `Event.dy`。修复后新增 `WaylandInputTest` 4 个回归用例（4/4 通过），重建并在真实会话重启后用户确认点击与键盘输入正常。
- UI 真机复核：确认框样式与系统通知正常，但首次位置不在应用窗口中间。根因是对话框没有父窗口（Wayland 合成器自行放置）且构造期用 `adjustSize()` 之前的尺寸算居中偏移。修复：`showConfirm()` 传入 `QApplication::activeWindow()` 作为父窗口，`ControlConfirmDialog::showEvent()` 在首次布局完成后用 `frameGeometry()` 居中；用户复测确认对话框居中、样式与投屏一致、通知正常。
- 测试：全量 `coop_tests` **637 项 628 通过 / 9 跳过 / 0 失败**；新增通知动作回归 `StatusNotificationDisconnectActionStopsControl`。
- 未完成：207 切回、30 min soak、重连、虚拟指针安全 gate、打包。物理输出仅 1920x1080，1440p 只能 headless 补测。
- .deb 已由用户系统安装（2026-12-03）：treeland 0.12.2、treeland-data 0.12.2、treeland-protocols 0.9.1、treeland-wallpaper-factory 0.12.2、treeland-wayland-session 0.12.2、dde-wlroots-dev 0.20.2.1、ddm/libddm 0.5.0。当前 DDM active、LightDM inactive；回滚包保留在 `~/work/fork/rollback/`。
- 真实会话切换（用户手动，agent 不执行）：本次由用户通过 DDM 切到原生 Treeland；LightDM 的 **Treeland User** 入口仍可作手动回退（`treeland.desktop` 为 Hidden，weston 不用）。登录后检查 `XDG_SESSION_TYPE=wayland`、`WAYLAND_DISPLAY=treeland.socket`、`XDG_CURRENT_DESKTOP=Treeland`。
- **系统二进制注意**：`/usr/bin/dde-cooperation` 仍是旧包 1.5.5，无 Wayland 后端；真实会话中运行的是 `~/work/fork/dde-coop/build-wayland/src/apps/dde-cooperation/dde-cooperation`（已确认含 screencopy/virtual-pointer 符号且 RUNPATH 指向 build-wayland 的 core），后续需打包替换。
- 下一步：完成 207 切回、30 min soak、重连、安全 gate 与打包/回滚验证。

## 14. 参考

- treeland 0.12.2：`CMakeLists.txt:3-4`、`:29-33`、`:192`；`debian/control`（`libddm-dev >= 0.5.0`、`dde-wlroots-dev`）
- 采集挂载：`src/session/sessionprotocols.cpp:249-251`
- 输入协议：`src/session/sessionseatmanager.cpp:107-122`；`waylib/src/server/protocols/winputmethodhelper.cpp:441-469`
- waylib 路由：`waylib/src/server/kernel/wseat.cpp:708/964`；`wcursor.cpp:653`；`platformplugin/qwlrootsintegration.cpp:121-163`
- dde-wlroots 0.20.2：`types/wlr_virtual_pointer_v1.c`、`include/wlr/types/wlr_pointer.h`
- App：`freerdpshadowserver.cpp:341-360`、`:419`、`:535`
- FreeRDP：`shadow.h:310-311`、`shadow_subsystem.c:291`、`shadow_server.c:729/1029`、`shadow_screen.c:40-90`
