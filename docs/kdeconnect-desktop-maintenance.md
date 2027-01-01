# KDE Connect desktop maintenance

This checkout is a personal patch stack on top of upstream KDE Connect:

- `add: link encryption readout on the device page` (PQC negotiation readout)
- `add: in-memory PBI artwork transfer in the MPRIS sender`
- `add: boot-time updater for the KDE Connect desktop patch stack`
- `fix: keep KDE Connect notification icons in memory`
- `fix: stop storing runtime helper files in /tmp`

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