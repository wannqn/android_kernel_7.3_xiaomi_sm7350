#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Emit the local (no CI build number) Android-release/KMI/SCM stamp used by
ACK Kleaf for the Renoir port's direct Kbuild entry. Never edit .ko or .config.
Refs: AOSP kernel/build 35e2e94cfc22e86bf4a1ba55e56be87cdb634e6f:
kleaf/impl/stamp.bzl:_write_localversion, kleaf/workspace_status_stamp.py.
"""
import argparse
import os
import pathlib
import re
import subprocess
import sys
import tempfile

p = argparse.ArgumentParser()
p.add_argument("source", type=pathlib.Path)
p.add_argument("out", type=pathlib.Path)
p.add_argument("--require-clean", action="store_true", help="for a release, also reject untracked files")
p.add_argument("--print-only", action="store_true", help="report stamp without writing")
args = p.parse_args()
src, out = args.source.resolve(strict=True), args.out.resolve(strict=True)
def die(msg):
    sys.exit("version stamp: "+msg)
def git(*args):
    return subprocess.check_output(["git", "--no-optional-locks", "-C", str(src), *args], text=True).strip()
if pathlib.Path(git("rev-parse", "--show-toplevel")).resolve()!=src:
    die("source is not the root of its own Git checkout")
if out == src or out.is_relative_to(src) or not out.is_dir():
    die("use an existing separate Kbuild O= directory outside source")
constants=(src/"bazel/constants.scl").read_text()
def field(pattern):
    result = re.findall(pattern, constants, re.M)
    if len(result)!=1:
        die("missing or ambiguous branch/KMI metadata")
    return result[0]
android, major, minor = field(r'^BRANCH="(android[0-9]{2,})-([0-9]+)\.([0-9]+)"$')
gen = field(r"^KMI_GENERATION=([0-9]+)$")
make = (src/"Makefile").read_text()
if (int(major),int(minor)) != tuple(int(re.search(r"^"+k+r"\s*=\s*(\d+)\s*$",make,re.M).group(1)) for k in ("VERSION","PATCHLEVEL")):
    die("ACK BRANCH does not match kernel major.minor")
head = git("rev-parse","--verify","--short=12","HEAD")
if not re.fullmatch(r"[0-9a-f]{12,40}",head):
    die("invalid Git object name")
dirty = bool(git("status", "-uno", "--porcelain"))
if args.require_clean and (dirty or git("ls-files","--others","--exclude-standard")):
    die("tracked changes or untracked non-ignored files; do not stamp this as a clean release")
stamp=f"-{android}-{gen}-g{head}" + ("-dirty" if dirty else "")
if not args.print_only:
    # Unlike Kleaf this is a reused host O=, not a fresh artifact directory.
    # Do not clobber unexpected user-created localversion files or follow links.
    if list(src.glob("localversion*")) or any(p.name!="localversion" for p in out.glob("localversion*")):
        die("unexpected additional localversion* in source or output")
    dest = out/"localversion"
    if dest.is_symlink() or (dest.exists() and (not dest.is_file() or not re.fullmatch(r"-android\d+-\d+-g[0-9a-f]{12,40}(-dirty)?\n?", dest.read_text()))):
        die("refusing to replace non-ACK localversion file")
    # A release configure must never replace another build's persisted stamp.
    if args.require_clean and dest.exists() and dest.read_text().strip()!=stamp:
        die("output belongs to a different source commit; select a fresh OUT")
    if args.require_clean and not dest.exists() and any(
        (out/name).exists() for name in (".config", "vmlinux", "Module.symvers",
                                       "arch/arm64/boot/Image", "include/config/kernel.release")
    ):
        die("output has unstamped configuration or artifacts; select a fresh OUT")
    if not dest.exists() or dest.read_text()!=stamp+"\n":
        with tempfile.NamedTemporaryFile(mode="w", dir=out, prefix=".ack-stamp-",delete=False) as f:
            f.write(stamp+"\n")
        os.replace(f.name,dest)
print(stamp)
