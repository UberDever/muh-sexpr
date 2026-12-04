# muh-sexpr

![A group containing the short chunk name and a three-byte payload, fox.](docs/wire-example.svg)

## The format

A document is a sequence of groups and byte chunks. Here’s a player record:

```text
({player}
  ({name} [3B]fox)
  [11E]({hp} {42})
  ({note} [END]Found a key.
Try the north door.END))
```

Parentheses group children in order. `{name}` is a short byte chunk.
`[3B]fox` takes three literal bytes, while `[END]` takes everything up to the
first matching `END`, including the newline. `[11E]` wraps one complete element, the
`({hp} {42})` group. Call `Next()` to enter it, or `SkipSized()` at its header
to advance past all eleven bytes without validating the contents.

## Go library

Install with `go get github.com/UberDever/muh-sexpr@v0.1.0`.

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

## Performance

Safe to say, could be better than JSON, if you want it too.

- **Full save.** The same campaign took 362 ms to save as raw muh-sexpr
  (384 MiB), 664 ms as streaming JSON (512 MiB), and 724 ms with the heavier
  base64 muh-sexpr layout (513 MiB). Each timed save included file sync,
  atomic replacement, and directory sync. [Save benchmark](integration/save_test.go)
- **Partial read.** With an 8 MiB ASCII field before the requested string, a sized
  chunk took 79 ns, a braced chunk took 4.67 ms, and JSON took 5.35 ms. All
  inputs were already in memory. Each reader retained only the requested field
  and consumed the whole record. [Read benchmark](partial_read_test.go)
- **Generic JSON values.** The optional `muhjson` package preserves JSON types
  on the same wire format. On 1,024 small records it used 1.46% more wire space
  than JSON and decoded in 607 µs versus 1,539 µs with Go's `encoding/json`.
  [Type mapping](docs/muh-json.md) · [Codec benchmark](muhjson/benchmark_test.go)

Results are medians of three local Linux/amd64 runs. Reproduce them with

```sh
go test ./...
go test -tags=integration ./...
go test . -run='^$' -bench=BenchmarkPartialRead -benchmem -benchtime=250ms -count=3
go test ./muhjson -run='^$' -bench=BenchmarkCodecs -benchmem -benchtime=250ms -count=3
go test -tags=integration ./integration -run='^$' -bench=BenchmarkCampaignSave -benchtime=2x -count=3
```
