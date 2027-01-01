#!/usr/bin/env python3
"""Verify the most recently read RomFS files from a DM_FSLOG trace against one NUP package."""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "dm/tools"))
import nup


def recent(lines, limit, mount="rom", others=None):
    """Keep distinct successful read paths of a mount in completion order with bounded memory. others: a set that gets the other mounts read from."""
    paths = {}
    for number, line in enumerate(lines, 1):
        fields = line.rstrip("\r\n").split("\t")
        try:
            if len(fields) not in (5, 6):
                raise ValueError
            length = int(fields[3])
        except ValueError:
            raise ValueError(f"invalid DM_FSLOG row {number}") from None
        head, colon, name = fields[1].replace("\\", "/").partition(":/")
        if not colon or length <= 0:
            continue
        if head != mount:
            if others is not None:
                others.add(head)
            continue
        paths.pop(name, None)
        paths[name] = None
        if len(paths) > limit:
            del paths[next(iter(paths))]
    return reversed(paths)


def check(image, selector, names, budget):
    root = image.node(selector + "/romfs")
    for name in names:
        try:
            node = image.find(name, root)
            if image.is_dir(node):
                yield name, "directory"
                continue
            size = image.file_size(node)
            if size > budget:
                yield name, "over budget"
                continue
            budget -= size
            yield name, "ok" if image.verify(node) else "hash mismatch"
        except FileNotFoundError:
            yield name, "missing"
        except (OSError, nup.Error) as exc:
            yield name, f"unreadable ({exc})"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("trace", type=Path)
    parser.add_argument("selector", help="base or update/<version> used for this run")
    parser.add_argument("--mount", default="rom", help="the name the game mounts its RomFS under (default: rom)")
    parser.add_argument("--files", type=int, default=32)
    parser.add_argument("--mib", type=int, default=256, help="maximum uncompressed MiB to verify")
    args = parser.parse_args()
    if args.files < 1 or args.mib < 1:
        parser.error("limits must be positive")
    try:
        with args.archive.open("rb") as stream:
            if stream.read(4) != nup.MAGIC:
                parser.error("expected a NUP archive with per-file hashes")
        image = nup.Nup(str(args.archive))
        with args.trace.open(encoding="utf-8", errors="surrogateescape") as stream:
            others = set()
            paths = list(recent(stream, args.files, args.mount, others))
        if not paths:
            seen = f"; it reads from {', '.join(sorted(others))} (--mount)" if others else ""
            parser.error(f"no {args.mount}:/ reads in the trace{seen}")
        failed = False
        for name, result in check(image, args.selector, paths, args.mib << 20):
            failed |= result != "ok"
            print(f"{result}\t{name}")
        return int(failed)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    sys.exit(main())
