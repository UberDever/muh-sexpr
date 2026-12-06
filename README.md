# muh-sexpr

![The wire p(fox h[2B]42) and its decoded tree: a group tagged p containing the symbol fox and a chunk tagged h with payload 42.](docs/wire-example.svg)

## The format

A document is a sequence of groups and byte chunks. Here’s a player record:

```text
p(
  n[3B]fox
  h[6E][2B]42
  t[END]Found a key.
Try the north door.END)
```

The sigil `p` tags the player group. Its children are chunks tagged `n` (name),
`h` (health), and `t` (note). The name has a three-byte payload. The note ends
at the first matching `END` and includes the newline. In `h[6E][2B]42`, the six
bytes inside the sized element encode the chunk `[2B]42`. Call `Next()` to read
it with sigil `h`, or `SkipSized()` to skip the span.

## Go library

This checkout implements the revised wire format. In particular, `{fox}` now
decodes as the five literal bytes of a symbol. Use `[0B]` for an empty chunk.

muh-sexpr is a Go library for applications that own their data format. One
parser handles readable fields, verbatim multiline text, and raw binary. A
length-prefixed chunk lets an in-memory reader borrow the payload or skip
straight to the next field.

You can use it for:
- A game that stores a level name as UTF-8 and its tile grid as packed integers.
- The application that owns the field widths, byte order, and version transitions.
- JSONy general configuration since we have [muh-json](muhjson/)
- Intermediate format for generic trees, XML-esque


| API | Use |
| --- | --- |
| `NewCursor(data)` | Walk an in-memory document one event at a time until `io.EOF`. |
| `Parse(data)` | Build a tree for repeated access to groups and children. |
| `NewEncoder(w)` | Write groups and length-prefixed chunks to an `io.Writer`. |

Read the tag from `Event.Sigil` on a `BeginGroup` or `Chunk`, or from
`Element.Sigil()` in the tree. Zero means untagged. Use `BeginGroupWithSigil`
and `ChunkWithSigil` to write tagged data. Use `Event.IsSymbol` or `Element.IsSymbol()` to tell a
bare symbol from a framed chunk with the same bytes.

Both read APIs borrow chunk bytes from the input. Use `bytes.Clone` to keep a
small field independently. For many small writes, supply a `bufio.Writer`,
check `Encoder.Finish()`, then flush.

[Round-trip example](example_test.go) · [Wire format](docs/format.md) · [Verbatim config example](integration/testdata/gateway.conf)

## Parser performance

`BenchmarkStress` measures cursor traversal, tree construction, skipping sized
elements, scanning 8 MiB payloads, rejecting malformed input, and encoding
grouped binary records. Its muh-json cases measure real encoding and decoding
of small records, long text, and deeply nested values. Fixture creation and
full-content checks are outside the timed loops.

Run the suite once:

```sh
go test . -run='^$' -bench='^BenchmarkStress$' -benchmem -cpu=1
```

To compare a change, run the **same harness** on both revisions. This also
works with uncommitted changes:

```sh
COUNT=8 BENCHTIME=150ms scripts/bench-revisions.sh /tmp/muh-comparison HEAD WORKTREE
benchstat before=/tmp/muh-comparison/01.txt after=/tmp/muh-comparison/02.txt
```

Use a fresh output directory for each comparison. The script records revision
IDs, toolchain, harness hashes, and raw Go benchmark samples. Pull request CI
compares base and head and publishes the benchstat report in the run summary.
Inspect time, allocated bytes, allocation count, and encoded size per case.
An unsupported spelling has no sample on that revision.

[Historical comparison and methodology](docs/benchmark-history.md)
