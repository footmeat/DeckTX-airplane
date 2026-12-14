#!/usr/bin/env python3
"""Prepares the contents of the `updates` branch that DeckTX checks for new versions.

    tools/make_update_manifest.py --version 10 --repo footmeat/DeckTX-airplane \
        --windows build-win/DeckTX.exe --linux build/DeckTX --notes notes.txt --out updates-branch/

Writes DeckTX-v<N>-<checksum>.exe, DeckTX-v<N>-<checksum>, README.md and update.txt (version, download links, sizes, SHA-256, notes) into --out.
Commit that folder as the only contents of the `updates` branch and push it. Every copy of DeckTX older than
<N> then offers the update. Version numbers must go up; DeckTX ignores a manifest that isn't newer than itself.
"""
import argparse, hashlib, os, sys

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--version", type=int, required=True)
parser.add_argument("--repo", required=True, help="GitHub owner/repository")
parser.add_argument("--windows", required=True, help="Stripped DeckTX.exe")
parser.add_argument("--linux", required=True, help="Stripped Linux DeckTX")
parser.add_argument("--notes", help="Text file with what's new, shown in the app")
parser.add_argument("--out", required=True)
args = parser.parse_args()

def check_program(path, magic, kind):
    with open(path, "rb") as f:
        if not f.read(len(magic)) == magic:
            sys.exit(f"{path} isn't a {kind} program")

check_program(args.windows, b"MZ", "Windows")
check_program(args.linux, b"\x7fELF", "Linux")
os.makedirs(args.out, exist_ok=True)
base = f"https://raw.githubusercontent.com/{args.repo}/updates"
lines = ["DeckTX-airplane update", f"version {args.version}"]
names = {}
for platform, source, suffix in [("windows", args.windows, ".exe"), ("linux", args.linux, "")]:
    data = open(source, "rb").read()
    digest = hashlib.sha256(data).hexdigest()
    # The file name carries part of the checksum: GitHub caches downloads for a few minutes, so a rebuilt program
    # published under an old name could be served stale and fail the checksum.
    name = names[platform] = f"DeckTX-v{args.version}-{digest[:8]}{suffix}"
    with open(os.path.join(args.out, name), "wb") as f:
        f.write(data)
    lines.append(f"{platform} {base}/{name} {len(data)} {digest}")
lines.append("notes")
if args.notes:
    lines.extend(open(args.notes).read().rstrip().splitlines())
with open(os.path.join(args.out, "update.txt"), "w", newline="\n") as f:
    f.write("\n".join(lines) + "\n")
with open(os.path.join(args.out, "README.md"), "w", newline="\n") as f:
    f.write(f"""# DeckTX airplane build: latest version ({args.version})

DeckTX reads `update.txt` here to find new versions, then downloads and checks the program it lists.

Manual downloads: [Windows]({names["windows"]}) (save as `DeckTX.exe`), [Steam Deck / Linux]({names["linux"]}) (save as `DeckTX`).
Source code: the [`main` branch](https://github.com/{args.repo}).
""")
print("\n".join(lines))
