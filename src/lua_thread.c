// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "lua.h"

/* 每个 Lua 状态在 UE 游戏线程上创建、使用并销毁。 */
void LuaLockInitial(lua_State* state)
{
    (void)state;
}

void LuaLock(lua_State* state)
{
    (void)state;
}

void LuaUnlock(lua_State* state)
{
    (void)state;
}
