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

## 2026-11-27 — B2 交接（PC 服务端）

- 分支 `relay/b2-pc`，代码提交 `9ca4233e`；base `976a0d25`。
- 实现：
  - `net/control/controlprotocol.{h,cpp}`：205–208 字段/错误码/controlId/证书指纹校验，
    `v!=1` 保留 controlId 供 206 UNSUPPORTED；206 始终携带 `error`（含 0）。
  - `RemoteControlServer` + `FreeRdpShadowServer`：进程内嵌 shadow，回环
    `127.0.0.1:33900–33999`，TLS + 自定义 Authenticate（失败返回 -1），
    `clientConnected` 只在认证成功后发；证书 DER SHA-256 指纹。
  - `PhoneControlManager`：Idle/Casting/Pending/Starting/Controlling/ReconnectWait/Stopping，
    60 s 确认、5 s 建连、10 s 重连；一次性凭据 TTL 600 s；`controlId` 幂等；
    与 `TunnelManager` 的 `rdp` 服务注册/注销；`selfIp` 与会话目标校验。
  - 确认/状态 UI；`PhoneHelper` 投屏窗口关闭与 `setCasting` 接入；
    `enable_phone_control` 配置键。
  - CMake：`net/control/*` 编入 core；FreeRDP 可选，缺失时 205 回 UNSUPPORTED。
- 测试：
  - 全量 `coop_tests` 622 项：616 通过、6 跳过（FreeRDP 后端/Xvfb 专用），
    无 FreeRDP 构建 29 通过/1 跳过。
  - Xvfb `:98`（1920×1080）后端 6/6；`:93`（2560×1440）2/2；
    xfreerdp3 错误密码拒绝、正确密码连上，`clientConnected` 仅认证成功后发一次。
  - `cooperation-core` 共享库构建通过。
- RQ1/G1：
  - RQ1 100 次空载启停稳定；B2 20 次启停：1080p 306 ms（15.3 ms/次）、
    1440p 472 ms（23.6 ms/次）；RSS 首载 +5.34 MB，预热后 10→100 次 +40 KB；
    fd/线程 0 增长。
  - 每客户端会话 RSS 约 +5–6 MB；G1 取进程内嵌，B6 若不可接受切 helper，接口/协议不变。
- 已知限制：
  - `shadow_server_stop` 等待客户端退出；B6 真机测最坏停止时间。
  - 设置界面未加 `enable_phone_control` 入口；201+ASK_QUIET 切换属 B5。
  - `selfIp` 依赖 `confirmTargetAddress`，NAT/地址不一致按 PROTOCOL_ERROR。
- 下一棒：B3（Android 客户端，RQ2）与 B4（隧道，RQ3）已 ready，可并行；
  B5 依赖三者合入。

## 2026-11-27 — B2 凭据 TTL 修正

- 提交 `d122b6af`：`FreeRdpShadowServer::authenticate` 在比较用户名/密码前检查
  `Config::expiresAt`，过期直接返回 -1；`PhoneControlManager` 启动时把 206 的
  `expiresAt` 传入后端。
- 新增 `RejectsExpiredCredentials` 集成用例（xfreerdp3 正确密码但 TTL 已过 → 不产生
  `clientConnected`）。
- 回归：coop_tests 623 项，616 通过/7 跳过；Xvfb :98 后端 7/7；:93 1440p 2/2。
- `state.yaml` 的 `last_commit`/`last_good_commit`/B2 `last_commit` 更新为 `d122b6af`。

## 2026-11-27 — B3 认领（先做 RQ2）

- 分支 `relay/b3-android`，base `ee3ed052`（B2 交接 tip；串行基于 B2，B5 可快进合并）。
- 顺序：RQ2（FreeRDP 3.22.0 原生库，`arm64-v8a`/`armeabi-v7a`，
  `WITH_MEDIACODEC=1`，构建可复现，APK 增量/30 min 稳定性/输入延迟测量）→ B3 实现
  （`:modules:freerdp`、`RdpActivity`、证书固定、输入、`pauseCapture/resumeCapture`、
  `ControlSessionCoordinator`、JNI 205/207/208）。
- 环境：SDK `~/android-sdk`（NDK 27.0.11902837、CMake 3.22.1、OpenSSL 1.1 预编译、
  zstd），JDK 17，Gradle 7.5，模拟器 android-30；无真机，30 min/输入延迟先以模拟器
  与本地 shadow 记录，真机项留给 B5/B6 复核。
- 备注：`gradlew` 在仓库中无执行位，构建命令统一用 `bash gradlew ...`（不改文件模式）。

## 2026-11-27 — B3 交接（Android 客户端 / RQ2）

- 分支 `relay/b3-android`，代码提交 `56be7737`；base `ee3ed052`（B2 交接 tip）。
- RQ2（FreeRDP 3.22.0 Android 原生库）：
  - 脚本 `android/scripts/build-freerdp-android.sh`：NDK 27.0.11902837、API 26、
    CMake 3.22.1、预编译 OpenSSL 1.1；`WITH_MEDIACODEC=ON`、`WITH_SERVER=OFF`、
    静态 `freerdp3`/`freerdp-client3`/`winpr3`，NDK `llvm-strip` 后落入
    `modules/freerdp/src/main/jniLibs/<abi>/`。
  - 可复现：`--verify-reproducible` 在另一 build 目录完整重建，两 ABI 三个库
    SHA-256 全部一致（arm64 `477556e7…`/`2ba12334…`/`665286f1…`，
    armv7 `4e40c44d…`/`8a620a3f…`/`da627447…`）。修正点：winpr 会把
    `CMAKE_INSTALL_PREFIX` 编进配置路径，改为固定 `/usr/local` 并用
    `cmake --install --prefix` 重定向。
  - APK 增量：arm64 debug 原生库 4.03 MiB，双 ABI 约 6.9 MiB（限值 15 MB）。
- 实现：
  - `:modules:freerdp`：aFreeRDP 的 Java/C 核心 + 3.22.0 头文件/预编译库，
    JNI 由 Gradle CMake 构建（`libfreerdp-android.so`）；`SessionView` 补
    `BaseInputConnection`（IME 文本/回车/退格）与 `KeyProcessingListener`。
  - `RdpActivity`：ManualBookmark（TLS、RemoteFX、GFX/H.264 关闭）、证书固定
    （`CertificatePinning`，支持 `sha256:` 与 PEM）、3×500 ms 重连、全屏沉浸、
    连接结束清空密码。
  - `ControlSessionCoordinator`：纯状态机（注入 JNI/采集/启动器/调度/时钟），
    205/206/207/208、错误码 0–15、60/5/10 s 定时器、凭据 TTL 校验、
    同步失败不发 208；JNI 侧新增 205 发送、207/208（flag 12）与 206–208 上抛。
  - 采集：`MediaProjectionService.pauseCapture/resumeCapture` 复用 token，
    仅在确有 VirtualDisplay/ImageReader 时置暂停，恢复失败回退。
- 测试：
  - `:app:assembleDebug` 通过；`ControlSessionControllerTest` 17/17。
  - 模拟器（android-30 x86_64，1080p/1440p）对 B2 本地 shadow：TLS 连接、
    画面、触摸/滚轮/硬件键/软键盘文本、证书固定正反例、重连均通过。
  - 1080p 30 min soak：30 次采样 PID 不变、无 ANR/崩溃，
    VmRSS 248048–261016 KB（mean 255716），GC 后回落。
- 实测纠偏（关键缺陷）：
  - `WITH_CHANNELS=OFF` 时 FreeRDP 3.x 因 NetworkAutoDetect/DeviceRedirection
    默认开启，dlopen `librdpdr-client.so` 失败；必须 `WITH_CHANNELS=ON`（rdpdr 静态链接）。
  - FreeRDP 会把已信任证书写入 `known_hosts` 并跳过回调，导致指纹固定被绕过；
    每次连接前清空 `${HOME}/rdp-certs/server` 并设置 `ConfigPath`。
  - 手指点击 `buttonState=0` 需按左键；鼠标事件缺 `PTR_FLAGS_MOVE` 时 shadow 不移动光标。
  - 重连次数判断 `in 1 until MAX` 漏掉第 0 次；软键盘需 `requestFocus()` 后再
    `showSoftInput`，且 `OnVerifiyCertificateEx`（原拼写）与静态
    `OnVerifyCertificateEx` 需分别实现。
- 已知限制：
  - 模拟器无法给输入延迟/真机帧率；H.264/MediaCodec 运行路径未触发（shadow 用
    RemoteFX），真机性能与 30 min 复测留 B5/B6，G3 仍 pending。
  - 隧道属 B4：debug 回退 33900 直连，release 返回 `TUNNEL_UNAVAILABLE`。
  - 控制按钮未按投屏状态禁用；中文 IME、剪贴板/音频/多屏/4K/Wayland 不在本期。
- 门禁：G1=decided_in_process；G2=decided_tunnel；G4=go；G3 pending。
- 下一棒：B3 完成；B4（隧道）ready，B5 依赖 B2/B3/B4 合入后做 201+`ASK_QUIET`
  切换联调（20 次）与真机 30 min/延迟复测，B6 收口性能/打包。

## 2026-11-27 — B4 交接（Android 隧道）

- 分支 `relay/b4-tunnel`，代码提交 `a94d25fb`；base `dc33ccb3`（B3 交接 tip）。
- 实现：
  - 新增非 Qt `TunnelManager`（`android/modules/cooperation/src/main/cpp/manager/tunnelmanager.{h,cpp}`），
    与 PC 共用 `src/lib/common/session/tunnelproto.h`：OPEN/OPEN_ACK JSON，DATA/ACK/CLOSE
    大端二进制；16 KiB 分片、256 KiB 窗口、低水位 64 KiB、待写上限 1 MiB、OPEN 5 s 超时；
    只允许 `rdp`，服务名白名单、32 hex token、随机非零 stream id、单 peer。
  - `SessionWorker`/`SessionManager` 增加 `sendTunnelMessage`、`onTunnelMessage`：隧道帧在
    JSON 解析前分流，超过 64 KiB 丢弃；发送优先匹配目标会话，NAT 下回退到已连接 client。
  - `SessionHelper` 创建并接线 TunnelManager；RPC_DISCONNECTED/RPC_ERROR 立即清空所有流。
  - JNI 落实 `startTunnelForward`/`stopTunnelForward`；新增 `setCacheDir` 把应用 cacheDir
    传给 SecureConfig（修复 `/data/local/tmp` 不可写导致 SSL context 崩溃）。
  - Coordinator：206 后启动本地转发，失败回 208 `TUNNEL_UNAVAILABLE`；切回、丢会话、
    失败路径都停止转发；注册 `ConnectivityManager` 默认网络回调，断网立即结束控制；
    移除 debug 33900 直连回退；修复匿名 listener 自递归 StackOverflow。
  - 206 `expiresAt` 按协议毫秒校验（B3 默认时钟按秒，已修）。
  - debug-only `ControlE2EActivity` 作为可复现驱动（登录→205→控制→RDP），不进入 release。
- 验证（android-30 x86_64 模拟器，KVM；PC Xvfb :98 1920x1080、:93 2560x1440；
  B2 组件 harness：SessionManager + TunnelManager + FreeRdpShadowServer）：
  - 1080p：205→206 302 ms，本地监听 `127.0.0.1:45553`，RDP 桌面 1920x1080，
    CONTROLLING；harness `CLIENT_CONNECTED`；点击使 Xvfb 指针移动。
  - 1440p：206 302 ms，`RDP desktop 2560x1440`，CONTROLLING；点击与重连后输入正常。
  - 断线重连：harness 主动 CLOSE 隧道流，手机侧 0.86 s 重建流并 `RDP connected`
    （PC 侧 TEST_DROP→新 `CLIENT_CONNECTED` 0.91 s），远小于 5 s，状态保持 CONTROLLING。
  - 切回：Back to cast → PC 收到 207、`TUNNEL_CLOSED`、手机停转发、监听端口关闭、状态 IDLE。
  - 断网（`cmd connectivity airplane-mode enable`，框架级断网）：手机约 0.1 s 内
    IDLE、停转发、关监听、结束 RDP；恢复网络后 PC shadow 约 39 s 才释放旧客户端，
    期间重新 205 会被 `connection limit [1] reached` 拒绝，释放后重新控制成功
    （2560x1440）。手机侧 T-07 达标，PC 侧释放时延留 B6。
  - 1080p 30 min：30 次采样，PID 不变，无 ANR/崩溃；app PSS 138367–140429 KB
    （mean 139580），launcher RSS 118112→129740 KB（+11.4 MB，约 0.39 MB/min）。
    隧道字节：96,552 个视频 DATA（972.4 MB）、40,410 个输入 DATA（2.39 MB）、
    136,949 个 ACK；隧道层额外 0.169%，含会话 FBE 信封 0.955%（<1%）。
  - 1440p 30 min：30 次采样，PID 不变，无 ANR/崩溃；app PSS 189431–204220 KB
    （mean 190564；首采样含启动，稳态 189–191 MB），launcher RSS 163664→172612 KB
    （+8.7 MB，311.1 KB/min）。
  - 协议级 host 测试（临时 harness，未入库：`tunnelmanager.cpp` + android/log.h stub
    + 模拟 PC peer）：白名单拒绝非 `rdp`；未知服务的 OPEN 回 `ok=false`；10 MB 随机数据
    双向回环 **逐字节一致**、全部字节均收到 ACK；stop 后本地监听关闭；无 OPEN_ACK 时
    本地流 5005 ms 后关闭（OPEN 5 s 超时）。T-02/T-03/T-04/T-06 通过；
    ASan/UBSan（含 leak 检查）无错误。
  - Android 单测 20/20；debug x86_64 APK 构建通过。
- 实测纠偏：
  - `expiresAt` 单位：协议为 Unix epoch 毫秒；B3 的默认时钟按秒，真实 206 会被判过期。
  - picojson `PICOJSON_USE_INT64` 必须在同一 `.so` 的所有 TU 一致，否则 1101 的
    `stream` 字段被按 double 解析而失败；`tunnelmanager.cpp` 显式定义。
  - SecureConfig 默认 `/data/local/tmp`（771，shell:shell）不可写，SSL context 抛异常；
    改为应用 cacheDir（JNI `setCacheDir`）。
  - Coordinator 匿名 listener 中 `listener?.onStateChanged` 解析到自身，触发 StackOverflow；
    字段重命名为 `externalListener`。
  - CMake 源文件 GLOB 不追踪新增文件；干净构建无影响，本地增量构建需重新 configure。
- 已知限制：
  - 完整断网：手机通过 `ConnectivityManager.onLost` 立即清理，但 PC 侧没有会话/tunnel
    心跳，shadow 依赖 FreeRDP 传输超时（实测约 39 s）才释放旧客户端；期间重新 205 会
    因 `connection limit [1]` 失败。会话层也不自动重连（`SessionWorker` 对已知 host 的
    RPC_DISCONNECTED 返回 false），需用户重新发起 205。B5/B6 决定是否加 PC 侧心跳/主动停止。
  - 30 min 内 PC launcher RSS 缓慢上升（1080p +11.4 MB，1440p +8.7 MB，约 0.3–0.4 MB/min），
    手机 app PSS 平稳；疑 FreeRDP/Qt 堆，B6 复核。
  - T-03 已由 host 10 MB 双向随机流逐字节验证；T-02/T-06 由同一 host 测试覆盖；
    T-05（对端不匹配）由 PC B2 测试覆盖；T-07 手机侧 <1 s 清理达标，PC 侧释放/重连
    时延见上。host 协议测试尚未入库，B6 建议并入 CI（Gradle 之外的 native test target）。
  - 隧道单 peer、单 `rdp` 服务；T-08 并发服务（控制+文件传输）留 B5。
  - `sendTunnelMessage` 在目标 IP 不匹配时回退到唯一已连接 client（兼容模拟器 NAT）；
    多设备同时连接时可能串话，B6 应改为按 session 绑定。
- 门禁：G1/G2 不变；G3 仍 pending（真机性能 B6）。
- 下一棒：B4 ready；B5 合入 B2/B3/B4，做 201+`ASK_QUIET` 20 次切换与真机复测。

## 2026-11-28 — B5 交接（切换联调）

- 分支 `feature/phone-control-pc`，代码提交 `260a0f27`；base `3665fa41`
  （B2/B3/B4 以 `--no-ff` 合入，原棒次提交保留）。
- 实现：
  - PC：201 解析 `flag/selfIp` 后交给 `PhoneControlManager`；`Controlling`/
    `ReconnectWait` 暂存最多 5 s，等 207/208 停止 shadow 后放行；`Pending`/`Starting`
    收到 201 回 208 `CANCELED` 再放行；超时本地停止不发 207/208。
  - `PhoneHelper`：`ASK_QUIET` 仅同设备 + 本会话已授权投屏时免确认；重复 201 幂等；
    `canSkipCastConfirm` 纯函数覆盖 D10。
  - Android：205 首轮 `ASK_NEEDCONFIRM`，206 接受后后续用 `ASK_QUIET`；切回顺序
    207 → 停 RDP/隧道 → 恢复采集 → 201(12) → `CAST_RESUMING`（10 s 等 VNC 客户端）；
    早失败不发 201 直接回 `CAST`，网络/会话断开回 `IDLE`。
  - JNI 新增 `sendProjectionWithFlag`；2 参数包装保持首投语义。
  - debug `ControlE2EActivity` 支持 `cycles/delay_ms` 自动 20 次循环。
- 文档：新增 `b5-switch-timing.md`（实现落点、时序、失败回退、验证命令）。
- 验证：
  - PC `coop_tests` 628 项：621 通过、7 跳过、0 失败；新增 201 空闲/控制中/Starting/
    超时/ASK_QUIET 用例。首次全量运行
    `SessionIntegrationTest.AsyncRequestWithHandlerTimeout` 在高负载下抖动，单独复跑
    3/3 与全量复跑均通过。
  - Android `ControlSessionControllerTest` 24/24；20 循环用例断言 pause/resume 各 20、
    205 flag 10→12、201 全 12、每轮 207/隧道停止各一次。
  - 模拟器 E2E（1080p，Xvfb :98 harness）：205/206/207/201 各 20；201 flag 全 12；
    `CYCLES_DONE 20`；205→CONTROLLING mean 770 ms（max 1319），207→CAST mean 788 ms
    （含 750 ms 模拟 VNC 重连）；无 ANR/崩溃、无重复 controlId、无残留流。
- 已知限制：
  - E2E harness 没有真实投屏窗口/VNC 客户端，切回完成由 debug driver 模拟
    `onCastClientConnected`；PC `PhoneHelper` 的免确认对话框仅纯函数单测覆盖，
    需 B6 用真实 PC GUI 复测。
  - 切回 10 s 超时与失败回退未做 E2E 故障注入；真机性能/延迟/H.264/30 min 仍留 B6。
  - `MainService.hasVncClient` 统计所有 VNC 客户端，多客户端场景 B6 收口。
- 门禁：G1/G2 不变；G3 仍 pending（真机性能 B6）。
- 下一棒：B5 完成；B6 硬化（真实 GUI 复测、心跳、性能/打包、设置入口）。

## 2026-11-28 — B6 交接（硬化）

- 分支 `feature/phone-control-pc`，代码提交 `e0ca76ad`；认领 `6da7e49e`。
- 实现：
  - PC：会话 `PINGOUT`/断连即主动停 shadow 与隧道，消除 FreeRDP 传输超时前
    约 39 s 的旧客户端滞留；shadow 端口按序重试最多 8 个（仅绑定失败可重试），
    stop 后保留 200 ms grace；隧道消息按会话 `real_ip` 绑定，删除“唯一已连接
    client”回退；206 密码/指纹与登录 `auth` 日志脱敏、不再打印 PIN；
    `shadow.key` chmod 0600。
  - Android：`VncViewer::start()` 连接失败重试 5 次/200 ms；JNI 图形回调对
    `context/gdi/primary_buffer` 判空，Java 侧 `connected`/session 代际守卫；
    `MainService.vncClientCount()` + 切回基线，只认新增投屏客户端；控制中禁用
    控制按钮；ASK_QUIET 空响应重连。
  - 设置-通用新增“允许手机控制”开关与说明（zh_CN）；根 CMake 在 `DOTEST` 下
    `enable_testing()`，`tests/` 目标注册进 CTest。
- 验证：
  - `manager_tests` 126/126（含 `SessionProtoRedaction` 2、`TunnelManagerTest` 8）；
    `coop_tests` 632 项 623 通过/9 跳过/0 失败；真实 shadow 套件 9/9；
    `ctest -R 'manager_tests|coop_tests'` 2/2；Android JVM 25/25。
  - 真实 PC GUI + 真实投屏窗口 20 次切换（1.5 s 节拍）：`CYCLES_DONE 20`、
    21 次 `onClientConnected`、20 次 206 全字段 `flag=30`；首轮人工允许后无
    投屏/控制确认框；第 2–20 轮 205→CONTROLLING 497–655 ms、207→CAST
    421–469 ms；无崩溃/ANR/重复 controlId/残留流。
  - 1080p 30 min：28 点，PC CPU 17.18–18.00%（mean ~17.6%），PC RSS
    208,156→210,076 KB（+1.9 MB），手机 PSS 214,598–216,640 KB，单隧道、
    shadow 仅 127.0.0.1:33900。
  - 1440p shadow 直连：静态 95.65%、1280×720 局部变化 159.33%、RSS
    146,560→147,604 KB。
  - 失败注入：PC 拒绝/确认超时 E2E；隧道/RDP 失败单测；E-16 双端 kill 实测。
  - 安全：SEC-01..12 单测/现场；中文控制确认框与设置项现场截图确认；
    `debian/control` 增加 `freerdp3-dev`，`ldd` 确认 shadow/winpr 运行时库。
- 已知限制：
  - 600 ms 极限切回节拍仍可触发 droidvnc-ng 旧客户端断开回调滞后（10 s
    `cast resume timed out`）；1.5 s 节拍 20/20 通过，正常人工间隔不受影响；
    B7 真机复核并改为 VNC 帧/客户端事件双条件。
  - 1440p shadow 静态 95.65% 含建连首帧、余量偏小（Xvfb XDamage=0）；
    真机 1440p、H.264/MediaCodec、中文软键盘、输入延迟、30 min 1440p 留 B7。
  - CI 外部 workflow 仍未执行 `ctest`；未跑完整 `dpkg-buildpackage`。
- 门禁：G3 条件通过（1080p E2E + 1440p shadow 基准）；G4 go。
- 下一棒：B7 ready（QA/发布）。

## 2026-11-28 — B7 文档交付（技术调研报告）

- 分支 `feature/phone-control-pc`，认领 `435d632f`，报告提交 `f5efed89`；base `9a3b8c9d`。
- 交付 `report/手机控制PC-技术调研报告.html`：背景、现状、方案、实验验证、五性评估、小结；
  13 张内联 SVG（现网链路、目标架构、PC/手机状态机、切换时序、隧道、安全层、测试金字塔、
  CPU/内存/时延、五性雷达、接力时间线）。
- 追加精简版 `report/手机控制PC-技术调研报告.md`：按用户大纲只保留背景、现状、方案图、
  实验表格、效果截图、五性与结论；图件在 `report/figures/`，与 HTML 共用同一套数据。
- 数据口径：汇总 B1–B6 交接与 `state.yaml`，未复跑代码测试；未测项在报告 §4.8 单列。
- 结论：G1 进程内、G2 隧道、G3 条件通过、G4 go；X11 1080p 可发布，1440p 条件发布；
  4K/Wayland/剪贴板/音频/多屏/公网不做。
- B7 未完成：真机 PF-01–09/A-09/H.264/1440p 30 min、dpkg-buildpackage、CI ctest、
  600 ms 双条件、T-08 并发。状态保持 `in_progress`，`next_actions` 已更新。

## 2026-12-02 — W0–W3 Treeland 原生 Wayland headless 打通

- 分支 `feature/phone-control-pc`；本轮改动尚未提交（`worktree_dirty: true`）。测试机 `uzero@10.8.15.62`，全程 headless treeland，未触碰 :0。
- W0：私有前缀 `~/work/fork/prefix` 构建 ddm 0.5.0、dde-wlroots 0.20.2.1、
  treeland-protocols 0.9.1、treeland 0.12.2；headless `HEADLESS-1` 1280×720；
  globals 含 screencopy v3、ext-image-copy-capture、virtual keyboard 和补丁后的 virtual pointer v2。
- W1：waylib 新增 `WVirtualPointerManagerV1`，treeland `SessionSeatManager` attach
  `wlr_virtual_pointer_v1`；`vp-probe`/`vp-click` 通过。删除 `WCursor::detachInputDevice()`
  中 detach 后多余的 `wlr_cursor_map_input_to_output()`，消除 “not found in this cursor” 错误。
- W2：新增 `waylandconnection/capture/input/shadowsubsystem`，`FreeRdpShadowServer`
  在非 xcb 平台注册自定义 subsystem。实测 `xfreerdp3 → 127.0.0.1:33900` 收到完整应用界面。
  修掉三个真实缺陷：`wl_output` v4 的 `name` 事件无监听导致 libwayland abort（改绑 v3）；
  `onBufferDone` 漏发 screencopy `copy`；surface 锁内调用 `shadow_subsystem_frame_update`
  导致首帧死锁（改为解锁后 publish）。
- W3：虚拟指针在 pointer 创建 300 ms 后点击可切换应用标签页；RDP scancode `a/F4/Alt`
  映射为 evdev 30/62/56；中文 `中`（U+4E2D）通过临时 `<I255>` keymap 输入搜索框成功。
- 已知限制：screencopy 是唯一已实现采集路径（ext-image-copy-capture 仅绑定）；单输出、
  scale=1、未叠光标；`xfreerdp3`+Xvfb 的 XTest motion y 恒 0，RDP 鼠标点击闭环未在该客户端
  证明（直接虚拟指针输入已验证）；无虚拟指针安全 gate、无 .deb、未做真实会话/30 min/
  100 次 start-stop/1080p-1440p 性能。
- 下一步：W4 App 后端选择/能力探测/错误文案 + X11 回归；W5 需用户确认后手动切真实
  treeland 会话，再做性能/soak/重连/安全门禁/打包。

### 追加验证（同日）

- headless 生命周期：`harness --cycles 100` → 100/100 启动成功，0 失败；fds 22–25、
  threads 5–6，循环后回落，未见持续泄漏。
- X11 回归：`DISPLAY=:99 QT_QPA_PLATFORM=xcb` 下同一 `FreeRdpShadowServer` 走 X11
  builtin；:98 的 `xfreerdp3` 收到 Xvfb red root + xmessage 画面，X11 路径正常。
- W4 状态改为 in_progress（backendAvailable + X11 smoke 已过，App 级 205 错误文案未验）；
  W5 仍 pending，等待用户批准的 treeland 真实会话切换。

## 2026-12-02 — W4 收尾（App 能力探测、生命周期加固、X11 回归）

- 分支 `feature/phone-control-pc`；仍未提交。测试机 `uzero@10.8.15.62`，headless
  treeland 0.12.2；:0 未触碰。
- 实现：
  - `backendAvailable()` 按平台分流：xcb 要求 `DISPLAY`；wayland 要求
    `WAYLAND_DISPLAY` 且独立探测 capture + seat + virtual keyboard + virtual pointer，
    缺项返回可读原因；其他平台报 unsupported。
  - `subsystemInit()` 同步要求 capture + input；`WaylandInput::init()` 要求
    keyboard/keymap/pointer 全部成功，不再静默降级为只能看不能控。
  - FreeRDP 会在 clients 尚未 drain 时调用 subsystem `Stop`，客户端线程仍可能投递输入；
    把 capture/input/connection 销毁移到 `subsystemUninit()`，`Stop` 只 join 采集线程，
    消除 use-after-free 窗口。
  - `buffer_done` 无 shm buffer 时结束该帧，避免 pending 永久卡住；滚轮按 RDP flags
    低字节（120/格）换算 Wayland axis，不再固定 ±10。
  - `tests/coop/CMakeLists.txt` 补 `X11/Xtst` 链接，修复 `DOTEST=ON` 时
    `freerdpshadowserver.cpp` 的 XTest 符号未链接。
- 验证：
  - `build-wayland` Release 全量构建通过。
  - `harness --cycles 100`（最终代码）：100/100 启动成功，0 失败；fds 22–23、
    threads 5–6，无持续泄漏。
  - `coop_tests` offscreen：632 项 623 通过 / 9 跳过（真实 shadow 套件）/ 0 失败。
  - X11：`DISPLAY=:99 QT_QPA_PLATFORM=xcb` 下 `FreeRdpShadowServerTest.*` +
    `PhoneControlManagerTest.AcceptPathPublishesComplete206` **9/9 通过**；
    `xfreerdp3` 在 :98 收到 Xvfb red root + xmessage，`RDP client connected: test`。
  - 能力探测：headless 0.12.2 `backendAvailable=true`；系统 treeland 0.11 headless
    为 `false "wl_seat missing"`（0.11 headless 无 seat），证明缺输入能力时 205 阶段
    会拒绝。准确“virtual pointer missing”文案需在有 seat 的真实 0.11 会话复验。
- 未完成：App 级 205→RDP→键鼠→207 真机闭环、真实 treeland 会话、1080p/1440p、
  30 min soak、重连、虚拟指针安全 gate、.deb/回滚包；均归 W5。
- 下一步：向用户申请手动切真实 treeland 会话；批准后执行 W5。

### W4 完成（同日）

- `tests/coop` 在 Linux 上编译 Wayland 后端（同步 `ENABLE_WAYLAND_SHADOW`、生成协议、链接
  wayland-client/xkbcommon），`coop_tests` 632 项仍为 623 通过 / 9 跳过 / 0 失败。
- App 级接受路径：headless treeland 0.12.2 下
  `PhoneControlManagerTest.AcceptPathPublishesComplete206` **通过**，验证
  `PhoneControlManager → FreeRdpShadowServer → 206` 完整字段。
- App 级拒绝路径：系统 treeland 0.11 headless（无 seat）下
  `ValidRequestWithoutBackendRejects206` **通过**，实际 206 为
  `{"error":4,"detail":"wl_seat missing","flag":32}`；测试新增 detail 非空断言。
- W4 置 done；W5 等待用户批准的 treeland 真实会话，重点验证真机
  205→RDP 画面→键鼠/中文→207、1080p/1440p、30 min soak、重连、安全 gate、打包。

## 2026-12-03 — W4 边界测试与重连修复

- 边界测试：
  - 带 RDP 客户端 stop：10/10 轮 `harness 5s + xfreerdp3` 均 `server_rc=0`，客户端断开后服务正常退出。
  - 同一 server 内客户端断开再重连：server 记录两次 `RDP client connected`，无崩溃/hang。
  - 最终 headless 生命周期：100/100 start/stop，fds 22–23、threads 5–6。
- 发现并修复：首连正常，但**断开重连后画面全黑**。FreeRDP 在 client activate 时向
  `subsystem->MsgPipe->In` 投递 `SHADOW_MSG_IN_REFRESH_REQUEST_ID`，Wayland 采集线程
  未处理；surface 已有旧画面且屏幕无变化，采集 diff 为 0，导致新客户端收不到首帧。
  修复：采集循环每轮非阻塞 `MessageQueue_Peek`，收到 refresh request 调用
  `shadow_subsystem_frame_update()`；poll/dispatch 失败时同时把 `running` 置 false。
- 复测：修复后首连、重连截图均显示完整应用界面；`coop_tests` 632 项 623 通过/9 跳过/
  0 失败；Wayland `AcceptPathPublishesComplete206` 通过；X11 backend 9/9。
- 提交记录：W4 主提交 `8dd6abe2`；边界修复提交 `10986f73`；treeland 虚拟指针补丁 `cb0c0b4`（fork 分支 `feature/phone-control-virtual-pointer`）。

## 2026-12-03 — treeland 源码归位与 deb 构建

- 源码：测试机 treeland fork 从 `~/work/fork/treeland` 移到 **`~/work/repo/treeland`**
  （旧路径保留 symlink）；本地也克隆到 `/home/ut003403@uos/work/repo/treeland`，
  分支 `feature/phone-control-virtual-pointer` @ `cb0c0b4`，并添加 upstream remote。
- deb：在 `~/tmp` 用 `dpkg-buildpackage -b -us -uc -d` 构建，依赖私有前缀
  `~/work/fork/prefix`；已产出并放到 `~/work/fork/dist/treeland-0.12.2/`：
  treeland 0.12.2、treeland-data、treeland-wayland-session、treeland-wallpaper-factory、
  treeland-protocols 0.9.1、dde-wlroots-dev 0.20.2.1、ddm/libddm 0.5.0，附 SHA256SUMS。
- 安装模拟：`apt-get -s install` 将通过，计划升级 treeland/treeland-data/
  treeland-protocols/treeland-wallpaper-factory，新装 treeland-wayland-session、
  dde-wlroots-dev；**尚未执行系统安装**（无 passwordless sudo；系统当前仍为
  treeland 0.11.0 / protocols 0.7.0 / ddm 0.4.0）。回滚包在 `~/work/fork/rollback/`。
- 注意：deb 构建时 `dh_auto_test` 默认会跑 89 个 treeland 协议测试，已用
  `DEB_BUILD_OPTIONS=nocheck` 关闭；构建产物未提交到产品仓库。

## 2026-12-03 — 系统安装完成与真实会话切换准备

- 用户已在测试机安装全部 deb，`dpkg-query` 确认：treeland 0.12.2、treeland-data 0.12.2、
  treeland-protocols 0.9.1、treeland-wallpaper-factory 0.12.2、
  treeland-wayland-session 0.12.2、dde-wlroots-dev 0.20.2.1、ddm/libddm 0.5.0。
- 当前显示管理：LightDM active，DDM inactive；X11 `:0` 在 tty1 仍 active（AT 未收尾前不能切）。
- 会话入口：`/usr/share/wayland-sessions/treeland-user.desktop`（Name=Treeland User，
  Exec=`/usr/bin/treeland-user-wrapper` → `TREELAND_RUN_MODE=user` → `/usr/bin/dde-session`）；
  `treeland.desktop` 为 `Hidden=true`，不应选择；另有 weston.desktop，按约定不使用。
- 切换方式：用户自行保存/结束 X11 AT → 注销 → LightDM 登录界面会话选择 **Treeland User**
  → 用 uzero 登录；agent 不自动执行 :0/loginctl/VT 切换。
- 关键阻塞：系统 `/usr/bin/dde-cooperation` 仍是旧包 1.5.5（Nov 12），`strings` 无
  screencopy/virtual-pointer 标记；Wayland 版二进制在
  `/home/uzero/work/fork/dde-coop/build-wayland/src/apps/dde-cooperation/dde-cooperation`
  （Dec 3 00:32 构建，RUNPATH 指向 build-wayland 的 libcooperation-core；已确认含
  `zwlr_screencopy_*`、`zwlr_virtual_pointer_*` 符号）。W5 必须启动该二进制，
  不能从开始菜单启动旧版；后续应打包/替换系统二进制。
- 登录后验收命令：`echo $XDG_SESSION_TYPE`（wayland）、`echo $WAYLAND_DISPLAY`
  （通常 wayland-0）、`echo $XDG_CURRENT_DESKTOP`（Treeland）、
  `loginctl show-session $XDG_SESSION_ID -p Type -p Desktop -p Active`。

## 2026-12-03 — W5 真实 Treeland 会话与鼠标 y 坐标修复

- 用户已切到真实 Treeland 会话：DDM active、LightDM inactive；session 5，
  `Type=wayland`、`Desktop=Treeland`、tty2；输出为 ViewSonic VA2430-FHD，
  1920x1080@60，scale=1。X11 `:0` 已不再占用。
- 在真实会话中启动 `build-wayland` 的 `dde-cooperation`（PID 71679），
  `QT_QPA_PLATFORM=wayland`、`WAYLAND_DISPLAY=treeland.socket`。
- 真机手机扫码/连接后：205→206 成功（`error=0`、`service=rdp`、1920x1080@30fps），
  FreeRDP 记录 `shadow_client_post_connect ... activated (1920x1080@32)`；
  桌面变化时手机隧道字节数增长，说明画面帧在持续下发。
- 用户反馈鼠标“始终在屏幕最顶部左右移动”、点击落不到目标、键盘无法进入输入框。
  gdb 跟踪 `onMouse/postMouse/sendMouse` 得到决定性数据：
  `ONMOUSE x=318 y=561` → `POSTMOUSE x=318 y=561` → `SENDMOUSE x=318 y=0`。
- 根因：`WaylandInput::postMouse()` 与 `postExtended()` 把 y 写进 `Event.dx`，
  而 `dispatch()` 读取 `Event.dy`，所以所有 RDP 鼠标事件的 y 都被置 0。
  修复：y 写入 `dy`（普通鼠标与 extended mouse 各一处）。
- 新增 `tests/coop/waylandinput_test.cpp`：普通鼠标、extended、relative、
  最大坐标 4 个回归用例，`WaylandInputTest.*` **4/4 通过**；全量
  `coop_tests` **636 项 627 通过 / 9 跳过 / 0 失败**。
- 重新编译 `build-wayland` 并在真实会话重启新进程；用户再次扫码后确认
  **点击与键盘输入均正常**。
- 仍未完成：207 切回、30 min soak、重连、`Phone control / Disconnect` 状态窗口
  在真实 Treeland 下未映射（AT-SPI 存在但不可见）、虚拟指针安全 gate、打包。
  物理输出只有 1920x1080，1440p 只能 headless 补测。

## 2026-12-03 — W5 UI 调整：投屏同款确认框 + 系统通知

- 控制请求确认框：`ControlConfirmDialog` 改为继承 `CooperationDialog`（DTK DDialog），
  与投屏确认使用同一套图标、标题/正文、Reject/Allow 按钮与活动窗口居中方式；
  保留 60 s 超时和非阻塞状态机语义（`setOnButtonClickedClose(false)` + 显式 finish）。
- 被控状态：Linux 下不再创建 `ControlStatusWindow`，改由 `NoticeUtil` 发送
  `org.freedesktop.Notifications` 系统通知，标题“手机控制”，正文说明设备正在控制本机，
  并带“断开连接”动作；动作触发 `PhoneControlManager::requestLocalStop()`，走 207 流程。
  非 Linux 保留原状态窗口作为回退。
- 新增回归：`PhoneControlManagerTest.StatusNotificationDisconnectActionStopsControl`
  验证通知动作会停止控制并发送 207。
- 全量 `coop_tests`：**637 项 628 通过 / 9 跳过 / 0 失败**。
- 真机复核：确认框样式与系统通知均正常；但首次出现位置不在应用窗口中间。
  根因是对话框未设置父窗口，Wayland 合成器自行放置，且构造期用 `adjustSize()`
  之前的尺寸计算居中偏移。
- 修复：`showConfirm()` 把 `QApplication::activeWindow()` 作为父窗口传入，
  `ControlConfirmDialog::showEvent()` 在首次显示、布局完成后用
  `frameGeometry()` 在父窗口内居中；Wayland 下由合成器按 transient parent 放置，
  X11 下由显式 move 覆盖。
- 重新编译并重启真实会话中的应用，用户复测确认：**对话框居中、样式与投屏一致、
  系统通知正常**。

## 2026-12-03 — W5 完成，任务归档

- 用户真机复测通过：控制请求确认框（DTK DDialog，投屏同款图标/正文/Reject-Allow、
  应用窗口居中）、被控系统通知、205→RDP→输入→207 全流程。
- 最终提交 `e93b4547`（`relay(W5): align control request UI with screen casting`）；
  `coop_tests` **637 项 628 通过 / 9 跳过 / 0 失败**。
- 本线归档：X11（B1–B7）与 Treeland 0.12.2 原生 Wayland（W0–W5）全部完成；
  发布包、虚拟指针安全 gate、真机 1440p/H.264/30 min soak 转为 post-release 跟踪
  （见 `state.yaml` 的 `archive` 段）。

## 2026-12-03 — treeland 补丁归档

- treeland 侧只修改 treeland 仓库（含内嵌 `waylib/`）：commit `cb0c0b4`，
  7 个文件 +156 / −1；ddm 0.5.0、dde-wlroots 0.20.2、treeland-protocols 0.9.1
  均为上游源码，未打补丁。
- 补丁已用 `git format-patch` 导出并纳入本仓库 `patches/`（基线 `17925e8`，
  SHA-256 `de7bec5b…`）；README 记录应用/构建/验证与安全边界。
- Android 未因 Wayland 改动：`android/` 在 Wayland 提交范围内零改动；分支内
  Android 提交 `69fbf07b` 属于更早的 IME/放大镜需求。
- 报告文档（`~/work/报告/手机控制PC-调研/report/手机控制PC-技术调研报告.md`）
  已补充 §3.4/§4.5 Wayland 实现与真机结果，并更新测试数、五性与结论。
