// SPDX-License-Identifier: GPL-2.0-only
#pragma once

// Local Unix domain socket controller for external automation (such as the
// linapple-mcp server). All functions are called from the frontend main thread.

auto control_socket_init(const char* path) -> bool;
auto control_socket_shutdown() -> void;
auto control_socket_is_active() -> bool;

// Polls incoming commands, advances queued keystrokes / idle waits by one
// frame, and flushes pending responses without blocking the frontend loop.
auto control_socket_tick() -> void;
