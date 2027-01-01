# KDE Connect desktop maintenance

This checkout is a personal patch stack on top of upstream KDE Connect:

- `add: link encryption readout on the device page` (PQC negotiation readout)
- `add: in-memory PBI artwork transfer in the MPRIS sender`
- `add: boot-time updater for the KDE Connect desktop patch stack`
- `fix: keep KDE Connect notification icons in memory`
- `fix: stop storing runtime helper files in /tmp`
- `fix: stop KDE Connect overwrites from exposing .part files`

The public fork is `https://github.com/DanGLVK/kdeconnect-kde`. The local
`origin` remote stays pointed at `invent.kde.org/network/kdeconnect-kde.git`
so the updater can rebase onto the latest upstream; the personal fork is kept
as the `fork` remote.

## Install

```bash
install -m 755 tools/kdeconnect-desktop-boot ~/.local/bin/kdeconnect-desktop-boot
cp tools/kdeconnect-desktop-boot.desktop ~/.config/autostart/kdeconnect-desktop-boot.desktop
```

## What the boot updater does

1. Fetches `origin/master` and rebases the local patch commits onto it.
   Uncommitted local notes such as `AGENTS.md` are preserved with
   `--autostash`; a rebase conflict is aborted and reported without changing
   the installed build.
2. Compares `git rev-parse HEAD` with the marker in
   `~/.local/share/kdeconnect-desktop/installed-commit`. If unchanged, it
   skips the build and `pkexec` prompt.
3. Builds in `~/kdeconnect-kde/build` and pushes the rebased patch stack to the
   personal GitHub fork with `--force-with-lease`.
4. Installs via `pkexec /usr/bin/cmake --install <build-dir>`, updates the
   marker, and restarts the user daemon service
   `app-org.kde.kdeconnect.daemon@autostart.service`.

Set `KDE_CONNECT_SKIP_INSTALL=1` to build only, or
`KDE_CONNECT_SKIP_PUSH=1` to skip publishing the fork. The log is written to
`~/.local/share/kdeconnect-desktop/boot-update.log`.

## Forcing a rebuild

Remove the marker or pass a changed local commit:

```bash
rm -f ~/.local/share/kdeconnect-desktop/installed-commit
~/.local/bin/kdeconnect-desktop-boot
```

## KIO overwrite ".part" quirk

KDE Connect copies to `kdeconnect://device/storage/name` by forwarding the KIO
`put` to a local sshfs mount. On KDE Frameworks 6.33, KIO's local `file`
worker defaults to `MarkPartial=true` and writes `name.part` next to an
existing destination, then renames it over `name`. Over sshfs the phone sees
both the old destination and the full `name.part` until the rename.

`KioKdeconnect::put()` forwards the job with per-job metadata
`MarkPartial=false`, so the `file` worker overwrites `name` directly and no
`.part` sibling appears on the phone. This only affects KDE Connect
destinations. The tradeoff is that a failed or cancelled overwrite can leave
the destination incomplete instead of preserving the old file until rename.

Verification: copy over an existing destination while checking the destination
directory mid-transfer for a `*.part` entry; only the final filename should
appear. A temporary D-Bus mock can map `getDirectories()` to a local directory
and `QT_PLUGIN_PATH` can point KIO at the build-tree plugin
(`build/bin/kf6/kio/kdeconnect.so`) without installing anything.