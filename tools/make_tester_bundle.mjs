#!/usr/bin/env node
// Assembles the folder that gets uploaded for iOS testers:
//   IOS_TESTING.md
//   libUnitedOne.dylib
//   unitedone_offsets_ios.json
//   VERSION.txt
//
// Usage:
//   node tools/make_tester_bundle.mjs \
//     [--dylib build-ios/Release-iphoneos/libUnitedOne.dylib] \
//     [--offsets data/unitedone_offsets_ios.json] \
//     [--out dist/unitedone-ios-tester] \
//     [--allow-incomplete]

import { existsSync, mkdirSync, copyFileSync, readFileSync, writeFileSync, statSync } from "node:fs";
import { createHash } from "node:crypto";
import { dirname, resolve } from "node:path";

const root = resolve(dirname(new URL(import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, "$1")), "..");

function argValue(name, fallback) {
  const index = process.argv.indexOf(name);
  if (index === -1 || index + 1 >= process.argv.length) return fallback;
  return process.argv[index + 1];
}

const allowIncomplete = process.argv.includes("--allow-incomplete");
const dylibPath = resolve(
  process.cwd(),
  argValue("--dylib", resolve(root, "build-ios/Release-iphoneos/libUnitedOne.dylib")),
);
const offsetsPath = resolve(
  process.cwd(),
  argValue("--offsets", resolve(root, "data/unitedone_offsets_ios.json")),
);
const outDir = resolve(process.cwd(), argValue("--out", resolve(root, "dist/unitedone-ios-tester")));

let missing = false;

if (!existsSync(dylibPath)) {
  console.error(`Missing libUnitedOne.dylib: ${dylibPath}`);
  console.error("  Where to get it:");
  console.error("    - macOS with Xcode: build with the cmake commands in docs/IOS_TESTING.md Part 1.1");
  console.error("    - No Mac: push this repo to GitHub and run the 'build-ios-dylib' workflow");
  console.error("      (.github/workflows/build-ios-dylib.yml), then download the artifact and pass");
  console.error("      --dylib <path-to-libUnitedOne.dylib>");
  missing = true;
}

if (!existsSync(offsetsPath)) {
  console.error(`Missing iOS offset set: ${offsetsPath}`);
  console.error("  Where to get it:");
  console.error("    - From an iOS dump of the exact Roblox build (the PC dump in data/reference/");
  console.error("      is Windows-only and cannot be used on iOS).");
  console.error("    - Convert a same-format dump: node tools/gen_offsets.mjs <ios_dump.txt> \\");
  console.error("        include/unitedone/offsets_ios.hpp data/unitedone_offsets_ios.json \\");
  console.error("        ios RobloxLib RobloxLib ios_current");
  console.error("    - Or pass an existing file with --offsets <path>.");
  missing = true;
}

if (missing) process.exit(1);

// Validate the offset set first (unless explicitly skipped).
import { spawnSync } from "node:child_process";
const checkArgs = [resolve(root, "tools/check_offsets.mjs"), offsetsPath];
if (allowIncomplete) checkArgs.push("--allow-incomplete");
const check = spawnSync(process.execPath, checkArgs, { encoding: "utf8" });
process.stdout.write(check.stdout || "");
process.stderr.write(check.stderr || "");
if (check.status !== 0) {
  console.error("Offset set check failed; fix the issues above (or pass --allow-incomplete for a test bundle).");
  process.exit(1);
}

mkdirSync(outDir, { recursive: true });
const bundleDylib = resolve(outDir, "libUnitedOne.dylib");
const bundleOffsets = resolve(outDir, "unitedone_offsets_ios.json");
const bundleGuide = resolve(outDir, "IOS_TESTING.md");
copyFileSync(dylibPath, bundleDylib);
copyFileSync(offsetsPath, bundleOffsets);
copyFileSync(resolve(root, "docs/IOS_TESTING.md"), bundleGuide);

const offsets = JSON.parse(readFileSync(offsetsPath, "utf8"));
const dylibBytes = readFileSync(bundleDylib);
const sha256 = createHash("sha256").update(dylibBytes).digest("hex");
const versionText = [
  "UnitedOne iOS tester bundle",
  `Built: ${new Date().toISOString()}`,
  `Dylib: libUnitedOne.dylib (${statSync(bundleDylib).size} bytes, sha256 ${sha256})`,
  `Offset set: unitedone_offsets_ios.json`,
  `Offset platform: ${offsets.platform}`,
  `Offset module: ${offsets.module}`,
  `Roblox channel: ${offsets.channel}`,
  `Roblox hash: ${offsets.hash}`,
  "",
  "Read IOS_TESTING.md first. Upload all files in this folder to your server / share them with testers.",
  "",
].join("\n");
writeFileSync(resolve(outDir, "VERSION.txt"), versionText, "utf8");

console.log(`Bundle ready: ${outDir}`);
console.log("  IOS_TESTING.md");
console.log("  libUnitedOne.dylib");
console.log("  unitedone_offsets_ios.json");
console.log("  VERSION.txt");
console.log("Upload/zip this folder and share it with your testers.");
