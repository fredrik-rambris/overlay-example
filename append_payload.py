#!/usr/bin/env python3
"""Append arbitrary payload data to an Amiga hunk executable.

We write a minimal HUNK_OVERLAY table (a single-level, symbol-less
overlay tree - see dos.tex, table:hunk_overlay) followed by a
HUNK_DEBUG hunk carrying the payload. AmigaDOS' LoadSeg() unconditionally
stops scanning hunks the moment it sees HUNK_OVERLAY - exactly like
HUNK_BREAK - so it never even looks at the HUNK_DEBUG hunk or the
payload inside it.

Unlike a bare HUNK_BREAK, ending the root node in HUNK_OVERLAY makes
LoadSeg() treat the executable as (the root of) a genuine overlaid
binary: it fills in the OverlayHeader structure - see
tools/overlay_stub.s - at the very start of the first HUNK_CODE,
including oh_FileHandle, the BPTR to the file handle it used to load us.
main.c reads that back out and Close()s it itself right away, so nothing
is left open, unlike the HUNK_BREAK-only approach.

Our own program mimics the loader's hunk walk to find the payload, but
unlike LoadSeg() it treats HUNK_OVERLAY as a hunk to skip over (per its
documented (l+1)-long-word payload) rather than a stop condition, and
continues on to parse the HUNK_DEBUG hunk that follows it.

Structure written:
  HUNK_OVERLAY, length l=0, od=1 (one word: single-level tree, no
    overlay nodes, no symbol table entries)
  HUNK_DEBUG marker, a 4-byte big-endian length in long words, then the
    (zero-padded) payload.
"""
import sys
import struct

HUNK_OVERLAY = 0x3f5
HUNK_DEBUG = 0x3f1


def main():
    if len(sys.argv) != 4:
        print(f"usage: {sys.argv[0]} <exe-in> <payload> <exe-out>", file=sys.stderr)
        sys.exit(1)

    exe_in, payload_path, exe_out = sys.argv[1:4]

    with open(exe_in, "rb") as f:
        exe = f.read()
    with open(payload_path, "rb") as f:
        payload = f.read()

    pad = (-len(payload)) % 4
    padded_payload = payload + b"\x00" * pad
    length_longwords = len(padded_payload) // 4

    # Minimal HUNK_OVERLAY: l=0 means a single-long-word payload (just
    # od=1: one tree level, i.e. only the root node, no overlay nodes,
    # no symbol table entries).
    overlay_marker = struct.pack(">I", HUNK_OVERLAY)
    overlay_length = struct.pack(">I", 0)
    overlay_tree_depth = struct.pack(">I", 1)

    debug_marker = struct.pack(">I", HUNK_DEBUG)
    length = struct.pack(">I", length_longwords)

    prefix = (
        overlay_marker
        + overlay_length
        + overlay_tree_depth
        + debug_marker
        + length
    )

    with open(exe_out, "wb") as f:
        f.write(exe)
        f.write(prefix)
        f.write(padded_payload)

    print(f"payload offset in file: {len(exe) + len(prefix)}")
    print(f"payload size (padded):  {len(padded_payload)}")
    print(f"wrote {exe_out} ({len(exe) + len(prefix) + len(padded_payload)} bytes)")


if __name__ == "__main__":
    main()
