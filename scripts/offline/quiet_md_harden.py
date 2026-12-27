#!/usr/bin/env python3
"""Offline hardening patch for quiet-md v0.2.17 (MIT).

Applied at build time to an independent checkout of s1dashu/quiet-md.
Goal: zero outbound network capability in the compiled binary, without
touching Tools3000's Cargo workspace or GPUI dependency graph.

All network calls in quiet-md funnel through src/curl.rs::curl_via
(updates, telemetry, crash reports, font downloads, active ping). We
replace that choke point with a nonexistent executable, disable proxy
discovery, short-circuit periodic background initializers, and rewrite
every quiet.md HTTPS URL constant to a dead loopback address.
"""

import os
import re
import sys


MARKER = "TOOLS3000_OFFLINE_BUILD"


def patch(path, old, new, required=True):
    # Universal newlines: GitHub Actions checks out CRLF on windows-latest.
    with open(path, "r", encoding="utf-8") as f:
        s = f.read()
    if old not in s:
        if required:
            raise RuntimeError("missing anchor in %s: %r" % (path, old[:80]))
        return False
    s = s.replace(old, new, 1)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(s)
    return True


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: quiet_md_harden.py <quiet-md-src-dir>")
    root = os.path.abspath(sys.argv[1])
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")
    except Exception:
        pass
    curl = os.path.join(root, "src", "curl.rs")
    if not os.path.isfile(curl):
        raise RuntimeError("not a quiet-md source tree: " + root)

    # 1. Single choke point: every curl invocation resolves to a nonexistent program.
    patch(
        curl,
        "pub(crate) fn curl_via(testing: bool, proxy: Option<&CurlProxy>) -> Command {",
        """pub(crate) fn curl_via(_testing: bool, _proxy: Option<&CurlProxy>) -> Command {
    // %s: all outbound downloads, telemetry, crash reports and font fetches are disabled.
    let mut c = command("__tools3000_offline_network_disabled__");
    c.args(["-fsSL", "--proto", "=https", "--connect-timeout", "1"]);
    c
}

#[cfg(any())]
fn _offline_disabled_curl_via_original(testing: bool, proxy: Option<&CurlProxy>) -> Command {""" % MARKER,
    )

    # 2. No proxy discovery / environment network configuration.
    patch(
        curl,
        "pub(crate) fn curl_proxy() -> Option<CurlProxy> {",
        """pub(crate) fn curl_proxy() -> Option<CurlProxy> {
    // %s: never read system/environment proxy settings.
    #[cfg(not(any(target_family = "wasm", target_os = "ios")))]
    let _ = curl_proxy_of;
    None
}

#[cfg(any())]
fn _offline_disabled_curl_proxy_original() -> Option<CurlProxy> {""" % MARKER,
        required=False,
    )

    # 3. Disable the unit test that asserts proxy arguments are passed to curl.
    patch(
        curl,
        "#[cfg(test)]\nmod tests {",
        "#[cfg(any())]\nmod tests {",
    )

    # 4. Short-circuit periodic background initializers (update / telemetry / crash / font fetch).
    inits = [
        ("src/update.rs", "pub fn init(cx: &mut App) {"),
        ("src/usage.rs", "pub fn init(cx: &mut App) {"),
        ("src/crash.rs", "pub fn init(cx: &mut gpui::App) {"),
        ("src/font_downloads.rs", "pub fn init(cx: &gpui::App) {"),
    ]
    for rel, sig in inits:
        p = os.path.join(root, *rel.split("/"))
        patch(
            p,
            sig,
            sig + "\n    // %s: offline build disables background network tasks.\n    let _ = cx;\n    return;\n" % MARKER,
        )

    # 5. Even if any non-curl HTTP client or embedded asset keeps a link, quiet.md
    #    endpoints point to a dead loopback. Scan the whole tree (release notes and
    #    bundled docs are embedded into the binary by build.rs), skipping vendor/tests.
    url_re = re.compile(r"https://([A-Za-z0-9.-]*quiet\.md)")
    skip_dirs = {".git", "target", "vendor", "node_modules"}
    # Any UTF-8 text file is eligible: embedded templates (.excalidraw, .jsonl,
    # extensionless docs, etc.) are compiled into the binary by include_str!/build.rs.
    rewritten = 0
    changed_files = 0
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in skip_dirs]
        for fn in filenames:
            fp = os.path.join(dirpath, fn)
            try:
                if os.path.getsize(fp) > 5 * 1024 * 1024:
                    continue
                with open(fp, "r", encoding="utf-8") as f:
                    s = f.read()
            except (UnicodeDecodeError, OSError):
                continue
            ns, n = url_re.subn(r"http://127.0.0.1:0/_offline/\1", s)
            if n:
                with open(fp, "w", encoding="utf-8", newline="\n") as f:
                    f.write(ns)
                rewritten += n
                changed_files += 1
                print("  rewrote %d URL(s) in %s" % (n, os.path.relpath(fp, root)))

    with open(os.path.join(root, "OFFLINE_BUILD.txt"), "w", encoding="utf-8") as f:
        f.write(
            "quiet-md v0.2.17 offline hardening by Tools3000 offline build\n"
            "Marker: %s\n"
            "Choke point disabled: src/curl.rs::curl_via\n"
            "Proxy discovery disabled: src/curl.rs::curl_proxy\n"
            "Background network initializers disabled: update, usage, crash, font_downloads\n"
            "quiet.md HTTPS constants rewritten: %d\n"
            "License: MIT (s1dashu/quiet-md)\n" % (MARKER, rewritten)
        )
    print("quiet-md offline hardening done; rewritten URLs:", rewritten)


if __name__ == "__main__":
    main()
