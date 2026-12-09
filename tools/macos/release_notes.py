#!/usr/bin/env python3
"""Print the notes for a release: how to install the app, then the version's
entry in CHANGES.md.

    tools/macos/release_notes.py VERSION [MIN_MACOS]

VERSION is 0.1.2 or v0.1.2; MIN_MACOS is the app's LSMinimumSystemVersion
(default 15.0). The GitHub workflow (.github/workflows/macos.yml) runs this for
each release.
"""

import os
import sys

NOTES = """\
**HDRx-{version}-macos-arm64.zip** is the app for Macs with Apple silicon and \
macOS {macos} or later. Unzip it and move HDRx.app to Applications.

The app is signed ad hoc, not with an Apple Developer ID, so macOS blocks it the \
first time you open it. Click **Open Anyway** in System Settings > Privacy & \
Security, or, if macOS says the app is damaged, clear the quarantine flag in \
Terminal:

```sh
xattr -dr com.apple.quarantine /Applications/HDRx.app
```

The command line receiver is inside the app, `HDRx.app/Contents/MacOS/hdrx-cli` \
(the README shows how to call it as `hdrx`). For an Intel Mac, build HDRx from \
the source with `tools/macos/build_app.sh`.

## Changes in {version}

{changes}
"""


def changes_for(version, path):
    lines, found = [], False
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.startswith("## "):
                if found:
                    break
                words = line.split()
                found = len(words) > 1 and words[1] == version
                continue
            if found:
                lines.append(line.rstrip("\n"))
    return "\n".join(lines).strip() if found else None


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__.strip())
    version = sys.argv[1]
    if version.startswith("v"):
        version = version[1:]
    macos = sys.argv[2] if len(sys.argv) == 3 else "15.0"
    if macos.endswith(".0"):
        macos = macos[:-2]
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    changes = changes_for(version, os.path.join(root, "CHANGES.md"))
    if not changes:
        sys.exit("release_notes.py: CHANGES.md has no entry for %s" % version)
    sys.stdout.write(NOTES.format(version=version, macos=macos, changes=changes))
    return 0


if __name__ == "__main__":
    sys.exit(main())
