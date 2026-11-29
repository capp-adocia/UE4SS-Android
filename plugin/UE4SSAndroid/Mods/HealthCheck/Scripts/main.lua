-- SPDX-License-Identifier: MIT
-- Copyright (c) 2026 UE4SS-Android contributors

local character = FindFirstOf("UEtestCharacter")
assert(character:IsValid(), "UEtestCharacter was not found")

local before = character.TestHealth
assert(before == 100, "expected initial TestHealth 100, got " .. tostring(before))
print("TestHealth before =", before)

character:AddHealth(25)

local after = character.TestHealth
assert(after == 125, "expected final TestHealth 125, got " .. tostring(after))
print("TestHealth after =", after)
print("HealthCheck PASS")
