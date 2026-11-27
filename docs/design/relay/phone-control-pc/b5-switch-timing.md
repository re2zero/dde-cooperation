# B5 切换联调：实现与时序

状态：**B5 交接版**。协议与状态机见 [spec/](spec/)，本文件记录 B5 的实现落点、
实际时序与验证结果，不改协议字段。

## 1. 结论

- 投屏 ↔ 控制复用现有 201 与 205–208，没有新增消息或字段。
- PC 侧：控制中收到 201 先暂存（最多 5 s），等 207/208 停止 shadow 后再放行投屏；
  非 `Controlling` 的控制阶段收到 201 视为手机放弃控制，回 208 `CANCELED` 后放行。
- 手机侧：切回固定发 `207` → 停 RDP/隧道 → 恢复采集 → `201 ASK_QUIET`；
  进入 `CAST_RESUMING`，等 PC 的 VNC 客户端重连（10 s 超时）。
- 同一会话第二次控制起，205 使用 `ASK_QUIET`（首轮 206 接受后置位）；切回 201
  仅在同一设备、本会话已授权投屏时免确认（D9/D10）。

## 2. 实现落点

| 位置 | 变更 |
|---|---|
| `net/networkutil.cpp` | 201 不再直接调 `PhoneHelper`，解析 `flag/selfIp` 后 queued 到 `PhoneControlManager::onProjectionRequest` |
| `net/control/phonecontrolmanager.{h,cpp}` | 新增 201 暂存/放行、5 s 超时本地停止、`projectionRequestReady(flag, selfIp)`；`resetToIdle` 时放行暂存请求 |
| `net/helper/phonehelper.{h,cpp}` | 201 处理增加 `flag/selfIp`；`ASK_QUIET` 仅同设备 + 本会话已授权时跳过确认；重复 201 幂等；`canSkipCastConfirm` 纯函数供测试 |
| Android `ControlSessionCoordinator.kt` | 205 flag 首轮 10、授权后 12；切回顺序 207→清理→201(12)；新增 `CAST_RESUMING` 与 10 s 计时；RDP 失败/对端 208 的投屏回退分流 |
| Android `JniCooperation.kt` / `cooperation.cpp` / `sessionhelper.{h,cpp}` | `sendProjectionWithFlag(nick, port, flag)`；2 参数 `sendProjection` 包装保持首投 `ASK_NEEDCONFIRM` |
| Android `MainService.kt` | `hasVncClient()`；VNC 客户端连上时通知协调器（切回完成） |
| Android `ControlE2EActivity.kt`（debug） | 可选 `cycles/delay_ms` 参数，自动驱动 20 次控制↔切回 |

## 3. 成功切换时序（实际实现）

```text
手机                                          PC
 |--205 APPLY_CONTROL(flag=10 / 12)---------->|  首轮弹窗；206 接受后 grantedInSession
 |<--DO_WAIT / 206 REPLY_ACCEPT---------------|
 | 暂停采集；隧道 rdp；启动 RDP                | shadow 运行，投屏窗口保留
 |--RDP over tunnel-------------------------->|  ClientConnect
 |                                            |  关闭投屏窗口；状态窗口
 |<============== RDP 流 ====================>|
 | 用户点“切回投屏”                            |
 |--207 APPLY_CONTROL_STOP(switch_back)------>|  注销隧道/停止 shadow
 | 停 RDP、停转发、恢复采集                     |  投屏窗口仍关闭
 |--201 APPLY_PROJECTION(ASK_QUIET)---------->|  Idle：立即放行
 |                                            |  PhoneHelper 同设备+已授权 -> 免确认
 |                                            |  打开投屏窗口（VNC 客户端重连）
 |<============== VNC 流 =====================|
 | VNC 客户端连上 -> CAST                      |
```

控制中若 201 比 207 先到：PC 暂存 201，最多 5 s；收到 207/208 完成停止后立刻放行
投屏。5 s 内没有 207/208 则 PC 本地停止控制后放行（不发 207/208），避免镜像回环。

## 4. 失败回退

| 失败点 | 手机行为 | PC 行为 |
|---|---|---|
| 205 拒绝/超时/协议错误（RDP 未连） | 恢复采集，回 `CAST`，不发 201 | 投屏窗口未关闭，保持 |
| 206 后隧道/RDP 失败（RDP 未连） | 发对应 208，恢复采集，回 `CAST` | 保留投屏窗口（D11），停止 shadow |
| 控制中 RDP 断/208/207 | 清理后发 201 `ASK_QUIET`，`CAST_RESUMING` | 停止 shadow；201 放行投屏 |
| 切回 10 s 内 VNC 未连 | 回 `IDLE`，提示“投屏恢复失败”，保留手动重试 | 投屏窗口继续等待/由用户重试 |
| 网络/会话断开 | 本地恢复采集，回 `IDLE`，不发 201 | 会话断开清理，依赖 B6 心跳缩短释放 |

## 5. 验证记录（2026-11-28）

PC（`~/tmp/dde-cooperation/b5-build`，FreeRDP 3.22 sysroot）：

```bash
cmake -S . -B ~/tmp/dde-cooperation/b5-build -DDOTEST=ON \
  -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=$HOME/tmp/dde-cooperation/rq1/sysroot/usr
cmake --build ~/tmp/dde-cooperation/b5-build --target coop_tests -j16
LD_LIBRARY_PATH=$HOME/tmp/dde-cooperation/rq1/sysroot/usr/lib/x86_64-linux-gnu \
  ./tests/coop/coop_tests
```

- 628 项：621 通过、7 跳过（FreeRDP/Xvfb 专用）、0 失败。
- 新增覆盖：201 空闲立即放行、控制中等待 207、Starting 阶段取消控制（208
  `CANCELED`/stage `starting`）、5 s 暂存超时本地停止、ASK_QUIET 免确认判定。

Android JVM：

```bash
ANDROID_HOME=$HOME/android-sdk bash android/gradlew -p android :app:testDebugUnitTest -x lint
```

- `ControlSessionControllerTest` 24/24；其中 20 次循环用例断言：
  `pause/resume` 各 20 次（不重复申请 MediaProjection）、205 flag 首次 10 后续 12、
  201 全部为 12、每轮 207 与隧道停止各一次。

模拟器 + PC harness 端到端（android-30 x86_64，1080p）：

```bash
# PC：Xvfb :98 + B2 shadow/tunnel harness（rdp 服务）
DISPLAY=:98 QT_QPA_PLATFORM=xcb ./launcher 1920 1080 30
# 手机：debug driver，20 次控制↔切回
adb -s emulator-5556 shell am start -n \
  com.deepin.assistant.debug/com.deepin.assistant.debug.ControlE2EActivity \
  --es pc_ip 10.0.2.2 --ei pc_port 51598 --es pin 515616 --es self_ip 127.0.0.1 \
  --ei cycles 20 --ei delay_ms 1500
```

- PC harness：205×20、206 accept×20、207×20、201×20；201 flag 全部为 12，
  没有 10；日志 `CYCLES_DONE 20`。
- 时序：205→`CONTROLLING` 700–1319 ms（mean 770 ms）；207→`CAST` 775–804 ms
  （mean 788 ms，含 debug driver 750 ms 模拟 VNC 重连）；单轮约 3.0 s
  （debug 固定延迟主导）。切换段均低于 PF-07 的 2 s 上限。
- 20 轮无 ANR/崩溃，无重复 controlId，无残留隧道流。

## 6. 残留与 B6

- 端到端 harness 没有真实投屏窗口/VNC 客户端：切回完成由 debug driver 模拟
  `onCastClientConnected`，201 由 harness 记录；`PhoneHelper` 的 ASK_QUIET 免确认
  目前由纯函数单测覆盖，需 B6 用真实 PC GUI + 真实投屏窗口复测。
- 真机 1080p/1440p 性能、输入延迟、H.264/MediaCodec、30 min 复测仍留 B6。
- PC 侧无会话/tunnel 心跳，断网后 shadow 约 39 s 释放旧客户端；B6 补心跳或主动 stop。
- 失败回退的端到端演练（PC 拒绝、隧道失败、RDP 失败）由 JVM/PC 单测覆盖，
  B6 建议加一次真实 GUI 故障注入。
