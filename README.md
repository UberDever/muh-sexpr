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

- **Full save.** The campaign took 271 ms to save as raw muh-sexpr (384.3 MiB),
  709 ms as streaming JSON (512.4 MiB), and 823 ms with the base64 muh-sexpr
  layout (512.6 MiB). Both muh-sexpr layouts use symbols for eligible fields.
  Each timed save includes file sync, atomic replacement, and directory sync.
  [Save benchmark](integration/save_test.go)
- **Partial read.** With an 8 MiB ASCII field before the requested string,
  a sized chunk took 188 ns, a braced chunk 8.55 ms, a symbol 16.29 ms, and
  JSON 13.08 ms. The sized header lets the reader skip the field by length.
  Each reader consumed the whole in-memory record and retained only the target.
  [Read benchmark](partial_read_test.go)
- **Generic JSON values.** For 1,024 small records, `muhjson.Marshal` used
  59,820 bytes, encoded in 0.73 ms, and decoded in 1.08 ms. Go's
  `encoding/json` used 70,059 bytes, encoded in 0.84 ms, and decoded in 2.72 ms.
  [Type mapping](docs/muh-json.md) · [Codec benchmark](muhjson/benchmark_test.go)

Times are medians of three Linux/amd64 runs with Go 1.27.4 on an Intel Xeon Platinum 8573C. Reproduce them with

```sh
go test ./...
go test -tags=integration ./...
go test . -run='^$' -bench=BenchmarkPartialRead -benchmem -benchtime=250ms -count=3
go test ./muhjson -run='^$' -bench=BenchmarkCodecs -benchmem -benchtime=250ms -count=3
go test -tags=integration ./integration -run='^$' -bench=BenchmarkCampaignSave -benchtime=2x -count=3
```
