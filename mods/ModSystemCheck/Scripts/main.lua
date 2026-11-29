-- SPDX-License-Identifier: MIT
-- Copyright (c) 2026 UE4SS-Android contributors

local character = FindFirstOf("UEtestCharacter")
assert(character:IsValid())
local health = character.TestHealth
assert(health == 100)
print("Initial TestHealth", health)

local count = 0
RegisterHook("UWorld::Tick", function()
    count = count + 1
    print("Tick count", count)
end)
