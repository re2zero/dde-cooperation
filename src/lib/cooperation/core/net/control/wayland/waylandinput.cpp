// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "waylandinput.h"

#include "waylandconnection.h"

#include "common/log.h"

#include <freerdp/input.h>
#include <winpr/input.h>

#include <wayland-client.h>

#include <virtual-keyboard-client-protocol.h>
#include <virtual-pointer-client-protocol.h>

#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <linux/memfd.h>
#include <sys/eventfd.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace cooperation_core {
namespace control {
namespace wayland {

namespace {

uint32_t monotonicMs()
{
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint32_t>((static_cast<uint64_t>(ts.tv_sec) * 1000
                                  + static_cast<uint64_t>(ts.tv_nsec) / 1000000)
                                 & 0xFFFFFFFFULL);
}

// RDP encodes the wheel rotation in the low byte (120 per notch). Wayland
// expects ~10 units per notch, so scale rather than sending a fixed step.
double wheelAmount(uint16_t flags)
{
    const int raw = flags & 0xFF;
    const double amount = raw > 0 ? std::max(1.0, raw / 12.0) : 10.0;
    return (flags & PTR_FLAGS_WHEEL_NEGATIVE) ? -amount : amount;
}

int createAnonymousFile(size_t size)
{
    int fd = static_cast<int>(syscall(SYS_memfd_create, "dde-cooperation-keymap",
                                      MFD_CLOEXEC));
    if (fd < 0)
        return -1;

    if (ftruncate(fd, static_cast<off_t>(size)) < 0) {
        close(fd);
        return -1;
    }

    return fd;
}

}   // namespace

WaylandInput::WaylandInput(WaylandConnection *connection, rdpShadowSubsystem *subsystem)
    : m_connection(connection)
    , m_subsystem(subsystem)
{
    m_eventFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
}

WaylandInput::~WaylandInput()
{
    if (m_keyboard)
        zwp_virtual_keyboard_v1_destroy(m_keyboard);
    if (m_pointer)
        zwlr_virtual_pointer_v1_destroy(m_pointer);

    if (m_xkbState)
        xkb_state_unref(m_xkbState);
    if (m_xkbKeymap)
        xkb_keymap_unref(m_xkbKeymap);
    if (m_xkbContext)
        xkb_context_unref(m_xkbContext);

    if (m_eventFd >= 0)
        close(m_eventFd);
}

bool WaylandInput::init(QString *reason)
{
    if (!m_connection) {
        if (reason)
            *reason = QStringLiteral("input context invalid");
        return false;
    }

    if (m_eventFd < 0) {
        if (reason)
            *reason = QStringLiteral("eventfd unavailable");
        return false;
    }

    auto *display = m_connection->display();
    auto *seat = m_connection->seat();
    auto *keyboardManager = m_connection->virtualKeyboardManager();
    if (display && seat && keyboardManager) {
        m_keyboard =
                zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(keyboardManager, seat);
        if (m_keyboard && !createKeymap()) {
            WLOG << "phone control: virtual keyboard keymap upload failed";
            zwp_virtual_keyboard_v1_destroy(m_keyboard);
            m_keyboard = nullptr;
        }
    }

    auto *pointerManager = m_connection->virtualPointerManager();
    if (display && seat && pointerManager) {
        if (m_connection->virtualPointerVersion() >= 2) {
            m_pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer_with_output(
                    pointerManager, seat, m_connection->output());
        } else {
            m_pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(pointerManager,
                                                                               seat);
        }
    }

    if (!m_keyboard || !m_keymapReady) {
        if (reason)
            *reason = QStringLiteral("virtual keyboard unavailable");
        return false;
    }
    if (!m_pointer) {
        if (reason)
            *reason = QStringLiteral("virtual pointer unavailable");
        return false;
    }
    return true;
}

bool WaylandInput::createKeymap()
{
    if (!m_keyboard)
        return false;

    m_xkbContext = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!m_xkbContext)
        return false;

    const xkb_rule_names names = { "evdev", "pc105", "us", nullptr, nullptr };
    m_xkbKeymap = xkb_keymap_new_from_names(m_xkbContext, &names,
                                            XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!m_xkbKeymap)
        return false;

    m_xkbState = xkb_state_new(m_xkbKeymap);
    if (!m_xkbState)
        return false;

    char *keymapString = xkb_keymap_get_as_string(m_xkbKeymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    if (!keymapString)
        return false;
    m_keymapText = keymapString;
    free(keymapString);

    if (!uploadKeymap(m_xkbKeymap))
        return false;

    m_keymapReady = true;
    return true;
}

bool WaylandInput::uploadKeymap(xkb_keymap *keymap)
{
    if (!m_keyboard || !keymap)
        return false;

    char *keymapString = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    if (!keymapString)
        return false;

    const size_t size = std::strlen(keymapString) + 1;
    const int fd = createAnonymousFile(size);
    if (fd < 0) {
        free(keymapString);
        return false;
    }

    size_t written = 0;
    while (written < size) {
        const ssize_t n = write(fd, keymapString + written, size - written);
        if (n <= 0) {
            close(fd);
            free(keymapString);
            return false;
        }
        written += static_cast<size_t>(n);
    }
    lseek(fd, 0, SEEK_SET);
    zwp_virtual_keyboard_v1_keymap(m_keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd,
                                   static_cast<uint32_t>(size));
    close(fd);
    free(keymapString);
    return true;
}

void WaylandInput::sendUnicodeKeysym(xkb_keysym_t sym)
{
    // The US keymap is reused for characters it already contains. Anything
    // else is typed through a temporary keymap that remaps the unused <I255>
    // key to the requested Unicode keysym. The base keymap is restored in the
    // same flush, so the seat layout is unchanged between characters.
    static constexpr const char *marker = "key <I255>";
    const size_t begin = m_keymapText.find(marker);
    if (begin == std::string::npos) {
        WLOG << "phone control: spare key missing from uploaded keymap";
        return;
    }

    const size_t endMarker = m_keymapText.find("};", begin);
    if (endMarker == std::string::npos) {
        WLOG << "phone control: malformed uploaded keymap";
        return;
    }
    const size_t end = endMarker + 2;

    char replacement[64];
    const int length = std::snprintf(replacement, sizeof(replacement),
                                     "key <I255> { [ 0x%08x ] };",
                                     static_cast<unsigned>(sym));
    if (length <= 0 || static_cast<size_t>(length) >= sizeof(replacement))
        return;

    std::string text = m_keymapText;
    text.replace(begin, end - begin, replacement, static_cast<size_t>(length));

    xkb_keymap *temporary = xkb_keymap_new_from_string(m_xkbContext, text.c_str(),
                                                       XKB_KEYMAP_FORMAT_TEXT_V1,
                                                       XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!temporary) {
        WLOG << "phone control: temporary unicode keymap failed";
        return;
    }

    if (!uploadKeymap(temporary)) {
        xkb_keymap_unref(temporary);
        return;
    }

    // Keymaps are ~32 KiB each. Flush and wait for the compositor before
    // sending the key so a full socket buffer cannot strand the keymap/key
    // requests behind the base-keymap restore request.
    auto *display = m_connection ? m_connection->display() : nullptr;
    if (display)
        wl_display_roundtrip(display);

    const uint32_t keycode = 255 - 8;   // <I255> is XKB keycode 255
    zwp_virtual_keyboard_v1_modifiers(m_keyboard, 0, 0, 0, 0);
    zwp_virtual_keyboard_v1_key(m_keyboard, monotonicMs(), keycode,
                                WL_KEYBOARD_KEY_STATE_PRESSED);
    zwp_virtual_keyboard_v1_key(m_keyboard, monotonicMs(), keycode,
                                WL_KEYBOARD_KEY_STATE_RELEASED);
    uploadKeymap(m_xkbKeymap);
    sendModifiers();
    if (display)
        wl_display_flush(display);

    xkb_keymap_unref(temporary);
}

void WaylandInput::post(const Event &event)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue.push_back(event);
    }

    if (m_eventFd >= 0) {
        const uint64_t one = 1;
        const ssize_t n = write(m_eventFd, &one, sizeof(one));
        Q_UNUSED(n)
    }
}

void WaylandInput::postKeyboard(uint16_t flags, uint8_t code)
{
    post({ EventType::Keyboard, flags, code, 0, 0 });
}

void WaylandInput::postUnicode(uint16_t flags, uint16_t code)
{
    post({ EventType::Unicode, flags, code, 0, 0 });
}

void WaylandInput::postMouse(uint16_t flags, uint16_t x, uint16_t y)
{
    post({ EventType::Mouse, flags, x, static_cast<int16_t>(y), 0 });
}

void WaylandInput::postRelative(uint16_t flags, int16_t dx, int16_t dy)
{
    post({ EventType::Relative, flags, 0, dx, dy });
}

void WaylandInput::postExtended(uint16_t flags, uint16_t x, uint16_t y)
{
    post({ EventType::Extended, flags, x, static_cast<int16_t>(y), 0 });
}

void WaylandInput::dispatch()
{
    std::deque<Event> events;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        events.swap(m_queue);
    }

    for (const auto &event : events) {
        switch (event.type) {
        case EventType::Keyboard:
            sendKeyboard(event.flags, static_cast<uint8_t>(event.code));
            break;
        case EventType::Unicode:
            sendUnicode(event.flags, event.code);
            break;
        case EventType::Mouse:
            sendMouse(event.flags, event.code, static_cast<uint16_t>(event.dy));
            break;
        case EventType::Relative:
            sendRelative(event.flags, event.dx, event.dy);
            break;
        case EventType::Extended:
            sendExtended(event.flags, event.code, static_cast<uint16_t>(event.dy));
            break;
        }
    }

    if (m_connection && m_connection->display() && !events.empty())
        wl_display_flush(m_connection->display());
}

void WaylandInput::sendLinuxKey(uint32_t xkbKeycode, bool pressed)
{
    if (!m_keyboard || !m_keymapReady || xkbKeycode < 8)
        return;

    const uint32_t evdevKeycode = xkbKeycode - 8;
    const uint32_t state =
            pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED;
    zwp_virtual_keyboard_v1_key(m_keyboard, monotonicMs(), evdevKeycode, state);

    if (m_xkbState) {
        xkb_state_update_key(m_xkbState, xkbKeycode, pressed ? XKB_KEY_DOWN : XKB_KEY_UP);
        sendModifiers();
    }
}

void WaylandInput::sendModifiers()
{
    if (!m_keyboard || !m_xkbState)
        return;

    const xkb_mod_mask_t depressed =
            xkb_state_serialize_mods(m_xkbState, XKB_STATE_MODS_DEPRESSED);
    const xkb_mod_mask_t latched =
            xkb_state_serialize_mods(m_xkbState, XKB_STATE_MODS_LATCHED);
    const xkb_mod_mask_t locked =
            xkb_state_serialize_mods(m_xkbState, XKB_STATE_MODS_LOCKED);
    const xkb_layout_index_t group =
            xkb_state_serialize_layout(m_xkbState, XKB_STATE_LAYOUT_EFFECTIVE);
    zwp_virtual_keyboard_v1_modifiers(m_keyboard, depressed, latched, locked, group);
}

void WaylandInput::sendKeyboard(uint16_t flags, uint8_t code)
{
    const bool release = (flags & KBD_FLAGS_RELEASE) != 0;
    const bool extended = (flags & KBD_FLAGS_EXTENDED) != 0;

    DWORD scancode = code;
    if (extended)
        scancode |= KBDEXT;

    DWORD vkcode = GetVirtualKeyCodeFromVirtualScanCode(scancode,
                                                        WINPR_KBD_TYPE_IBM_ENHANCED);
    if (extended)
        vkcode |= KBDEXT;

    const DWORD xkbKeycode = GetKeycodeFromVirtualKeyCode(vkcode, WINPR_KEYCODE_TYPE_XKB);
    if (xkbKeycode)
        sendLinuxKey(xkbKeycode, !release);
}

void WaylandInput::sendUnicode(uint16_t flags, uint16_t code)
{
    // The client sends a press followed by a release for IME text. The whole
    // character is typed on the press; ignore the matching release.
    if (flags & KBD_FLAGS_RELEASE)
        return;

    if (code == 0 || (code >= 0xD800 && code <= 0xDFFF))
        return;

    if (!m_keymapReady || !m_xkbKeymap) {
        if (!m_unicodeWarningLogged) {
            WLOG << "phone control: unicode input unavailable without a keymap";
            m_unicodeWarningLogged = true;
        }
        return;
    }

    const xkb_keysym_t sym = xkb_utf32_to_keysym(code);
    if (sym == XKB_KEY_NoSymbol)
        return;

    // Reuse a key already present in the US layout, including the Shift level.
    // Characters outside the layout need a temporary keymap (W3).
    for (xkb_keycode_t keycode = 8; keycode < 256; ++keycode) {
        const int levels = xkb_keymap_num_levels_for_key(m_xkbKeymap, keycode, 0);
        for (int level = 0; level < levels; ++level) {
            const xkb_keysym_t *syms = nullptr;
            const int count =
                    xkb_keymap_key_get_syms_by_level(m_xkbKeymap, keycode, 0, level, &syms);
            bool found = false;
            for (int i = 0; i < count; ++i) {
                if (syms[i] == sym) {
                    found = true;
                    break;
                }
            }
            if (!found)
                continue;

            if (level > 1)
                break;

            const uint32_t shiftKeycode = 50;   // evdev KEY_LEFTSHIFT + 8
            if (level == 1)
                sendLinuxKey(shiftKeycode, true);
            sendLinuxKey(keycode, true);
            sendLinuxKey(keycode, false);
            if (level == 1)
                sendLinuxKey(shiftKeycode, false);
            return;
        }
    }

    sendUnicodeKeysym(sym);
}

void WaylandInput::sendAxis(uint32_t axis, double value)
{
    if (!m_pointer)
        return;

    const uint32_t time = monotonicMs();
    zwlr_virtual_pointer_v1_axis_source(m_pointer, WL_POINTER_AXIS_SOURCE_WHEEL);
    zwlr_virtual_pointer_v1_axis(m_pointer, time, axis, wl_fixed_from_double(value));
    zwlr_virtual_pointer_v1_frame(m_pointer);
}

void WaylandInput::sendMouse(uint16_t flags, uint16_t x, uint16_t y)
{
    if (!m_pointer)
        return;


    auto *surface = m_subsystem && m_subsystem->server ? m_subsystem->server->surface
                                                       : nullptr;
    const uint32_t width = surface ? surface->width : m_connection->outputWidth();
    const uint32_t height = surface ? surface->height : m_connection->outputHeight();
    if (width == 0 || height == 0)
        return;

    const uint32_t px = std::min<uint32_t>(x, width - 1);
    const uint32_t py = std::min<uint32_t>(y, height - 1);
    bool any = false;

    if (flags & PTR_FLAGS_MOVE) {
        zwlr_virtual_pointer_v1_motion_absolute(m_pointer, monotonicMs(), px, py, width,
                                                height);
        any = true;
    }

    if (flags & PTR_FLAGS_WHEEL) {
        sendAxis(WL_POINTER_AXIS_VERTICAL_SCROLL, wheelAmount(flags));
    } else if (flags & PTR_FLAGS_HWHEEL) {
        sendAxis(WL_POINTER_AXIS_HORIZONTAL_SCROLL, wheelAmount(flags));
    } else {
        uint32_t button = 0;
        if (flags & PTR_FLAGS_BUTTON1)
            button = BTN_LEFT;
        else if (flags & PTR_FLAGS_BUTTON2)
            button = BTN_RIGHT;
        else if (flags & PTR_FLAGS_BUTTON3)
            button = BTN_MIDDLE;

        if (button) {
            const uint32_t state = (flags & PTR_FLAGS_DOWN)
                    ? WL_POINTER_BUTTON_STATE_PRESSED
                    : WL_POINTER_BUTTON_STATE_RELEASED;
            zwlr_virtual_pointer_v1_button(m_pointer, monotonicMs(), button, state);
            any = true;
        }
    }

    if (any)
        zwlr_virtual_pointer_v1_frame(m_pointer);
}

void WaylandInput::sendRelative(uint16_t flags, int16_t dx, int16_t dy)
{
    if (!m_pointer)
        return;

    bool any = false;
    if (flags & PTR_FLAGS_MOVE) {
        zwlr_virtual_pointer_v1_motion(m_pointer, monotonicMs(), wl_fixed_from_int(dx),
                                       wl_fixed_from_int(dy));
        any = true;
    }

    uint32_t button = 0;
    if (flags & PTR_FLAGS_BUTTON1)
        button = BTN_LEFT;
    else if (flags & PTR_FLAGS_BUTTON2)
        button = BTN_RIGHT;
    else if (flags & PTR_FLAGS_BUTTON3)
        button = BTN_MIDDLE;
    else if (flags & PTR_XFLAGS_BUTTON1)
        button = BTN_SIDE;
    else if (flags & PTR_XFLAGS_BUTTON2)
        button = BTN_EXTRA;

    if (button) {
        const uint32_t state = (flags & PTR_FLAGS_DOWN)
                ? WL_POINTER_BUTTON_STATE_PRESSED
                : WL_POINTER_BUTTON_STATE_RELEASED;
        zwlr_virtual_pointer_v1_button(m_pointer, monotonicMs(), button, state);
        any = true;
    }

    if (any)
        zwlr_virtual_pointer_v1_frame(m_pointer);
}

void WaylandInput::sendExtended(uint16_t flags, uint16_t x, uint16_t y)
{
    if (!m_pointer)
        return;

    auto *surface = m_subsystem && m_subsystem->server ? m_subsystem->server->surface
                                                       : nullptr;
    const uint32_t width = surface ? surface->width : m_connection->outputWidth();
    const uint32_t height = surface ? surface->height : m_connection->outputHeight();
    if (width == 0 || height == 0)
        return;

    const uint32_t px = std::min<uint32_t>(x, width - 1);
    const uint32_t py = std::min<uint32_t>(y, height - 1);
    zwlr_virtual_pointer_v1_motion_absolute(m_pointer, monotonicMs(), px, py, width, height);

    uint32_t button = 0;
    if (flags & PTR_XFLAGS_BUTTON1)
        button = BTN_SIDE;
    else if (flags & PTR_XFLAGS_BUTTON2)
        button = BTN_EXTRA;

    if (button) {
        const uint32_t state = (flags & PTR_XFLAGS_DOWN)
                ? WL_POINTER_BUTTON_STATE_PRESSED
                : WL_POINTER_BUTTON_STATE_RELEASED;
        zwlr_virtual_pointer_v1_button(m_pointer, monotonicMs(), button, state);
    }

    zwlr_virtual_pointer_v1_frame(m_pointer);
}

}   // namespace wayland
}   // namespace control
}   // namespace cooperation_core
