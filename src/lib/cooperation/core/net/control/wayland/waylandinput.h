// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef WAYLAND_INPUT_H
#define WAYLAND_INPUT_H

#include <freerdp/server/shadow.h>

#include <QString>

#include <xkbcommon/xkbcommon.h>

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>

struct zwp_virtual_keyboard_v1;
struct zwlr_virtual_pointer_v1;

namespace cooperation_core {
namespace control {
namespace wayland {

class WaylandConnection;

// Input is posted from FreeRDP client threads and drained by the capture
// thread. libwayland-client is never called from more than one thread.
class WaylandInput
{
public:
    WaylandInput(WaylandConnection *connection, rdpShadowSubsystem *subsystem);
    ~WaylandInput();

    WaylandInput(const WaylandInput &) = delete;
    WaylandInput &operator=(const WaylandInput &) = delete;

    bool init(QString *reason);
    int eventFd() const { return m_eventFd; }
    void dispatch();

    void postKeyboard(uint16_t flags, uint8_t code);
    void postUnicode(uint16_t flags, uint16_t code);
    void postMouse(uint16_t flags, uint16_t x, uint16_t y);
    void postRelative(uint16_t flags, int16_t dx, int16_t dy);
    void postExtended(uint16_t flags, uint16_t x, uint16_t y);

private:
    enum class EventType {
        Keyboard,
        Unicode,
        Mouse,
        Relative,
        Extended,
    };

    struct Event {
        EventType type;
        uint16_t flags;
        uint16_t code;
        int16_t dx;
        int16_t dy;
    };

    void post(const Event &event);
    void sendKeyboard(uint16_t flags, uint8_t code);
    void sendUnicode(uint16_t flags, uint16_t code);
    void sendMouse(uint16_t flags, uint16_t x, uint16_t y);
    void sendRelative(uint16_t flags, int16_t dx, int16_t dy);
    void sendExtended(uint16_t flags, uint16_t x, uint16_t y);
    void sendLinuxKey(uint32_t xkbKeycode, bool pressed);
    void sendModifiers();
    void sendAxis(uint32_t axis, double value);
    bool createKeymap();
    bool uploadKeymap(xkb_keymap *keymap);
    void sendUnicodeKeysym(xkb_keysym_t sym);

    WaylandConnection *m_connection { nullptr };
    rdpShadowSubsystem *m_subsystem { nullptr };

    zwp_virtual_keyboard_v1 *m_keyboard { nullptr };
    zwlr_virtual_pointer_v1 *m_pointer { nullptr };

    xkb_context *m_xkbContext { nullptr };
    xkb_keymap *m_xkbKeymap { nullptr };
    xkb_state *m_xkbState { nullptr };
    bool m_keymapReady { false };
    std::string m_keymapText;

    std::mutex m_mutex;
    std::deque<Event> m_queue;
    int m_eventFd { -1 };
    bool m_unicodeWarningLogged { false };
};

}   // namespace wayland
}   // namespace control
}   // namespace cooperation_core

#endif   // WAYLAND_INPUT_H
