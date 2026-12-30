#!/usr/bin/env node
// Generates include/unitedone/offsets_pc_0_751_0.hpp and data/offsets_pc_0.751.0.json
// from the reference dump in data/reference/offsets_pc_0.751.0.txt.
//
// Usage: node tools/gen_offsets.mjs [input] [outHeader] [outJson] [platform] [module] [hyperionModule] [namespace]
// Defaults target the PC reference dump (windows / RobloxPlayerBeta.dll / pc_0_751_0).
// For a mobile dump in the same format, pass e.g.:
//   node tools/gen_offsets.mjs ios_dump.txt include/unitedone/offsets_ios.hpp data/offsets_ios.json ios RobloxPlayer RobloxPlayer ios_current

import { readFileSync, writeFileSync, mkdirSync } from "node:fs";
import { dirname, resolve } from "node:path";

const root = resolve(dirname(new URL(import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, "$1")), "..");
const inputPath = resolve(process.argv[2] ?? resolve(root, "data/reference/offsets_pc_0.751.0.txt"));
const headerPath = resolve(process.argv[3] ?? resolve(root, "include/unitedone/offsets_pc_0_751_0.hpp"));
const jsonPath = resolve(process.argv[4] ?? resolve(root, "data/offsets_pc_0.751.0.json"));
const platformArg = process.argv[5] ?? "windows";
const moduleArg = process.argv[6] ?? "RobloxPlayerBeta.dll";
const hyperionArg = process.argv[7] ?? moduleArg;
const namespaceArg = process.argv[8] ?? "pc_0_751_0";

const source = readFileSync(inputPath, "utf8").replace(/\r\n/g, "\n");
const lines = source.split("\n");

const meta = {
  author: "",
  version: "",
  date: "",
  successRate: "",
};

const entries = [];
const seen = new Set();
const scope = [];
let pendingBlock = null; // { kind: "namespace" | "struct" | "enum", name }
let active = false;

function stripComment(line) {
  let inString = false;
  for (let i = 0; i < line.length; i++) {
    const ch = line[i];
    if (ch === '"' && line[i - 1] !== "\\") inString = !inString;
    if (!inString && ch === "/" && line[i + 1] === "/") return line.slice(0, i);
  }
  return line;
}

function parseNumber(text) {
  const t = text.trim();
  if (/^0x[0-9a-fA-F]+$/.test(t)) return BigInt(t);
  if (/^\d+$/.test(t)) return BigInt(t);
  return null;
}

function record(path, kind, value, text = "") {
  if (seen.has(path)) throw new Error(`duplicate offset path: ${path}`);
  seen.add(path);
  entries.push({ path, kind, value: value.toString(), text });
}

function currentPrefix(extra = []) {
  const parts = [...scope, ...extra].filter((s) => s !== "Offsets");
  return parts.join(".");
}

for (let lineNo = 0; lineNo < lines.length; lineNo++) {
  const raw = lines[lineNo];
  const trimmed = raw.trim();

  if (lineNo < 8) {
    let m;
    if ((m = trimmed.match(/^\/\/\s*dumped by\s+(.+)$/i))) meta.author = m[1].trim();
    else if ((m = trimmed.match(/^\/\/\s*(version-[0-9a-f]+)$/i))) meta.version = m[1].trim();
    else if ((m = trimmed.match(/^\/\/\s*date:\s*(.+)$/i))) meta.date = m[1].trim();
    else if ((m = trimmed.match(/^\/\/\s*success rate:\s*(.+)$/i))) meta.successRate = m[1].trim();
  }

  const line = stripComment(raw).trim();
  if (!line) continue;

  if (/^#include\b/.test(line) || /^#define\b/.test(line)) continue;

  if (pendingBlock?.kind === "enum-body") {
    if (line === "{") continue;
    if (line.startsWith("}")) {
      scope.pop();
      pendingBlock = null;
      continue;
    }
    const em = line.match(/^(\w+)\s*=\s*([^,]+),?$/);
    if (!em) throw new Error(`line ${lineNo + 1}: bad enumerator: ${line}`);
    const value = parseNumber(em[2]);
    if (value === null) throw new Error(`line ${lineNo + 1}: bad enum value: ${em[2]}`);
    if (active || scope.includes("Offsets") || scope[0] === "ReflectionType") {
      record(currentPrefix([em[1]]), "offset", value);
    }
    continue;
  }

  if (pendingBlock) {
    if (line === "{" || line.startsWith("{")) {
      scope.push(pendingBlock.name);
      if (pendingBlock.name === "Offsets" && scope.length === 1) active = true;
      if (pendingBlock.kind === "enum") pendingBlock = { kind: "enum-body", name: pendingBlock.name };
      else pendingBlock = null;
      continue;
    }
    if (/^enum\s+/.test(line)) {
      // fallthrough to enum header handling below
    } else {
      throw new Error(`line ${lineNo + 1}: expected '{' after ${pendingBlock.kind} ${pendingBlock.name}, got: ${line}`);
    }
  }

  let m;
  if ((m = line.match(/^namespace\s+(\w+)\s*\{?$/))) {
    if (line.endsWith("{")) {
      scope.push(m[1]);
      if (m[1] === "Offsets" && scope.length === 1) active = true;
    } else {
      pendingBlock = { kind: "namespace", name: m[1] };
    }
    continue;
  }

  if ((m = line.match(/^struct\s+(\w+)\s*\{?$/))) {
    if (line.endsWith("{")) scope.push(m[1]);
    else pendingBlock = { kind: "struct", name: m[1] };
    continue;
  }

  if ((m = line.match(/^enum\s+(\w+)(?:\s*:\s*[\w:]+)?\s*\{?$/))) {
    if (line.endsWith("{")) {
      scope.push(m[1]);
      pendingBlock = { kind: "enum-body", name: m[1] };
    } else {
      pendingBlock = { kind: "enum", name: m[1] };
    }
    continue;
  }

  if (line.startsWith("}")) {
    if (pendingBlock) throw new Error(`line ${lineNo + 1}: unexpected close while parsing ${pendingBlock.kind}`);
    const popped = scope.pop();
    if (popped === "Offsets" && scope.length === 0) active = false;
    continue;
  }

  // Declaration with initializer: "... Name = <expr>;"
  if ((m = line.match(/(\w+)\s*=\s*(.+?);$/))) {
    const name = m[1];
    const expr = m[2].trim();
    const inOffsets = active || scope.includes("Offsets");
    const isReflection = scope[0] === "ReflectionType";
    if (!inOffsets && !isReflection) continue;

    const path = currentPrefix([name]);
    if (/^".*"$/.test(expr)) {
      record(path, "string", 0n, expr.slice(1, -1));
      continue;
    }
    let rm;
    if ((rm = expr.match(/^REBASE\(\s*(0x[0-9a-fA-F]+|\d+)\s*\)$/))) {
      record(path, "rva", parseNumber(rm[1]));
      continue;
    }
    if ((rm = expr.match(/^HREBASE\(\s*(0x[0-9a-fA-F]+|\d+)\s*\)$/))) {
      record(path, "hyperion_rva", parseNumber(rm[1]));
      continue;
    }
    const value = parseNumber(expr);
    if (value !== null) {
      record(path, "offset", value);
      continue;
    }
    throw new Error(`line ${lineNo + 1}: unsupported initializer for ${name}: ${expr}`);
  }

  // Lines such as "} // namespace X" were already handled by startsWith("}").
  // Ignore anything else (e.g. stray "{" from enum bodies).
  if (line === "{" || line === "};") continue;

  throw new Error(`line ${lineNo + 1}: unparsed line: ${line}`);
}

if (scope.length !== 0) throw new Error(`unbalanced scopes at EOF: ${scope.join(".")}`);

const channel = entries.find((e) => e.path === "LiveChannel")?.text ?? "";
const hash = entries.find((e) => e.path === "LiveHash")?.text ?? "";
if (!channel || !hash) throw new Error("LiveChannel/LiveHash missing from dump");

function hex(value) {
  const n = BigInt(value);
  return n <= 0xffffffffn ? `0x${n.toString(16)}` : `${n}ULL`;
}

function escapeString(s) {
  return s.replace(/\\/g, "\\\\").replace(/"/g, '\\"');
}

const header = `// Generated by tools/gen_offsets.mjs from data/reference/offsets_pc_0.751.0.txt.
// Do not edit by hand; re-run \`node tools/gen_offsets.mjs\`.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "unitedone/offsets.hpp"

namespace unitedone::offsets::${namespaceArg} {

inline constexpr std::string_view kChannel = "${escapeString(channel)}";
inline constexpr std::string_view kHash = "${escapeString(hash)}";
inline constexpr std::string_view kPlatform = "${platformArg}";
inline constexpr std::string_view kModule = "${moduleArg}";
inline constexpr std::string_view kHyperionModule = "${hyperionArg}";
inline constexpr std::string_view kDumpAuthor = "${escapeString(meta.author)}";
inline constexpr std::string_view kDumpDate = "${escapeString(meta.date)}";
inline constexpr std::string_view kSuccessRate = "${escapeString(meta.successRate)}";

inline constexpr OffsetSeed kSeeds[] = {
${entries
  .map((e) => {
    const kind =
      e.kind === "offset"
        ? "OffsetKind::Offset"
        : e.kind === "rva"
          ? "OffsetKind::Rva"
          : e.kind === "hyperion_rva"
            ? "OffsetKind::HyperionRva"
            : "OffsetKind::String";
    const value = e.kind === "string" ? "0" : hex(e.value);
    const text = e.kind === "string" ? `"${escapeString(e.text)}"` : "{}";
    return `    {"${e.path}", ${kind}, ${value}, ${text}},`;
  })
  .join("\n")}
};
inline constexpr std::size_t kSeedCount = sizeof(kSeeds) / sizeof(kSeeds[0]);

} // namespace unitedone::offsets::${namespaceArg}
`;

const jsonEntries = {};
for (const e of entries) {
  if (e.kind === "offset") jsonEntries[e.path] = Number(BigInt(e.value));
  else if (e.kind === "string") jsonEntries[e.path] = e.text;
  else jsonEntries[e.path] = { kind: e.kind, value: Number(BigInt(e.value)) };
}

const json = {
  schema: "unitedone.offsets/1",
  platform: platformArg,
  module: moduleArg,
  hyperion_module: hyperionArg,
  channel,
  hash,
  dump_author: meta.author,
  dump_date: meta.date,
  success_rate: meta.successRate,
  entries: jsonEntries,
};

mkdirSync(dirname(headerPath), { recursive: true });
mkdirSync(dirname(jsonPath), { recursive: true });
writeFileSync(headerPath, header, "utf8");
writeFileSync(jsonPath, JSON.stringify(json, null, 2) + "\n", "utf8");

const counts = {};
for (const e of entries) counts[e.kind] = (counts[e.kind] ?? 0) + 1;
console.log(`parsed ${entries.length} entries`, counts);
console.log(`channel=${channel} hash=${hash}`);
console.log(`wrote ${headerPath}`);
console.log(`wrote ${jsonPath}`);
