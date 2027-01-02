# tests/boot/display/

The display and input boot tests (G1-G3): a harness that drives QEMU through its serial line and QMP, the golden frames, the input scripts with their expected event logs, and the mutation checks. The cases themselves are in [../cases.d/display.sh](../cases.d/display.sh). See [docs/modules/display.md](../../../docs/modules/display.md).

## Files
| File | What |
|---|---|
| [harness.py](harness.py) | Runs one case: QEMU with a serial socket and a QMP socket (short paths in `/tmp`). On `c2o: display: frame done TAG` it screendumps and compares the SHA-256 with `goldens`; on `c2o: input: ready N` it plays step N of `--script`; on `c2o: display: resize WxH` it asks QEMU's VNC server for that size; every marker gets one line back. Checks `--expect` lines, `--events` (the exact event log), a clean power-off and no PANIC/EXCEPTION. G4: `--at TEXT\|N\|ACTION\|ARG` acts on the serial stream (keys, type, vnc resize, dump against `console_replay` of the serial bytes, panic: decode the screen's QR code and compare with the printed URL); `--fault` for a panic. |
| [goldens](goldens) | SHA-256 of each golden frame in QEMU's screendump format (binary PPM): boot frames at 640x480, 1024x768, 1280x800, 1920x1080, the test pattern at three sizes, the damage frame. Written by `frames.py record` from the host test's frames after looking at them. |
| [frames.py](frames.py) | `check-host` (host frames against the goldens), `record`, `diff` (a failed frame as an image, differing pixels red), `png`. |
| [vnc_resize.py](vnc_resize.py) | A small RFB 3.8 client that asks QEMU's VNC server for a desktop size (SetDesktopSize), as a window resize would; virtio-gpu turns it into a display event. |
| [font_table.py](font_table.py) | Generates `kernel/drivers/display_font.h` from `display_font.txt` (checks every glyph); `--sheet` draws all glyphs to look at. |
| [console.script](console.script) | G4: keys typed on the virtio keyboard (`type TEXT`, `send-key`): `ls /bin`, `exit`, every printable character. |
| [screen_qr.swift](screen_qr.swift) | G4: decodes the QR code in a screenshot with CoreImage (built as `build/host/screen-qr`, macOS only). |
| [mark_table.py](mark_table.py) | Generates `kernel/drivers/display_mark.h` from the brand's `c2o-mark-geometry.json`. |
| [input-keys.script](input-keys.script), [input-mouse.script](input-mouse.script), [input-tablet.script](input-tablet.script) | QMP `input-send-event` steps (`[N]` headers, one JSON event list per line). |
| [input-keys.expect](input-keys.expect), [input-mouse.expect](input-mouse.expect), [input-tablet.expect](input-tablet.expect) | The exact `c2o: input: ev` lines each script must produce. |
| [mutate.py](mutate.py) | Mutation checks over the display, virtio and input code: host mutants run their host test, boot mutants a few display cases. Only on a scratch copy without `.git`; run with `nice -n 15`. |
