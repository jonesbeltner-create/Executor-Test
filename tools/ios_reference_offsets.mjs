#!/usr/bin/env node
// Generates data/offsets_ios_reference.json — an iOS Luau reference offset set
// adapted from the published research in Leeksov/roblox-ios-executor
// (docs/ABI_SPEC.md, MIT) and shiedless/roblox-ios-luau-vm-notes.
//
// IMPORTANT:
//   * Every address below is tied to the RobloxLib build Leeksov reversed
//     (late 2026). Roblox reshuffles Luau struct layouts and moves RVAs on
//     every update, so these values MUST be re-verified on your own build.
//   * This reference covers only the Luau side (functions + ABI fields).
//     DataModel / Instance / TaskScheduler offsets still need a full iOS dump
//     before Attach can pass diagnostics.
//   * On iOS the VM lives in RobloxLib.framework/RobloxLib (arm64) and there
//     is no Hyperion/Byfron. luau_load takes BYTECODE, not source.
//
// Usage: node tools/ios_reference_offsets.mjs [outJson]

import { writeFileSync, mkdirSync } from "node:fs";
import { dirname, resolve } from "node:path";

const root = resolve(dirname(new URL(import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, "$1")), "..");
const outPath = resolve(process.argv[2] ?? resolve(root, "data/offsets_ios_reference.json"));

// Function RVAs in RobloxLib (from docs/ABI_SPEC.md, "Key function addresses").
const functions = {
  // Existing schema paths
  "Luau.luau_load": 0x43e2ce8,
  "Luau.lua_resume": 0x43c7d94,
  "Luau.luaF_newproto": 0x43c8758,
  "Luau.luaF_newLclosure": 0x43c87dc,
  "Luau.luaH_clone": 0x43d6524,
  "Luau.luaH_new": 0x43d581c,
  "Luau.luaD_reallocstack": 0x43c7538,
  "OpcodeLookupTable": 0x53d1480, // T1: wire -> internal opcode table
  "OpcodeDecodeTable": 0x53d1580, // T2: internal -> standard opcode table
  // Additional iOS-only paths (new entries use the object form)
  "Luau.lua_newthread": 0x43b8bcc,
  "Luau.luaE_newthread": 0x43d1488,
  "Luau.luaD_resume": 0x43c8024,
  "Luau.luaF_newCclosure": 0x43c88f0,
  "Luau.luaS_newlstr": 0x43d2010,
  "Luau.luaD_reallocCI": 0x43c7700,
  "Luau.luaD_reserve": 0x43b886c,
  "Luau.luaM_newgco": 0x43cf674,
  "Luau.luaM_new": 0x43cf4ec,
  "Luau.getOpLength": 0x3859a1c,
  "Luau.userthread_callback": 0x17a9e2c,
  "Luau.lua_getthreaddata": 0x43bbc24,
  "Luau.lua_setthreaddata": 0x43bbc2c,
};

// Struct field offsets from the emulation-verified ABI_SPEC.md.
const abiFields = {
  "Luau.Abi.TValue.value": 0x00,
  "Luau.Abi.TValue.tt": 0x0c,
  "Luau.Abi.lua_State.tt": 0x00,
  "Luau.Abi.lua_State.memcat": 0x01,
  "Luau.Abi.lua_State.marked": 0x02,
  "Luau.Abi.lua_State.status": 0x03,
  "Luau.Abi.lua_State.isactive": 0x06,
  "Luau.Abi.lua_State.nCcalls": 0x08,
  "Luau.Abi.lua_State.baseCcalls": 0x0a,
  "Luau.Abi.lua_State.stacksize": 0x10,
  "Luau.Abi.lua_State.size_ci": 0x14,
  "Luau.Abi.lua_State.gclist": 0x18,
  "Luau.Abi.lua_State.openupval": 0x20,
  "Luau.Abi.lua_State.namecall": 0x28,
  "Luau.Abi.lua_State.global": 0x30,
  "Luau.Abi.lua_State.base": 0x38,
  "Luau.Abi.lua_State.stack": 0x40,
  "Luau.Abi.lua_State.stack_last": 0x48,
  "Luau.Abi.lua_State.ci": 0x50,
  "Luau.Abi.lua_State.top": 0x58,
  "Luau.Abi.lua_State.end_ci": 0x60,
  "Luau.Abi.lua_State.base_ci": 0x68,
  "Luau.Abi.lua_State.gt": 0x70,
  "Luau.Abi.lua_State.userdata": 0x78,
  "Luau.Abi.lua_State.size": 0x80,
  "Luau.Abi.ExtraSpace.size": 0xb0,
  "Luau.Abi.ExtraSpace.capabilities": 0x40,
  "Luau.Abi.ExtraSpace.time": 0x80,
  "Luau.Abi.CallInfo.top": 0x00,
  "Luau.Abi.CallInfo.func": 0x10,
  "Luau.Abi.CallInfo.base": 0x18,
  "Luau.Abi.CallInfo.savedpc": 0x20,
  "Luau.Abi.CallInfo.flags": 0x2c,
  "Luau.Abi.CallInfo.size": 0x30,
  "Luau.Abi.global_State.callbacks": 0x508,
  "Luau.Abi.global_State.userthread_cb": 0x530,
  "Luau.Abi.Proto.tag": 0x00,
  "Luau.Abi.Proto.memcat": 0x01,
  "Luau.Abi.Proto.bytebits": 0x03,
  "Luau.Abi.Proto.source": 0x20,
  "Luau.Abi.Proto.p": 0x40,
  "Luau.Abi.Proto.codeentry": 0x68,
  "Luau.Abi.Proto.k": 0x78,
  "Luau.Abi.Proto.code": 0x80,
  "Luau.Abi.Proto.sizep": 0x94,
  "Luau.Abi.Proto.sizek": 0x98,
  "Luau.Abi.Proto.sizecode": 0x9c,
  "Luau.Abi.Proto.linedefined": 0xac,
  "Luau.Abi.Proto.bytecodeid": 0xbc,
  "Luau.Abi.Proto.size": 0xd8,
  "Luau.Abi.Closure.tag": 0x00,
  "Luau.Abi.Closure.isC": 0x03,
  "Luau.Abi.Closure.nups": 0x04,
  "Luau.Abi.Closure.env": 0x10,
  "Luau.Abi.Closure.l.p": 0x18,
  "Luau.Abi.Closure.l.uprefs": 0x20,
  "Luau.Abi.Closure.c.f": 0x18,
  "Luau.Abi.Closure.c.cont": 0x20,
  "Luau.Abi.Closure.c.debugname": 0x28,
  "Luau.Abi.Closure.c.upvals": 0x38,
  "Luau.Abi.TString.tag": 0x00,
  "Luau.Abi.TString.atom": 0x04,
  "Luau.Abi.TString.next": 0x08,
  "Luau.Abi.TString.hash": 0x10,
  "Luau.Abi.TString.len": 0x14,
  "Luau.Abi.TString.data": 0x18,
  "Luau.Abi.LuaTable.tag": 0x00,
  "Luau.Abi.LuaTable.lsizenode": 0x04,
  "Luau.Abi.LuaTable.flags": 0x05,
  "Luau.Abi.LuaTable.sizearray": 0x08,
  "Luau.Abi.LuaTable.node": 0x10,
  "Luau.Abi.LuaTable.array": 0x18,
  "Luau.Abi.LuaTable.metatable": 0x20,
  "Luau.Abi.LuaTable.gclist": 0x28,
  "Luau.Abi.LuaTable.size": 0x30,
  "Luau.Abi.Buffer.tag": 0x00,
  "Luau.Abi.Buffer.len": 0x04,
  "Luau.Abi.Buffer.data": 0x08,
};

const referenceSchema = JSON.parse(
  (await import("node:fs")).readFileSync(resolve(root, "data/offsets_pc_0.751.0.json"), "utf8"),
);
const knownKinds = new Map();
for (const [path, value] of Object.entries(referenceSchema.entries)) {
  if (typeof value === "number") knownKinds.set(path, "offset");
  else if (typeof value === "string") knownKinds.set(path, "string");
  else knownKinds.set(path, value.kind);
}

const entries = {};
for (const [path, value] of Object.entries(functions)) {
  const known = knownKinds.get(path);
  if (known === "rva" || known === "hyperion_rva") {
    entries[path] = { kind: known, value };
  } else {
    entries[path] = { kind: "rva", value };
  }
}
for (const [path, value] of Object.entries(abiFields)) {
  entries[path] = { kind: "offset", value };
}

const document = {
  schema: "unitedone.offsets/1",
  platform: "ios",
  module: "RobloxLib",
  hyperion_module: "RobloxLib",
  channel: "REPLACE_WITH_ROBLOX_CHANNEL",
  hash: "REPLACE_WITH_DUMP_HASH",
  reference_build: "Leeksov/roblox-ios-executor docs/ABI_SPEC.md (late-2026 RobloxLib build)",
  reference_source: "https://github.com/Leeksov/roblox-ios-executor (MIT)",
  note:
    "Luau-side reference only. RVAs/struct offsets are tied to the RobloxLib build Leeksov reversed; " +
    "Roblox reshuffles the Luau ABI every update. Re-verify on your build and add DataModel/Instance/" +
    "TaskScheduler offsets from a full iOS dump before attaching. On iOS the VM is in " +
    "RobloxLib.framework/RobloxLib, there is no Hyperion, and luau_load takes bytecode, not source.",
  entries,
};

mkdirSync(dirname(outPath), { recursive: true });
writeFileSync(outPath, JSON.stringify(document, null, 2) + "\n", "utf8");
console.log(`wrote ${outPath} (${Object.keys(entries).length} entries)`);
