# packs/

Sources of C2O support packs: signed `.c2pack` files the hub installs
(K7, [decision 006](../docs/decisions/006-modules-and-packs.md)). Each
subfolder is one pack: its kernel module (if any) and what goes in it. The
make rules live in `mk/<pack>.mk`; packs are signed with the build's key.

## Subfolders
- [mac/](mac/README.md): the `mac` pack: Mach-O format and Darwin personality (Mac track, M1).
