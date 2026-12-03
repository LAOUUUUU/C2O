# tests/boot/g5

G5's boot-case data (decision 025, docs/modules/devices.md). The cases
are in [../cases.d/g5.sh](../cases.d/g5.sh) and run through the display
harness ([../display/harness.py](../display/harness.py)).

| File | What |
|---|---|
| [paint.script](paint.script) | QMP tablet events for `paint -t 4`, one block per `c2o: input: ready N`. |
| [paint.session](paint.session) | What paint printed in QEMU for that script: its events and where it showed each frame. The boot case checks paint prints exactly these events; `make g5-goldens` replays them on the host. |
| [goldens](goldens) | SHA-256 of paint's frames (QEMU's screendump format). |
| [goldens.py](goldens.py) | `check DIR` / `record DIR` (record only after looking at the frames; `../display/frames.py png` shows one). |
| [mutate.py](mutate.py) | Mutation checks over G5's code (host and boot mutants); only on a scratch copy without `.git`; `nice -n 15`. |
| [interactive.script](interactive.script) | `g5-mouse`: a mouse stroke, a key that must not reach the shell, Esc. |

When paint's drawing changes: run `make g5-goldens` (it fails), look at
`build/host/g5/frames/*.ppm`, then `python3 tests/boot/g5/goldens.py
record build/host/g5/frames`. When the script changes: run the `g5-paint`
case once with `--out`, take its event lines into `paint.session`, and
record again.
