// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "net/control/wayland/waylandinput.h"

#include <freerdp/input.h>

#include <gtest/gtest.h>

using namespace cooperation_core::control::wayland;

// WaylandInput is compiled with -fno-access-control in this test target, so
// these checks can inspect the private queue without adding test-only APIs.

TEST(WaylandInputTest, PostMouseKeepsYCoordinate)
{
    WaylandInput input(nullptr, nullptr);
    const uint16_t flags = PTR_FLAGS_MOVE | PTR_FLAGS_DOWN | PTR_FLAGS_BUTTON1;

    input.postMouse(flags, 318, 561);

    ASSERT_EQ(input.m_queue.size(), 1u);
    const auto &event = input.m_queue.front();
    EXPECT_EQ(event.type, WaylandInput::EventType::Mouse);
    EXPECT_EQ(event.flags, flags);
    EXPECT_EQ(event.code, 318);
    EXPECT_EQ(event.dx, 0);
    EXPECT_EQ(event.dy, 561);
}

TEST(WaylandInputTest, PostExtendedKeepsYCoordinate)
{
    WaylandInput input(nullptr, nullptr);
    const uint16_t flags = PTR_XFLAGS_DOWN | PTR_XFLAGS_BUTTON1;

    input.postExtended(flags, 1920 - 1, 1080 - 1);

    ASSERT_EQ(input.m_queue.size(), 1u);
    const auto &event = input.m_queue.front();
    EXPECT_EQ(event.type, WaylandInput::EventType::Extended);
    EXPECT_EQ(event.flags, flags);
    EXPECT_EQ(event.code, 1919);
    EXPECT_EQ(event.dx, 0);
    EXPECT_EQ(event.dy, 1079);
}

TEST(WaylandInputTest, PostRelativeKeepsDeltas)
{
    WaylandInput input(nullptr, nullptr);
    const uint16_t flags = PTR_FLAGS_MOVE | PTR_FLAGS_DOWN | PTR_FLAGS_BUTTON1;

    input.postRelative(flags, -12, 34);

    ASSERT_EQ(input.m_queue.size(), 1u);
    const auto &event = input.m_queue.front();
    EXPECT_EQ(event.type, WaylandInput::EventType::Relative);
    EXPECT_EQ(event.flags, flags);
    EXPECT_EQ(event.code, 0);
    EXPECT_EQ(event.dx, -12);
    EXPECT_EQ(event.dy, 34);
}

TEST(WaylandInputTest, PostMouseMaximumCoordinate)
{
    WaylandInput input(nullptr, nullptr);

    input.postMouse(PTR_FLAGS_MOVE, UINT16_MAX, UINT16_MAX);

    ASSERT_EQ(input.m_queue.size(), 1u);
    const auto &event = input.m_queue.front();
    EXPECT_EQ(event.code, UINT16_MAX);
    EXPECT_EQ(event.dy, static_cast<int16_t>(UINT16_MAX));
}
