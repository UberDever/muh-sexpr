# muh-sexpr

![A group containing the symbol name and a three-byte payload, fox.](docs/wire-example.svg)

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

## Performance

- **Full save.** The campaign took 251 ms to save as raw muh-sexpr (384.3 MiB),
  786 ms as streaming JSON (512.4 MiB), and 914 ms with the base64 muh-sexpr
  layout (512.6 MiB). Both muh-sexpr layouts identify records by their group sigils.
  Each timed save includes file sync, atomic replacement, and directory sync.
  [Save benchmark](integration/save_test.go)
- **Partial read.** With an 8 MiB ASCII field before the requested string,
  a sized chunk took 236 ns, a quote-sentinel chunk 0.47 ms, a symbol 16.81 ms,
  and JSON 14.47 ms. The sized header lets the reader skip the field by length.
  Each reader consumed the whole in-memory record and retained only the target.
  [Read benchmark](partial_read_test.go)
- **Generic JSON values.** For 1,024 small records, `muhjson.Marshal` used
  61,869 bytes, encoded in 0.69 ms, and decoded in 1.30 ms. Go's
  `encoding/json` used 70,059 bytes, encoded in 0.95 ms, and decoded in 3.13 ms.
  [Type mapping](docs/muh-json.md) · [Codec benchmark](muhjson/benchmark_test.go)

Times are medians of three Linux/amd64 runs with Go 1.27.4 on an Intel Xeon Platinum 8573C. Reproduce them with

```sh
go test ./...
go test -tags=integration ./...
go test . -run='^$' -bench=BenchmarkPartialRead -benchmem -benchtime=250ms -count=3
go test ./muhjson -run='^$' -bench=BenchmarkCodecs -benchmem -benchtime=250ms -count=3
go test -tags=integration ./integration -run='^$' -bench=BenchmarkCampaignSave -benchtime=2x -count=3
```
