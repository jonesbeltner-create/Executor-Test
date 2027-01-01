#!/usr/bin/env python3
"""Builds the Android overlay/bridge dex (host JDK required, runs on Windows or Linux):
  dist/unitedone-classes.dex  from android/UnitedOneBridge.java + android/UnitedOneOverlay.java
Inputs:
  .scratch/android/android.jar  platform android-35 android.jar
  .scratch/android/d8.jar       d8.jar from Android build-tools r35
Usage: python tools/android_cross/build_android_java.py
"""
import glob
import os
import shutil
import subprocess
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SCRATCH = os.path.join(REPO, ".scratch", "android")
ANDROID_JAR = os.path.join(SCRATCH, "android.jar")
D8_JAR = os.path.join(SCRATCH, "d8.jar")
CLASSES = os.path.join(SCRATCH, "classes")
DEX_OUT = os.path.join(SCRATCH, "dex")
DIST_DEX = os.path.join(REPO, "dist", "unitedone-classes.dex")
SOURCES = [
    os.path.join(REPO, "android", "UnitedOneBridge.java"),
    os.path.join(REPO, "android", "UnitedOneOverlay.java"),
]


def tool(name):
    path = shutil.which(name)
    if path:
        return path
    for base in (r"C:\Program Files\Java", r"C:\Program Files\Eclipse Adoptium",
                 r"C:\Program Files\Microsoft"):
        for hit in glob.glob(os.path.join(base, "*", "bin", name + ".exe")):
            return hit
    sys.exit(f"{name} not found on PATH")


def run(cmd):
    print("+", " ".join(cmd))
    r = subprocess.run(cmd)
    if r.returncode != 0:
        sys.exit(r.returncode)


def main():
    for p in (ANDROID_JAR, D8_JAR, *SOURCES):
        if not os.path.isfile(p):
            sys.exit(f"missing input: {p}")
    javac, java = tool("javac"), tool("java")
    shutil.rmtree(CLASSES, ignore_errors=True)
    shutil.rmtree(DEX_OUT, ignore_errors=True)
    os.makedirs(CLASSES)
    os.makedirs(DEX_OUT)
    os.makedirs(os.path.dirname(DIST_DEX), exist_ok=True)
    # --release 11 keeps the class file at version 55 so d8 accepts it.
    run([javac, "-nowarn", "-encoding", "UTF-8", "--release", "11",
         "-cp", ANDROID_JAR, "-d", CLASSES, *SOURCES])
    class_files = sorted(glob.glob(os.path.join(CLASSES, "**", "*.class"), recursive=True))
    if not class_files:
        sys.exit("javac produced no class files")
    run([java, "-cp", D8_JAR, "com.android.tools.r8.D8", "--release",
         "--lib", ANDROID_JAR, "--output", DEX_OUT, *class_files])
    produced = os.path.join(DEX_OUT, "classes.dex")
    if not os.path.isfile(produced):
        sys.exit("d8 produced no classes.dex")
    if os.path.exists(DIST_DEX):
        os.remove(DIST_DEX)
    shutil.move(produced, DIST_DEX)
    with open(DIST_DEX, "rb") as f:
        magic = f.read(4)
    if magic != b"dex\n":
        sys.exit(f"unexpected dex magic: {magic!r}")
    print(f"Built: {DIST_DEX} ({os.path.getsize(DIST_DEX)} bytes, {len(class_files)} classes)")


if __name__ == "__main__":
    main()
