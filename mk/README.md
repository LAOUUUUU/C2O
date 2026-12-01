# mk/

Make fragments kept outside the root `Makefile`.

## Files
| File | What |
|---|---|
| [mac.mk](mac.mk) | Mac track M1, included by the root Makefile: `make test-mac` (host tests `test_macho`, `test_macho_darwin`), `make mac-pack` (the darwin module as one relocatable, the native helpers, the signed `mac` pack), `make mac-boot-image` (an image with the pack in its initfs, built in `build/mac-tree`), `make test-mac-boot` (that image, then the boot cases). `C2O_MAC_PACK=1` puts the pack into the development initfs. |
| [k7.mk](k7.mk) | K7 (modules, packs, signatures). Works on its own: `tools/box.sh -f mk/k7.mk test-k7` builds the five new kernel files with the kernel's aarch64 flags and checks what they call (`k7-kcheck`), runs the ld.lld oracle (`k7-oracle`), then `test_sha512`, `test_ed25519`, `test_field`, `test_c2pack`, `test_module` and `test_mkpack.py`. About a minute on the box. Once the root Makefile has `-include mk/k7.mk` (K7 part 2), the same targets work from there. |
