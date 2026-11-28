#!/usr/bin/env python3
"""Fail-closed remote JitPack publication oracle; pass a published commit SHA.

Usage: python3 scripts/check-android-publication.py <40-character-git-sha>
The SHA must exist on GitHub already. This never tests an unpushed worktree.
"""
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
import io
import re
import sys
import subprocess
import xml.etree.ElementTree as ET
import zipfile

BASE = "https://jitpack.io/com/github/marcelocantos/pigeon"
MAX_AAR = 100 * 1024 * 1024

# The protocol v2 Kotlin surface (🎯T73.8): sessions, the reconnect and
# pairing entry points, identities, records and the JNI binding.
REQUIRED_CLASSES = (
    "com/marcelocantos/pigeon/peer/Session.class",
    "com/marcelocantos/pigeon/peer/RelayClientKt.class",        # connectPaired
    "com/marcelocantos/pigeon/peer/PairingInitiatorKt.class",   # pair
    "com/marcelocantos/pigeon/crypto/Identity.class",
    "com/marcelocantos/pigeon/crypto/PairingRecord.class",
    "com/marcelocantos/pigeon/jni/PigeonNative.class",
)
# v1 classes that must never ship again (the Kotlin AES-GCM channel).
FORBIDDEN_CLASSES = (
    "com/marcelocantos/pigeon/crypto/E2EChannel.class",
    "com/marcelocantos/pigeon/crypto/E2EKeyPair.class",
)


def fetch(url, limit):
    # curl uses the host OS trust store on macOS, where a framework Python
    # installation may have no CA bundle configured. Never disable TLS checks.
    result = subprocess.run(
        ["curl", "--fail", "--location", "--silent", "--show-error",
         "--proto", "=https", "--max-time", "120", "--max-filesize", str(limit), url],
        capture_output=True,
    )
    if result.returncode or not result.stdout or len(result.stdout) > limit:
        raise RuntimeError(f"remote artifact unavailable/oversized: {url}: "
                           f"curl exit={result.returncode} {result.stderr.decode(errors='replace').strip()}")
    return result.stdout


def check(version):
    if not re.fullmatch(r"[a-fA-F0-9]{40}", version):
        raise ValueError("expected a published full 40-character commit SHA (not a mutable branch or old tag)")
    url = f"{BASE}/{version}/pigeon-{version}"
    pom = ET.fromstring(fetch(url + ".pom", 2 * 1024 * 1024))
    def field(name):
        for child in pom:
            if child.tag.rsplit('}', 1)[-1] == name:
                return child.text
        return None
    for key, expected in (
        ("groupId", "com.github.marcelocantos"),
        ("artifactId", "pigeon"),
        ("version", version),
        ("packaging", "aar"),
    ):
        actual = field(key)
        # Gradle POMs may omit packaging for AAR; the extension and ZIP below
        # prove the actual type, but require the rest of the coordinates.
        if key == "packaging" and actual is None:
            continue
        if actual != expected:
            raise RuntimeError(f"POM {key}: expected {expected}, got {actual!r}")
    with zipfile.ZipFile(io.BytesIO(fetch(url + ".aar", MAX_AAR))) as aar:
        names = set(aar.namelist())
        native = "jni/arm64-v8a/libpigeon-jni.so"
        if native not in names or aar.getinfo(native).file_size < 100000:
            raise RuntimeError(f"missing/empty {native}")
        if "classes.jar" not in names:
            raise RuntimeError("missing Kotlin classes.jar")
        with zipfile.ZipFile(io.BytesIO(aar.read("classes.jar"))) as classes:
            present = set(classes.namelist())
            for cls in REQUIRED_CLASSES:
                if cls not in present:
                    raise RuntimeError(f"missing v2 Kotlin class {cls}")
            for cls in FORBIDDEN_CLASSES:
                if cls in present:
                    raise RuntimeError(f"v1 Kotlin class still published: {cls}")
    print(f"GREEN remote POM + arm64-v8a JNI AAR + Kotlin classes: {url}")


if __name__ == "__main__":
    try:
        if len(sys.argv) != 2:
            raise ValueError("usage: check-android-publication.py <published-40-char-sha>")
        check(sys.argv[1])
    except (ValueError, RuntimeError, ET.ParseError, zipfile.BadZipFile) as exc:
        print(f"RED Android publication: {exc}", file=sys.stderr)
        sys.exit(1)
