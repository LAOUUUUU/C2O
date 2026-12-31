# tests/host/cmd/

Host tests of c2o-cmd ([user/lib/cmd/](../../../user/lib/cmd/README.md)) and of `/bin/c2o`'s table. `make test-cmd`; part
of `make test-host`.

## Files
| File | What |
|---|---|
| [cmd_test.h](cmd_test.h) | An output that keeps what each fd got; its own checks for "nothing a terminal obeys" and for JSON. |
| [test_cmd_text.c](test_cmd_text.c) | Lines, cleaned text and streams, numbers, sizes, columns, JSON. |
| [test_cmd_parse.c](test_cmd_parse.c) | Words, mistyped words, flags, help, short names, questions, errors; the old programs' texts. |
| [test_c2o_table.c](test_c2o_table.c) | The real table (`user/c2o/table.c`) with functions that only note what ran. |
| [test_c2o_run.c](test_c2o_run.c), [fake/](fake/) | `/bin/c2o` itself (`user/c2o`) over calls the test answers: writes that fail or are cut short, errors in the middle of `net`, what a console, a terminal, a disk, a pipe and a file on fd 1 get, the question on fd 2. |
| [fuzz_cmd.c](fuzz_cmd.c) | Random texts, streams and command lines. |
| [mutate.py](mutate.py) | Mutation checks of the parser, the cleaning and the archive's links. Only in a scratch copy. |
