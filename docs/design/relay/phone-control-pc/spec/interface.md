# 控制接口 v1

状态：**B1 评审版**。本文件冻结 PC 与 Android 两端需要实现的接口签名和集成点；
实现细节由 B2/B3/B4 决定，但**不得改变**消息字段（[protocol.md](protocol.md)）和
外部可观察行为（[state-machine.md](state-machine.md)）。

## 1. 模块划分

### 1.1 PC（B2）

新增目录 `src/lib/cooperation/core/net/control/`：

| 文件 | 责任 | 是否冻结 |
|---|---|---|
| `controlprotocol.h` | mask、错误码、`ControlMessage` 结构、编解码声明 | 是（字段/枚举） |
| `remotecontrolserver.h` | 后端抽象接口 `RemoteControlServer`、`Config`、`State` | 是（签名） |
| `freerdpshadowserver.h/.cpp` | `FreeRdpShadowServer`，进程内嵌 FreeRDP shadow | 否（实现） |
| `helperremotecontrolserver.h/.cpp` | G1 helper 后端（仅 G1 选 helper 时实现） | 否（实现） |
| `phonecontrolmanager.h/.cpp` | 状态机、205–208 处理、凭据、UI 协调、隧道注册 | 否（实现） |
| `controlstatuswindow.h/.cpp` | “手机正在控制本机”状态窗口 | 否（视觉） |
| `controlconfirmdialog.h/.cpp` | 带 60 s 超时的确认框 | 否（视觉） |

集成点：

| 文件 | 改动 |
|---|---|
| `net/cooconstrants.h` | 追加 `APPLY_CONTROL=205`、`APPLY_CONTROL_RESULT=206`、`APPLY_CONTROL_STOP=207`、`APPLY_CONTROL_CANCELED=208` |
| `net/networkutil.cpp` | 扩展消息回调增加 205–208 分支；`handleAsyncRpcResult` 增加 205–208 的 no-op/debug 分支（206–208 的 RPC 回执不改变状态）；新增 `sendControlMessage`、`registerTunnelService`、`unregisterTunnelService`、`tunnelPeer` |
| `net/networkutil.h` | 暴露上述 4 个方法 |
| `net/helper/phonehelper.cpp` | 提供“关闭投屏窗口”入口；201 `ASK_QUIET` 免确认（B5 完成切换联调） |
| `CMakeLists.txt`（core 与 tests/coop） | 加入 `net/control/*` glob、FreeRDP 依赖、`ENABLE_PHONE_CONTROL` 定义 |

> `tests/coop/CMakeLists.txt` 是显式 glob 复制，B2 必须同步加入
> `${CD}/net/control/*.cpp`、`*_p.h`，否则测试链接不到实现。

### 1.2 Android（B3/B4）

| 模块/文件 | 责任 | 责任棒 |
|---|---|---|
| `android/modules/freerdp/` | aFreeRDP 源码/预编译库、`RdpSession` 封装、证书回调 | B3 |
| `android/app/.../ui/activity/RdpActivity.kt` | 启动/结束 RDP、软键盘、触摸映射 | B3 |
| `android/app/.../control/ControlSessionCoordinator.kt` | 手机状态机、205–208、投屏恢复 | B3 |
| `android/app/.../services/MediaProjectionService.kt` | `pauseCapture()`/`resumeCapture()`，保持 MediaProjection token | B3 |
| `android/app/.../services/MainService.kt` | 控制期间保活、暂停/恢复采集入口 | B3 |
| `android/modules/cooperation/.../sessionhelper.*` | JNI 控制消息、隧道转发接口 | B4 |
| `android/modules/cooperation/.../manager/` | 端口 `TunnelManager`/`tunnelproto`（非 Qt 实现） | B4 |
| `android/settings.gradle`、`android/scripts/build-freerdp-android.sh` | 模块注册、FreeRDP 构建脚本 | B3 |

## 2. PC 协议头（冻结）

```cpp
// src/lib/cooperation/core/net/control/controlprotocol.h
// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CONTROL_PROTOCOL_H
#define CONTROL_PROTOCOL_H

#include <cstdint>
#include <string>

namespace cooperation_core::control {

inline constexpr int kProtocolVersion = 1;
inline constexpr char kRdpServiceId[] = "rdp";
inline constexpr int kDefaultFps = 30;
inline constexpr int kTokenTtlSeconds = 600;
inline constexpr int kMaxMessageBytes = 16 * 1024;

enum ControlMask : int {
    APPLY_CONTROL = 205,
    APPLY_CONTROL_RESULT = 206,
    APPLY_CONTROL_STOP = 207,
    APPLY_CONTROL_CANCELED = 208,
};

enum ControlError : int {
    CONTROL_OK = 0,
    CONTROL_BUSY = 1,
    CONTROL_REJECTED = 2,
    CONTROL_DISABLED = 3,
    CONTROL_UNSUPPORTED = 4,
    CONTROL_INTERNAL = 5,
    CONTROL_TIMEOUT = 6,
    CONTROL_AUTH_FAILED = 7,
    CONTROL_TLS_FAILED = 8,
    CONTROL_TUNNEL_UNAVAILABLE = 9,
    CONTROL_NO_DISPLAY = 10,
    CONTROL_PROTOCOL_ERROR = 11,
    CONTROL_SESSION_LOST = 12,
    CONTROL_ALREADY_ACTIVE = 13,
    CONTROL_RESOLUTION_UNSUPPORTED = 14,
    CONTROL_CANCELED = 15,
};

// 一条消息承载 205–208 的全部字段；按 mask 校验必填项。
struct ControlMessage {
    int64_t version { kProtocolVersion };
    int64_t flag { 0 };
    std::string controlId;
    std::string nick;
    std::string selfIp;
    int64_t selfPort { 0 };
    std::string fingerprint;
    bool tunnel { false };

    // 206 接受
    std::string service;
    std::string username;
    std::string password;
    std::string certFingerprint;
    std::string certSubject;
    int64_t width { 0 };
    int64_t height { 0 };
    int64_t fps { kDefaultFps };
    int64_t expiresAt { 0 };

    // 206 拒绝 / 208
    int64_t error { 0 };
    std::string detail;

    // 207 / 208
    std::string reason;
    std::string stage;   // apply | starting | connecting | active

    // from_json/as_json 使用 picojson，与现有 ApplyMessage 保持一致；
    // 解析失败返回 false，禁止抛异常。
    bool from_json(const std::string &json);
    std::string as_json() const;
};

bool isValidControlId(const std::string &id);
bool isValidFingerprint(const std::string &value);   // ^sha256:[0-9a-f]{64}$
bool isValidStage(const std::string &stage);
bool isValidStopReason(const std::string &reason);
const char *errorName(ControlError error);

}   // namespace cooperation_core::control

#endif   // CONTROL_PROTOCOL_H
```

约束：

- `ControlMessage::from_json` 必须先检查字段存在与类型；缺失必填字段返回 `false`；
- 只输出本协议定义的字段；
- `errorName` 仅用于日志，不进入 UI 文案；
- 枚举数值与 [protocol.md](protocol.md) 第 7 节逐项一致，禁止重排。

## 3. PC 后端接口（冻结）

```cpp
// src/lib/cooperation/core/net/control/remotecontrolserver.h
// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef REMOTE_CONTROL_SERVER_H
#define REMOTE_CONTROL_SERVER_H

#include "controlprotocol.h"

#include <QObject>
#include <QSize>
#include <QString>

namespace cooperation_core::control {

class RemoteControlServer : public QObject
{
    Q_OBJECT
public:
    enum class State {
        Idle,
        Starting,
        Listening,
        ClientConnected,
        Stopping,
        Failed,
    };

    struct Config {
        QString bindAddress { QStringLiteral("127.0.0.1") };
        quint16 port { 0 };                 // 0 = 从 33900–33999 选择
        QString username;
        QString password;
        QString configPath;                 // 证书/配置根目录
        int maxClients { 1 };
        int fps { kDefaultFps };
        QSize screenSize;                   // 启动前校验
        int authMaxAttempts { 3 };
        qint64 expiresAt { 0 };             // Unix epoch ms；后端认证时拒绝过期凭据
    };

    explicit RemoteControlServer(QObject *parent = nullptr);
    ~RemoteControlServer() override;

    virtual bool available(QString *reason = nullptr) const = 0;
    virtual bool start(const Config &config) = 0;   // 同步；返回即已监听
    virtual void stop() = 0;                        // 同步；≤1 s
    virtual State state() const = 0;
    virtual quint16 port() const = 0;
    virtual QString certificateFingerprint() const = 0;   // sha256:...
    virtual ControlError lastError() const = 0;

Q_SIGNALS:
    void started();
    void clientConnected(const QString &username);
    void clientDisconnected();
    void authFailed();
    void failed(int error, const QString &detail);
    void stopped();
};

class FreeRdpShadowServer final : public RemoteControlServer
{
    Q_OBJECT
public:
    explicit FreeRdpShadowServer(QObject *parent = nullptr);

    static bool backendAvailable(QString *reason = nullptr);

    bool available(QString *reason = nullptr) const override;
    bool start(const Config &config) override;
    void stop() override;
    State state() const override;
    quint16 port() const override;
    QString certificateFingerprint() const override;
    ControlError lastError() const override;
};

}   // namespace cooperation_core::control

#endif   // REMOTE_CONTROL_SERVER_H
```

### 3.1 `FreeRdpShadowServer` 实现约束

| 项 | 要求 |
|---|---|
| 链接 | `freerdp-shadow` + `freerdp-shadow-subsystem`（CMake target），并链接 `freerdp`/`winpr`；Debian 包的 shadow config 导出 `/usr/include`，还需 `FreeRDP_INCLUDE_DIR`（`.../include/freerdp3`）与 `WinPR_INCLUDE_DIR`（`.../include/winpr3`） |
| 子系统入口 | 进程内首次启动前 `shadow_subsystem_set_entry_builtin("X11")`（`ShadowSubsystemName()` 实测返回 `X11`），`std::once_flag` 保护；失败时尝试 `shadow_subsystem_set_entry_builtin(nullptr)` 走默认入口 |
| 配置 | `server->ConfigPath = configPath`；`server->ipcSocket = "bind-address,127.0.0.1"`；`server->port`；`server->maxClientsConnected = 1` |
| 安全设置 | `NlaSecurity=false`、`TlsSecurity=true`、`RdpSecurity=false`、`UseRdpSecurityLayer=false`；`authentication=true` |
| 认证 | **替换** `server->subsystem->Authenticate` 为常量时间比较回调，不得链式调用默认 PAM 回调；成功返回 `1`，失败返回 `-1`。FreeRDP 只把 `<0` 当作失败，返回 `0` 会被当成认证成功（3.22 `shadow_client.c` 实测） |
| 客户端回调 | 替换 `ClientConnect`/`ClientDisconnect`；保留并链式调用原回调。`clientConnected` 在 `Authenticate` 成功后才发；`ClientConnect` 早于认证，不能在那里发连接成功 |
| 启动 | `shadow_server_new` → 设置字段 → `shadow_server_init` → 覆盖回调 → `shadow_server_start`；`shadow_server_start` 返回 0 时端口已监听 |
| 停止 | `shadow_server_stop` → `shadow_server_uninit` → `shadow_server_free`；先注销隧道服务、再停止 |
| 线程 | `Authenticate/ClientConnect/ClientDisconnect` 在 shadow 线程；不得在回调里调用 `stop()`（会 join 自身）；通过 `Qt::QueuedConnection` 发信号到主线程 |
| 证书 | `shadow_server_init` 自动生成 `shadow.crt/key`；私钥 `0600`；指纹 = DER SHA-256 小写 |
| 屏幕 | `shadow_server_init` 后读取 `subsystem->virtualScreen`/`monitors`；主屏；>2560×1440 返回 `CONTROL_RESOLUTION_UNSUPPORTED` |
| 端口 | `33900–33999` 探测空闲端口；`shadow_server_start` 同步绑定，失败返回 `CONTROL_INTERNAL`。端口竞争窗口极小，B6 可补逐端口重试 |
| 停止阻塞 | `shadow_server_stop` 会等待客户端退出；调用方必须先让手机断开 RDP（207 流程）或依赖 `shadow_client_boardcast_quit`。RQ1 必须测量最坏停止时间；helper 后端可用进程终止兜底（G1） |

### 3.2 G1 helper 约束（仅当 RQ1 选 helper）

- 同一 `RemoteControlServer` 接口，`HelperRemoteControlServer` 作为另一实现；
- helper 是 `dde-cooperation` 子进程，仅通过 `QLocalSocket` 通信：
  - socket 路径 `XDG_RUNTIME_DIR/dde-cooperation/control-<pid>.sock`，权限 `0600`；
  - 命令：`start`（Config JSON）、`stop`；事件：`started`、`clientConnected`、`clientDisconnected`、`failed`、`stopped`；
  - 凭据只经同 UID 的本地 socket 传递，不写文件、不进命令行参数；
- 会话协议（205–208）、UI、隧道注册全部不变；helper 只替换 shadow 承载进程；
- 崩溃恢复：helper 退出 → PC 视为 `clientDisconnected`/`failed`，按状态机清理并发 208。

## 4. PC 状态机/集成接口

```cpp
// src/lib/cooperation/core/net/control/phonecontrolmanager.h
namespace cooperation_core::control {

class PhoneControlManager : public QObject
{
    Q_OBJECT
public:
    static PhoneControlManager *instance();

    // 会话工作线程调用；同步返回 205 的响应 JSON（DO_WAIT / PROTOCOL_ERROR）
    static std::string handleSyncMessage(int mask, const std::string &json);

    // 主线程处理（由 networkutil 的 queued invoke 调用）
    Q_INVOKABLE void onApplyControl(const QString &peerIp, const QByteArray &json);
    Q_INVOKABLE void onControlResult(const QString &peerIp, const QByteArray &json);
    Q_INVOKABLE void onControlStop(const QString &peerIp, const QByteArray &json);
    Q_INVOKABLE void onControlCanceled(const QString &peerIp, const QByteArray &json);
    Q_INVOKABLE void onPeerDisconnected(const QString &peerIp);

Q_SIGNALS:
    void sendMessage(const QString &target, int mask, const QString &json);
    void castWindowCloseRequested();
    void statusWindowShowRequested(const QString &deviceName);
    void statusWindowCloseRequested();
    void errorNotification(const QString &message);
};

}   // namespace cooperation_core::control
```

集成规则：

1. `networkutil.cpp` 的扩展回调只做：
   - 205：JSON 已由会话层解析，这里做字段/长度/版本校验；字段非法回
     `{"v":1,"flag":22,"error":11}`；有效回 `{"v":1,"flag":20}`；然后
     `QMetaObject::invokeMethod(PhoneControlManager::instance(),
     "onApplyControl", Qt::QueuedConnection, ...)`；
   - 206/207/208：回 `{"v":1,"flag":22}`，再 queued invoke 对应槽；
   - 其他 mask 不变。
2. `PhoneControlManager` 发出的 `sendMessage` 连接到
   `NetworkUtil::instance()->sendControlMessage(target, mask, json)`；
3. `NetworkUtil` 新增：

```cpp
void sendControlMessage(const QString &target, int mask, const QString &json);
bool registerTunnelService(const QString &serviceId, quint16 port);   // host 固定 127.0.0.1
void unregisterTunnelService(const QString &serviceId);
QString tunnelPeer() const;    // 现有 TunnelManager::peer() 的只读暴露
```

4. 隧道对端：控制开始时先检查 `tunnelPeer()`；为空或等于 `peerIp` 才 `setTunnelPeer(peerIp)`，
   否则 206 `BUSY`，不得抢占现有 barrier/传输的 peer；
5. 投屏窗口关闭：`PhoneControlManager::castWindowCloseRequested` 连接到
   `PhoneHelper::onScreenMirroringStop()`（公开槽），由它关闭投屏窗口并 `setCasting(false)`；
   状态窗口由 `PhoneControlManager` 自己创建/关闭；
6. 201 `ASK_QUIET`：B5 修改 `PhoneHelper::onScreenMirroring`，仅当同一设备本会话已投屏时免确认；
7. 设置项：`AppSettings::PhoneControlEnabled`，值 `enable_phone_control`（bool，默认 true）；关闭时 205 → 206 `DISABLED`，不启动 shadow。
8. `selfIp` 与会话对端：扩展回调没有 socket 地址，PC 用 `NetworkUtil::getConfirmTargetAddress()`
   （扫码/协同建立会话时记录的手机 IP）校验 205 的 `selfIp`；不一致 206 `PROTOCOL_ERROR`。

### 4.1 线程模型

| 位置 | 线程 | 规则 |
|---|---|---|
| 扩展消息回调 | session worker | 只解析、回同步响应、queued invoke；不碰 UI、不启动 shadow |
| `PhoneControlManager` | 主线程 | 状态机、凭据、shadow 启停、UI、隧道注册 |
| shadow 回调 | shadow 线程 | 只做认证/计数/发 queued 信号；不调用 stop |
| `TunnelManager` | 主线程（Qt socket） | 与现有 barrier/transfer 共用；控制只注册/注销服务 |
| `sendMessage` | 主线程 → session worker | 现有 `sendRpcRequest` 线程安全路径 |

## 5. Android 接口（冻结）

### 5.1 JNI（B4 实现发送/隧道，B3 调用）

```kotlin
// android/modules/cooperation/src/main/java/com/deepin/cooperation/JniCooperation.kt
external fun requestControl(controlId: String, flag: Int): Boolean
external fun stopControl(controlId: String, reason: String)
external fun cancelControl(controlId: String, error: Int, stage: String)
external fun startTunnelForward(service: String): Int   // 返回 127.0.0.1 本地端口，0 失败
external fun stopTunnelForward(service: String)
```

JNI C++ 符号（`cooperation.cpp`）：

```cpp
Java_com_deepin_cooperation_JniCooperation_requestControl(JNIEnv*, jobject, jstring, jint) -> jboolean
Java_com_deepin_cooperation_JniCooperation_stopControl(JNIEnv*, jobject, jstring, jstring)
Java_com_deepin_cooperation_JniCooperation_cancelControl(JNIEnv*, jobject, jstring, jint, jstring)
Java_com_deepin_cooperation_JniCooperation_startTunnelForward(JNIEnv*, jobject, jstring) -> jint
Java_com_deepin_cooperation_JniCooperation_stopTunnelForward(JNIEnv*, jobject, jstring)
```

`SessionHelper` 对应：

```cpp
bool requestControl(const std::string &controlId, int flag);
void stopControl(const std::string &controlId, const std::string &reason);
void cancelControl(const std::string &controlId, int error, const std::string &stage);
int startTunnelForward(const std::string &serviceId);
void stopTunnelForward(const std::string &serviceId);
```

行为：

- `requestControl`：构造 205（`v=1`、`tunnel=true`、`nick=_deviceName`、
  `selfIp=Utils::getLocalIp()`），`sendRpcRequest(_confirmTargetAddress, 205, json)`；
  返回是否已交给会话层；
- `stopControl`/`cancelControl`：构造 207/208，发送后立即返回；
- `startTunnelForward`：B4 的 Android `TunnelManager` 监听 `127.0.0.1:0` 并返回端口；
  B4 合并前可返回 0（B3 用本机端口调试 RDP）；
- 206–208 不由 C++ 主动回调 Java，统一走现有 `onAsyncRpcResult(type, response)`：
  - `type=205`：205 的同步响应；
  - `type=206/207/208`：异步消息。

### 5.2 `RdpActivity` Intent 契约

| extra key | 类型 | 说明 |
|---|---|---|
| `control_id` | String | `controlId` |
| `rdp_host` | String | 固定 `127.0.0.1` |
| `rdp_port` | Int | 隧道本地端口 |
| `rdp_user` | String | 206 `username` |
| `rdp_password` | String | 206 `password` |
| `rdp_cert_fingerprint` | String | `sha256:<64 hex>` |
| `rdp_width` | Int | 206 `width` |
| `rdp_height` | Int | 206 `height` |
| `rdp_fps` | Int | 206 `fps` |

`RdpActivity` 行为：

- 启动 aFreeRDP 会话（TLS，NLA/RDP security 关闭）；
- TLS 证书回调按 `rdp_cert_fingerprint` 固定校验，失败断开并通知协调器 `TLS_FAILED`；
- 触摸：单指点击=左键，单指拖动=左键拖动，双指滑动=滚轮；
- 软键盘开关；Unicode 输入；硬件键映射；
- 连接成功/断开通过 `ControlSessionCoordinator` 回调，不使用 Activity result 传递敏感凭据；
- 退出时清空密码字段，不写入 SharedPreferences/日志。

### 5.3 手机状态机协调器（B3）

```kotlin
// android/app/src/main/java/com/deepin/assistant/control/ControlSessionCoordinator.kt
object ControlSessionCoordinator {
    fun onRpcResult(type: Int, response: String)
    fun requestControl(deviceName: String)
    fun switchBackToCast()
    fun onRdpConnected(controlId: String)
    fun onRdpDisconnected(controlId: String, error: Int)
    fun onSessionDisconnected()
}
```

- 只允许 `Idle/Cast` 发起控制；
- 维护 `controlId`、`wasCasting`、60 s/5 s/10 s 计时；
- 控制开始时调用 `MainService.pauseCaptureForControl()`，结束时 `resumeCaptureAfterControl()`；
- 切回投屏：`resumeCaptureAfterControl()` → `JniCooperation.sendProjection(deviceName, 5900)`
  （现有方法，flag 由 B5 改为 `ASK_QUIET`；B3 可先复用现有 201 流程）。

### 5.4 采集暂停/恢复（B3）

现有 `MediaProjectionService.stopScreenCapture()` 会 `mMediaProjection.stop()`，导致重新授权，
**控制切换不得调用它**。B3 新增：

```kotlin
// MediaProjectionService
fun pauseCapture()   // 释放 VirtualDisplay/ImageReader，保留 MediaProjection 与 token
fun resumeCapture()  // 用同一 MediaProjection 重建 VirtualDisplay/ImageReader
```

约束：

- `pauseCapture` 不调用 `mMediaProjection.stop()`、不销毁 `MainService`/前台通知；
- `resumeCapture` 不重新弹 MediaProjection 授权；
- 20 次切换后授权次数仍为 1（B5 验收）。

### 5.5 Android 隧道（B4）

- 在 `android/modules/cooperation/src/main/cpp/manager/` 增加非 Qt 的 `TunnelManager`/
  `tunnelproto.h`，协议与 PC `src/lib/common/session/tunnelproto.h` **完全一致**：
  OPEN/OPEN_ACK JSON，DATA/ACK/CLOSE 二进制，16 KiB 分片、256 KiB 窗口；
- `SessionManager`/`SessionWorker` 增加 `sendTunnelMessage`、`onTunnelMessage` 路由；
- `startTunnelForward("rdp")`：本地监听 `127.0.0.1:0`，每条连接发 OPEN，
  ACK 后与 PC 的 `rdp` 服务双向转发；
- 只允许 `rdp`（以及后续显式注册的服务），禁止对端指定 host/port；
- 断网/OPEN 超时 5 s，返回 0 并清理。

## 6. 构建与依赖

### 6.1 PC

| 项 | 要求 |
|---|---|
| 构建依赖 | `freerdp3-dev`（含 `FreeRDP-Shadow` CMake config、`freerdp-shadow`/`freerdp-shadow-subsystem` target） |
| 运行依赖 | `libfreerdp-shadow3-3`、`libfreerdp-shadow-subsystem3-3` |
| CMake | `find_package(FreeRDP-Shadow QUIET)`；找到则定义 `ENABLE_PHONE_CONTROL=1` 并链接 target；未找到则 `ENABLE_PHONE_CONTROL=0`，`FreeRdpShadowServer::available()` 返回 false |
| 版本 | FreeRDP `>= 3.22`（3.22 验证） |
| 架构 | 仅 Linux/X11；Windows/Android 构建不启用 |
| 测试 | `coop_tests`/`manager_tests` 增加控制协议与状态机用例；真实 shadow 用例用环境变量 `COO_TEST_FREERDP=1` + `DISPLAY` 跳过/启用 |

CMake 片段（B2 参考）：

```cmake
find_package(FreeRDP-Shadow QUIET)
if(TARGET freerdp-shadow AND TARGET freerdp-shadow-subsystem)
    target_compile_definitions(cooperation-core PRIVATE ENABLE_PHONE_CONTROL=1)
    target_link_libraries(cooperation-core PRIVATE freerdp-shadow freerdp-shadow-subsystem)
else()
    target_compile_definitions(cooperation-core PRIVATE ENABLE_PHONE_CONTROL=0)
endif()
```

> 用 `if(TARGET ...)` 判断最稳；`FreeRDP-Shadow_FOUND` 含连字符，若用变量需写
> `if(${FreeRDP-Shadow_FOUND})`，不能直接 `if(FreeRDP-Shadow_FOUND)`（实测不生效）。

> 已验证（3.22）：`find_package(FreeRDP-Shadow QUIET)` 成功后 target
> `freerdp-shadow`/`freerdp-shadow-subsystem` 存在，`${FreeRDP-Shadow_FOUND}` 为 1。

### 6.2 Android

| 项 | 要求 |
|---|---|
| 模块 | `:modules:freerdp`（aFreeRDP/FreeRDPCore 封装） |
| ABI | `arm64-v8a`、`armeabi-v7a` |
| NDK | 固定 `27.0.11902837`（与现有 cooperation 模块一致） |
| FreeRDP | 固定 3.22.0；`WITH_MEDIACODEC=1` 可选，默认关闭 |
| 产物 | `jniLibs/<abi>/libfreerdp*.so`；构建脚本 `android/scripts/build-freerdp-android.sh` 可复现 |
| APK 增量 | ≤15 MB（RQ2） |
| 证书 | 不忽略；按 206 指纹固定 |
| 版本 | `minSdk 26`、`targetSdk 34` 与现有模块一致 |

## 7. 棒次边界

| 棒次 | 必须做 | 不得做 |
|---|---|---|
| B2 | `ControlMessage`/枚举、`RemoteControlServer`、`FreeRdpShadowServer`、凭据/证书、205–208 处理、确认/状态 UI、隧道注册 | 不改 201–203；不做 Android 代码；不做 4K/Wayland/剪贴板 |
| B3 | `:modules:freerdp`、`RdpActivity`、证书固定、输入、`pauseCapture/resumeCapture`、手机协调器 | 不改 205–208 字段；不实现隧道（B4）；不重复申请 MediaProjection |
| B4 | Android 隧道（OPEN/ACK/DATA/ACK/CLOSE）、`rdp` 服务、JNI `startTunnelForward/stopTunnelForward` | 不改 PC 协议/UI；不开放入站端口；不做直连 |
| B5 | 201 `ASK_QUIET` 免确认、投屏↔控制联调、20 次切换、失败回退、时序图 | 不改协议；不新增消息；不做 B6 的性能调优 |
| B6 | 性能/安全/打包/翻译、FreeRDP 依赖打包、崩溃恢复 | 不改协议/接口签名 |

## 8. 代码规范

- 新增文件 SPDX 头写 `2026`；修改现有文件把结束年份同步到 `2026`；
- 注释/日志不出现密码、私钥、完整指纹；日志包含 `controlId`/peer/错误码即可；
- Qt 对象生命周期跟随 `NetworkUtilPrivate`/`PhoneHelper`，不得泄漏 shadow 线程；
- 所有新增字符串走 `tr()`，B6 统一翻译；
- 测试文件按仓库现有 GTest/QtTest 风格，不引入新测试框架。
