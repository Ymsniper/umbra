#pragma once
// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// Host window lookup and input. Rust owns the overlay window and its shape.
#include <sys/types.h>
#include <cstdint>

namespace ovl {
bool init();
void shutdown();
bool gameRect(pid_t gamePid, int& x, int& y, int& w, int& h, uint32_t& sibling, uint32_t& client);
bool lmbDown();
bool rmbDown();
bool mmbDown();
bool keyDown(int key);

enum Key { KeyHome = 0, KeyInsert, KeyEnd, KeyPageDown };

}  // namespace ovl
