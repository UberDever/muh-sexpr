# muh-sexpr

![A group tagged g containing pair, a three-byte fox chunk tagged c, and the nested list (red tail), alongside its tree.](docs/wire-example.svg)

## The format

A document is a sequence of groups and byte chunks. Here’s a player record:

```text
(player
  (name fox)
  (hp 42)
  (note [END]Found a key.
Try the north door.END))
```

The note contains the bytes up to the closing `END`, including the newline.
Groups and framed chunks can optionally carry a one-byte sigil.

## Go library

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

Both read APIs borrow chunk bytes from the input. Use `bytes.Clone` to keep a
small field independently. For many small writes, supply a `bufio.Writer`,
check `Encoder.Finish()`, then flush.

[Round-trip example](example_test.go) · [Wire format](docs/format.md) · [Verbatim config example](integration/testdata/gateway.conf)

## Use case: a game save in muh-json

A JSON save records the player's checkpoint, inventory, and next quest.

```json
{
  "checkpoint": {"level": "North Gate", "position": [12, -3]},
  "inventory": [
    {"item": "key", "quantity": 1},
    {"item": "torch", "quantity": 3}
  ],
  "nextQuest": null,
  "player": "fox",
  "questComplete": false
}
```

The same save in muh-json, with line breaks for readability:

```text
o(
  checkpoint o(level [10]North Gate position a(:12 :-3))
  inventory a(
    o(item key quantity :1)
    o(item torch quantity :3))
  nextQuest :null
  player fox
  questComplete :false)
```

An `o` group holds alternating keys and values. An `a` group holds array
elements. The `:` prefix marks numbers, booleans, and null. Short strings
like `fox` can be symbols. `[10]` gives the byte length of `North Gate`,
including its space.

## Parser performance

`BenchmarkStress` measures cursor traversal, tree construction, opening subparsers and skipping
length-prefixed chunks, scanning 8 MiB payloads, rejecting malformed input, and encoding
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

## License

The muh-sexpr library and format documentation are licensed under the [MIT License](LICENSE).
