# rootfs/

Files that go into the initial file system besides the programs. The
Makefile packs `rootfs/etc/*` into `/etc` of `build/initfs.img` with
[../tools/mkinitfs.py](../tools/mkinitfs.py); the kernel unpacks it into
its RAM file system at boot.

## Files
| File | What |
|---|---|
| [etc/motd](etc/motd) | The welcome text (`cat /etc/motd` in the shell). |
