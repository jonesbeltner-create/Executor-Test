#!/usr/bin/env node
// Validates an offset set JSON before it is handed to testers.
//
// Usage: node tools/check_offsets.mjs <offsets.json> [--allow-incomplete]
//
// Exit code 0 = ready for iOS testers, 1 = problems found.

import { readFileSync, existsSync } from "node:fs";
import { dirname, resolve } from "node:path";

const root = resolve(dirname(new URL(import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, "$1")), "..");
const args = process.argv.slice(2);
const allowIncomplete = args.includes("--allow-incomplete");
const targetArg = args.find((a) => !a.startsWith("--"));

if (!targetArg) {
  console.error("usage: node tools/check_offsets.mjs <offsets.json> [--allow-incomplete]");
  process.exit(1);
}

const referencePath = resolve(root, "data/offsets_pc_0.751.0.json");
const reference = JSON.parse(readFileSync(referencePath, "utf8"));
const referenceKinds = new Map();
const referenceNonZero = new Set();
for (const [path, value] of Object.entries(reference.entries)) {
  if (typeof value === "number") {
    referenceKinds.set(path, "offset");
    if (value !== 0) referenceNonZero.add(path);
  } else if (typeof value === "string") {
    referenceKinds.set(path, "string");
  } else if (value && typeof value === "object") {
    referenceKinds.set(path, value.kind);
    if (value.value !== 0) referenceNonZero.add(path);
  }
}

const attachRequired = [
  "FakeDataModel.Pointer",
  "FakeDataModel.RealDataModel",
  "DataModel.Children",
  "DataModel.PlaceId",
  "DataModel.GameLoaded",
  "DataModel.ScriptContext",
  "Instance.Name",
  "Instance.NameString",
  "Instance.Parent",
  "TaskScheduler.Pointer",
  "TaskScheduler.JobStart",
  "TaskScheduler.JobEnd",
  "TaskScheduler.JobName",
];
const executeRequired = [
  ...attachRequired,
  "Luau.luau_load",
  "Luau.luaL_tolstring",
  "Luau.lua_newthread",
];
const callEntryKeys = ["Luau.lua_pcall", "Luau.lua_resume"];
const globalStateKeys = [
  "ScriptContext.GlobalState",
  "DataModel.GlobalState",
  "ScriptContext.GlobalStateXor",
];
const validKinds = new Set(["offset", "rva", "object_rva", "hyperion_rva", "string"]);
const requiredPaths = new Set([...attachRequired, ...executeRequired]);

function isPlaceholder(path, kind, value) {
  if (value !== 0) return false;
  // 0 is a real value here: the FakeDataModel.Pointer slot holds the DataModel
  // directly (iOS DataModelServices::currentDataModel), no second hop.
  if (path === "FakeDataModel.RealDataModel") return false;
  // 0 means the build has no direct DataModel field for the service; the
  // backend locates the ScriptContext child by its instance name instead.
  if (path === "DataModel.ScriptContext") return false;
  // 0 is valid for the libc++ alternate string layout where the long-string
  // data pointer sits at +0 (short strings keep their chars inline at +0).
  if (path === "Instance.NameString") return false;
  if (kind === "rva" || kind === "object_rva" || kind === "hyperion_rva") return true;
  if (requiredPaths.has(path)) return true;
  return referenceNonZero.has(path);
}

const errors = [];
const warnings = [];
const placeholders = [];
let entryCount = 0;
const entries = new Map();

const targetPath = resolve(process.cwd(), targetArg);
if (!existsSync(targetPath)) {
  console.error(`file not found: ${targetPath}`);
  process.exit(1);
}

let document;
try {
  document = JSON.parse(readFileSync(targetPath, "utf8"));
} catch (error) {
  console.error(`invalid JSON: ${error.message}`);
  process.exit(1);
}

if (!document || typeof document !== "object" || Array.isArray(document)) {
  errors.push("top-level value must be a JSON object");
} else {
  if (document.schema !== "unitedone.offsets/1") {
    errors.push(`schema must be "unitedone.offsets/1" (found ${JSON.stringify(document.schema)})`);
  }
  if (document.platform !== "ios" && document.platform !== "android") {
    errors.push(`platform must be "ios" or "android" (found ${JSON.stringify(document.platform)})`);
  }
  const expectedModule = document.platform === "android" ? "libroblox.so" : "RobloxLib";
  if (typeof document.module !== "string" || document.module.length === 0) {
    errors.push(`module must be a non-empty string (expected "${expectedModule}")`);
  } else if (document.module !== expectedModule) {
    warnings.push(`module is "${document.module}" (expected "${expectedModule}" for ${document.platform})`);
  }
  if (typeof document.channel !== "string" || document.channel.length === 0 || document.channel.startsWith("REPLACE")) {
    errors.push("channel is missing or still a placeholder");
  }
  if (typeof document.hash !== "string" || document.hash.length === 0 || document.hash.startsWith("REPLACE")) {
    errors.push("hash is missing or still a placeholder");
  }
  if (!document.entries || typeof document.entries !== "object" || Array.isArray(document.entries)) {
    errors.push("entries must be an object");
  } else {
    for (const [path, raw] of Object.entries(document.entries)) {
      entryCount += 1;
      if (typeof raw === "number") {
        if (!Number.isInteger(raw) || raw < 0) {
          errors.push(`${path}: numeric entry must be a non-negative integer`);
          continue;
        }
        if (!referenceKinds.has(path)) {
          errors.push(`${path}: unknown path for a bare number (use { "kind": "...", "value": ... })`);
          continue;
        }
        entries.set(path, { kind: referenceKinds.get(path), value: raw });
        if (isPlaceholder(path, referenceKinds.get(path), raw)) placeholders.push(path);
      } else if (typeof raw === "string") {
        entries.set(path, { kind: "string", value: raw });
      } else if (raw && typeof raw === "object") {
        if (!validKinds.has(raw.kind)) {
          errors.push(`${path}: invalid kind ${JSON.stringify(raw.kind)}`);
          continue;
        }
        if (raw.kind === "string") {
          if (typeof raw.value !== "string") errors.push(`${path}: string kind needs a string value`);
          else entries.set(path, { kind: "string", value: raw.value });
          continue;
        }
        if (typeof raw.value !== "number" || !Number.isInteger(raw.value) || raw.value < 0) {
          errors.push(`${path}: value must be a non-negative integer`);
          continue;
        }
        entries.set(path, { kind: raw.kind, value: raw.value });
        if (isPlaceholder(path, raw.kind, raw.value)) placeholders.push(path);
        if ((raw.kind === "rva" || raw.kind === "object_rva" || raw.kind === "hyperion_rva") && raw.value > 0x40000000) {
          warnings.push(`${path}: RVA ${raw.value} (0x${raw.value.toString(16)}) looks unusually large for an iOS binary`);
        }
      } else {
        errors.push(`${path}: unsupported JSON value`);
      }
    }
  }
}

const missingAttach = attachRequired.filter((path) => !entries.has(path));
const missingExecute = executeRequired.filter((path) => !entries.has(path));
const hasCallEntry = callEntryKeys.some((key) => entries.has(key));
const hasGlobalState = globalStateKeys.some((key) => entries.has(key));

const lines = [];
lines.push(`Offset set: ${targetPath}`);
lines.push(`Platform: ${document?.platform ?? "?"}  Module: ${document?.module ?? "?"}  Channel: ${document?.channel ?? "?"}  Hash: ${document?.hash ?? "?"}`);
lines.push(`Entries: ${entryCount} (schema has ${referenceKinds.size} known paths)`);
if (missingAttach.length > 0) lines.push(`Missing for Attach (${missingAttach.length}): ${missingAttach.join(", ")}`);
if (missingExecute.length > 0) lines.push(`Missing for Execute (${missingExecute.length}): ${missingExecute.join(", ")}`);
if (!hasCallEntry) lines.push(`Missing call entry point: add "Luau.lua_pcall" (preferred) or "Luau.lua_resume"`);
if (!hasGlobalState) lines.push(`Missing global state field: add "ScriptContext.GlobalState" (or "ScriptContext.GlobalStateXor" / "DataModel.GlobalState")`);
if (placeholders.length > 0) lines.push(`Placeholder zeros (${placeholders.length}): ${placeholders.slice(0, 12).join(", ")}${placeholders.length > 12 ? ", ..." : ""}`);
for (const warning of warnings) lines.push(`WARNING: ${warning}`);
for (const error of errors) lines.push(`ERROR: ${error}`);

const ready =
  errors.length === 0 &&
  missingAttach.length === 0 &&
  missingExecute.length === 0 &&
  hasCallEntry &&
  hasGlobalState &&
  placeholders.length === 0;

lines.push(ready ? `RESULT: READY for ${document?.platform === "android" ? "Android testers" : "iOS testers"}` : "RESULT: NOT READY");
console.log(lines.join("\n"));

if (ready) process.exit(0);
if (allowIncomplete && errors.length === 0) process.exit(0);
process.exit(1);
