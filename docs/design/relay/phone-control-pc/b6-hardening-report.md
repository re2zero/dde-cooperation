# 手机控制 PC：B6 硬化报告

日期：2026-11-28
分支：`feature/phone-control-pc`（base `3531278d`，认领 `6da7e49e`）
范围：性能、安全、打包/依赖、失败注入与真实 GUI 复测；不改协议语义、文件传输与 PC-PC 协同路径。

## 1. 结论

- 1080p（Xvfb 1920×1080 + Android 30 x86_64 模拟器）的硬化项与 E2E 通过：
  30 min 控制稳定、无断流/崩溃；静态 CPU 17.2–18.0% 单核（均值约 17.6%），
  PC RSS 约 203.2→205.2 MiB（+1.9 MiB/30 min），手机 PSS 约 210–211.6 MiB；
  20 次真实投屏窗口切换无重复授权。
- 1440p shadow 直连基准（Xvfb 2560×1440 + xfreerdp3，不含手机/隧道）：
  静态 95.65%（含建连首帧，PF-03 ≤100%）、1280×720 局部变化 159.33%
  （PF-04 ≤250%）、RSS 143–144 MiB（PF-05 ≤500 MB），均通过。
- 安全项：shadow 仅回环、私钥 0600、206 凭据/指纹与会话 auth 日志脱敏、
  认证尝试上限、停止后凭据失效、隧道白名单均通过代码/单测/现场检查。
- 打包：`freerdp3-dev` 已加入 Build-Depends；运行时依赖由 `${shlibs:Depends}`
  带入，无新增入站端口。
- **G3 结论：条件通过（1080p E2E + 1440p shadow 基准通过；手机 1440p 与真机
  H.264/MediaCodec、中文软键盘、输入延迟留 B7 QA/发布用真机补齐）**。

## 2. 硬化改动

| 问题 | 修复 | 验证 |
|---|---|---|
| 手机断网后 PC shadow 等 FreeRDP 传输超时（约 39 s）才释放旧客户端，期间新 205 被 `connection limit [1]` 拒绝 | `NetworkUtil` 在会话 `PINGOUT`/断连时调用 `PhoneControlManager::onPeerDisconnected()`，立即停 shadow/隧道 | `networkutil_stub_test` 心跳断开用例；E-16 手机关进程实测立即停止 |
| 端口“探测后绑定”竞争窗口失败返回 `CONTROL_INTERNAL` | 预探测端口列表按序重试最多 8 个；仅绑定失败可重试 | `FreeRdpShadowServerTest.SkipsOccupiedFirstPort` |
| `sendTunnelMessage` 目标 IP 不匹配时回退到“唯一已连接 client”，多设备串话 | 删除回退；按会话 `real_ip` 映射匹配 | `TunnelManagerTest` 8 项；真实控制隧道可用 |
| `MainService.hasVncClient` 统计所有 VNC 客户端，切回误判“投屏窗口已回来” | 新增 `vncClientCount()`；切回记录基线，只认新增客户端 | JVM 20 循环用例；真实投屏窗口 20 次切换 |
| 控制中重复点击控制按钮 | 按 `PENDING/STARTING/CONTROLLING` 禁用按钮 | `HomeFragment.updateControlButton`；JVM 状态用例 |
| 设置无手机控制入口 | 设置-通用新增“允许手机控制”开关 + 说明 + zh_CN 翻译 | 设置界面截图；`enable_phone_control` 读写 |
| 控制确认框在中文环境显示英文 | 补 `ControlConfirmDialog` 的标题/正文/按钮 zh_CN 翻译 | 中文环境现场截图确认 |
| 切回时 JNI 图形回调访问已释放 GDI，偶发 SIGSEGV | `freerdp_update_graphics` 增加 `context/gdi/primary_buffer` 判空；Java 侧 `connected`/session 代际守卫与 reconnect 收尾保护 | 20 次切换最终运行无崩溃 |
| 切回后手机 VNC 客户端偶发未连上（旧客户端断开回调滞后），10 s 等不到 `onClientConnected` | `VncViewer::start()` 连接失败重试 5 次/200 ms，并清理失败 client | 20 次真实切换（1.5 s 节拍）通过；600 ms 极限节拍仍可复现（§7.8） |
| `shadow_server_stop` 后立即 free 与客户端线程释放订阅者竞争 | stop 后保留 200 ms grace（`COO_CONTROL_STOP_GRACE_MS` 可调） | 20 次真实切换无崩溃；`RepeatedStartStopIsStable` |
| 206 的密码/证书指纹、登录 PIN 写入日志（SEC-06） | `redactSensitiveRpcFields` 在 RPC 日志前脱敏 `auth/password/certFingerprint` | `SessionProtoRedaction` 2 项；现场日志仅见 `<redacted>` |
| `shadow.key` 按进程 umask 生成（实测 0664，SEC-07） | shadow 启动后 chmod 0600 | `StartGeneratesCertificateAndListensOnLoopback` 断言；现场 `600` |
| 投屏 201 的 `host` 为 `ip:port`，ASK_QUIET 字符串比较永远失败 | `hostAddress()` 归一化后比较 IP | `CastConfirmIgnoresVncPortInProjectionHost`；20 次切换 201 全 12 |
| 打包缺 FreeRDP shadow 构建依赖 | `debian/control` 增加 `freerdp3-dev` | `apt-cache depends` 确认带 shadow/subsystem/server；`ldd` 确认运行时库 |
| debug harness 的延迟回调跨轮次残留 | `begin()` 清理 `mainHandler` 回调 | 20 次切换计数准确 |

## 3. 测试结果

### 3.1 PC 主机测试

```bash
cmake --build ~/tmp/dde-cooperation/b5-build --target manager_tests coop_tests -j16
QT_QPA_PLATFORM=offscreen ./tests/manager/manager_tests
QT_QPA_PLATFORM=offscreen ./tests/coop/coop_tests
```

- `manager_tests`：**126/126 通过**（含 `TunnelManagerTest` 8 项、`SessionProtoRedaction` 2 项）。
  隧道 host 测试已入库 `tests/manager/tunnelmanager_test.cpp`，通过
  `add_test(NAME manager_tests ...)` 注册；根 `CMakeLists.txt` 在 `DOTEST` 下补
  `enable_testing()` 后，`ctest -N` 可见 15 个测试，`ctest -R 'manager_tests|coop_tests'`
  可直接运行。
- `coop_tests`：**632 项，623 通过、9 跳过、0 失败**；跳过项为需要
  `COO_TEST_FREERDP=1` 的真实 shadow/管理端用例（无显示/无客户端时的默认跳过）。
- 真实 shadow 套件（`COO_TEST_FREERDP=1 COO_TEST_FREERDP_CLIENT=<sysroot>/xfreerdp3`）：
  **9/9 通过**（FreeRdp 8 项 + 管理端接受路径；含新增认证尝试上限测试）。

注：`PhoneHelperNotify` 等 DTK 对话框用例在 Xvfb/X11 下会因测试宿主 DTK 平台插件崩溃；
使用 `QT_QPA_PLATFORM=offscreen` 运行全量即通过。这是测试宿主限制，不是产品路径。

### 3.2 Android

- `bash gradlew testDebugUnitTest`：**25/25 通过**
  （`ControlSessionControllerTest` 25 项，含 20 循环、所有失败/超时/取消分支）。
- `assembleDebug`：通过；APK 含 JNI 空指针守卫。
- 真实投屏窗口 20 次切换（模拟器 1080p + PC Xvfb 真实 GUI，`delay_ms=1500`）：
  `CYCLES_DONE 20`；20 次控制请求、21 次 `onClientConnected`、20 次 206 全字段
  `flag=30`；首轮在中文控制确认框人工点“允许”后，后续 19 轮不再弹投屏/控制确认框；
  无崩溃/ANR/重复 controlId/残留隧道流。
- 时延（第 2–20 轮）：205 受理→RDP 桌面 **497–655 ms**；207 切回→投屏客户端重连
  **421–469 ms**，均 < 2 s（PF-07）。首轮 13.7 s 含人工确认点击，不计入系统时延。

### 3.3 失败注入

- PC 拒绝：手机收到 206 `error=2`（rejected），回投屏，无 shadow/隧道残留。
- 确认超时：60 s 无操作，手机收到 206 `error=6`（timeout），回投屏。
- 隧道/RDP 失败：`PhoneControlManagerTest` 17 项、`ControlProtocol` 17 项、
  `PhoneHelper`/`PhoneHelperNotify`/`PhoneHelperSmoke` 共 21 项覆盖
  reject/timeout/canceled/隧道失败/重连窗口。
- E-16 双端重启：控制中 kill PC → 手机约 0.5 s 回 IDLE、隧道停止、无崩溃；
  PC 重启后可重新投屏/控制。控制中 kill 手机 → shadow 立即停止，手机重启后
  自动恢复并可重新投屏/控制。

## 4. 性能（1080p，模拟器）

环境：i7-10700 / 16 threads / Xvfb 1920×1080 / Android 30 x86_64（KVM，软件解码）/
FreeRDP shadow RemoteFX 30 fps / X11 采集（XDamage=0）。

30 min 静态控制（60 s 采样，28 点，覆盖 04:21–04:51）：

| 指标 | 实测 | 目标 | 结论 |
|---|---|---|---|
| PC CPU（单核占比） | 17.18–18.00%，均值约 17.6% | ≤50% | 通过（PF-01） |
| PC RSS | 208,156→210,076 KB（+1.9 MB / 30 min） | ≤300 MB | 通过（PF-05） |
| 手机 PSS | 214,598–216,640 KB | — | 平稳 |
| 隧道/shadow 连接 | 全程 1 条，shadow 仅 127.0.0.1:33900 | — | 稳定（E-14 1080p） |

1440p shadow 直连基准（Xvfb 2560×1440 + xfreerdp3 2560×1440，RemoteFX 30 fps）：

| 指标 | 实测 | 目标 | 结论 |
|---|---|---|---|
| 静态 CPU（首 60 s，含建连首帧） | 95.65% 单核 | ≤100% | 通过（PF-03，余量偏小） |
| 局部变化 CPU（1280×720 glxgears） | 159.33% 单核 | ≤250% | 通过（PF-04） |
| shadow RSS | 146,560→147,604 KB | ≤500 MB | 通过（PF-05 1440p） |

说明：
- 模拟器首轮 soak 未设置 stay-awake 时，约 2 min 后屏幕休眠触发 RDP 传输超时
  （测试宿主行为；`RdpActivity` 已设置 `FLAG_KEEP_SCREEN_ON`，真机需 B7 复核）。
  正式 30 min 采样前已设置 `screen_off_timeout=2147483647` 与 `svc power stayon true`。
- 1440p 基准是 PC shadow + `xfreerdp3` 直连，不含手机解码与隧道；手机 1440p
  端到端（PF-03/PF-04 的采集/解码组合）留 B7 真机。
- 1440p 静态 95.65% 含建连全屏首帧，余量偏小；Xvfb 的 XDamage=0 会持续轮询，
  真机 X11 采集预计更低。B7 需在 1440p 真机复核 PF-03。
- PF-02（1080p 全屏变化）沿用 RQ1 基线 168% 单核；PF-06 输入延迟、PF-08 帧率、
  真机硬解/H.264/MediaCodec 未测：模拟器无高速摄像与真实编码器，当前 shadow
  走 RemoteFX（H.264 关闭）。
- PF-09 隧道开销沿用 RQ3：隧道层额外 0.169%（含 FBE 信封 0.955%），低于 10%。

## 5. 安全

| ID | 结论 | 证据/说明 |
|---|---|---|
| SEC-01 | 通过 | 控制中仅 `127.0.0.1:33900`；无 `0.0.0.0` RDP 监听。51598 为既有会话端口，不是 RDP |
| SEC-02 | 通过 | 错误凭据被拒；`authMaxAttempts` 达到后发 `authFailed` 停后端（新增测试 `ReportsAuthFailedAfterAttemptLimit`） |
| SEC-03 | 通过 | 206 `expiresAt` 600 s；`RejectsExpiredCredentials` |
| SEC-04 | 通过 | 207/208 停止后 shadow 停止、端口关闭；旧凭据无法再连（端口无监听） |
| SEC-05 | 通过 | Android 证书固定；错误指纹 `TLS_FAILED`（B3/RQ2，JVM/模拟器） |
| SEC-06 | 通过 | 206 日志 `password`/`certFingerprint` 为 `<redacted>`；`auth` 一并脱敏；登录 PIN 不再打印 |
| SEC-07 | 通过 | `shadow.key` 0600（单测断言 + 现场 stat） |
| SEC-08 | 通过 | 隧道只允许 `rdp` 服务，不能指定 host/port（`TunnelManagerTest`） |
| SEC-09 | 通过 | 协议畸形/缺字段/非法 controlId/未知字段单测；无崩溃 |
| SEC-10 | 通过 | 单凭据最多 3 次，失败发 `authFailed`；成功连接后计数清零 |
| SEC-11 | 通过 | 旧 PC 对 205 回空响应，手机判 `UNSUPPORTED` 并回投屏（C-01/A-02） |
| SEC-12 | 通过 | 会话断开时 `onPeerDisconnected` 清 201 暂存、停 shadow/隧道、回 Idle |

现场日志复核：`grep '"password":"\|"certFingerprint":"\|"auth":"'` 仅见
`<redacted>`，无明文凭据/完整指纹。

## 6. 打包与依赖

- `debian/control` Build-Depends 增加 `freerdp3-dev`；该包依赖
  `libfreerdp-shadow3-3`、`libfreerdp-shadow-subsystem3-3`、`libfreerdp-server3-3`、
  `libwinpr3-dev` 等，CMake 可找到 `FreeRDP-Shadow3`/`FreeRDP`。
- 运行时 `ldd` 确认链接 `libfreerdp-shadow-subsystem3.so.3`、`libfreerdp-shadow3.so.3`、
  `libfreerdp3.so.3`、`libwinpr3.so.3`，`${shlibs:Depends}` 会带入对应包。
- 无新增入站端口；shadow 仅回环，隧道复用既有会话连接。
- 翻译：`dde-cooperation_zh_CN.ts` 新增“允许手机控制”及说明；设置界面中英文均已
  现场确认（中文环境显示中文）。
- 未执行完整 `dpkg-buildpackage`（本机未安装全部 Build-Depends）；建议 B7 在
  OBS/打包机验证一次。

## 7. 已知限制与后续

1. **真机缺口（B7 必做）**：1440p 真机、H.264/MediaCodec、输入延迟、中文软键盘、
   长时间 1440p soak。当前结论只覆盖 1080p 模拟器 + Xvfb。
2. **CI 接线**：隧道 host 测试已入 `manager_tests`，根 CMake 已 `enable_testing()`，
   本地 `ctest -R 'manager_tests|coop_tests'` 可用；仓库现有 GitHub reusable workflow
   只构建发行包，仍不执行 `ctest`，需平台侧在 CI 增加
   `cmake -DDOTEST=ON ... && ctest -R 'manager_tests|coop_tests'` 一步（命令见
   `spec/test-matrix.md` §1.1）。本棒未改外部 CI，以免引入不可验证的 runner 依赖。
3. `PhoneHelperNotify` 在 Xvfb/X11 测试宿主会崩（DTK 平台插件），用 offscreen 运行；
   产品 GUI 路径不受影响。
4. 205 的 JSON 损坏时会话层回空响应，无法与旧 PC 区分；仍按 `UNSUPPORTED` 处理。
5. NAT/地址不一致时 `selfIp` 校验可能 206 `PROTOCOL_ERROR`；本期未改。
6. 隧道单 peer/单服务；控制 + 文件传输并发（T-08）仍建议 B7 复测。
7. 多显示器/4K/Wayland/剪贴板/音频/公网不在本期范围。
8. **600 ms 极限节拍**下，切回后 droidvnc-ng 旧客户端断开回调可能滞后，新 VNC
   连接已建立但 `onClientConnected` 未触发，手机 10 s 后判 `cast resume timed out`
   （20 轮中曾于第 2/9 轮复现；加入 VNC 连接重试后仍偶发）。1.5 s 节拍 20/20 通过；
   正常人工操作间隔远大于 1.5 s，不影响发布路径。B7 真机复核并把切回等待改为
   以 VNC 帧/客户端事件双条件判定，避免依赖服务端回调时序。

## 8. 交接

- 下一棒：B7 QA/发布。
- B7 第一个动作：在真机 1080p/1440p 上复跑 PF-01–PF-09、A-09 中文输入、
  H.264/MediaCodec，并在打包机跑一次 `dpkg-buildpackage`；随后把 CI 的
  `ctest` 步骤接入。
- 代码与测试均在本分支；`state.yaml`/`log.md` 记录本棒测量与限制。
