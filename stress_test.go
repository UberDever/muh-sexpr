package muhsexpr_test

import (
	"bytes"
	"fmt"
	"io"
	"strconv"
	"testing"

	sx "github.com/UberDever/muh-sexpr"
)

// Select the revision's byte-count spelling before constructing benchmark fixtures.
var stressCountEnd = func() string {
	if stressChunkProbe("[1]x", "x") {
		return "]"
	}
	return "B]"
}()

// BenchmarkStress also runs on older versions of the parser. Each named parser
// case uses the same payloads with the byte-count spelling for that revision.
// The codec cases use the same logical values.
func BenchmarkStress(b *testing.B) {
	b.Run("FixedWire/Mixed", func(b *testing.B) { benchMixed(b, "Sized") })
	hasBraces := stressChunkProbe("{fox}", "fox")
	hasSymbols := stressChunkProbe("fox", "fox")
	doc, err := sx.Parse([]byte("r()"))
	hasSigils := err == nil && len(doc) == 1 && doc[0].Kind() == sx.ElementKindGroup
	for _, feature := range []struct {
		name      string
		supported bool
	}{{"Braces", hasBraces}, {"Symbols", hasSymbols}, {"Sigils", hasSigils}} {
		b.Run("Feature/"+feature.name+"/Mixed", func(b *testing.B) {
			if !feature.supported {
				b.Skip("syntax unavailable on this revision")
			}
			benchMixed(b, feature.name)
		})
	}

	payload := bytes.Repeat([]byte("x"), 8<<20)
	b.Run("FixedWire/Scan8MiB/Sentinel", func(b *testing.B) {
		benchLargeChunk(b, fmt.Appendf(nil, `["]%s"`, payload), payload)
	})
	// Every eighth byte starts a near match. The closing sentinel occurs only
	// at the very end, as it might in a large embedded text or binary field.
	b.Run("FixedWire/Scan8MiB/MultiByteSentinel", func(b *testing.B) {
		content := bytes.Repeat([]byte("END-BLOx"), 1<<20)
		benchLargeChunk(b, fmt.Appendf(nil, "[END-BLOB]%sEND-BLOB", content), content)
	})
	b.Run("FixedWire/Scan8MiB/Sized", func(b *testing.B) {
		benchLargeChunk(b, fmt.Appendf(nil, "[%d"+stressCountEnd+"%s", len(payload), payload), payload)
	})
	b.Run("Feature/Braces/Scan8MiB", func(b *testing.B) {
		if !hasBraces {
			b.Skip("braced chunk syntax unavailable")
		}
		benchLargeChunk(b, fmt.Appendf(nil, "{%s}", payload), payload)
	})
	b.Run("Feature/Symbols/Scan8MiB", func(b *testing.B) {
		if !hasSymbols {
			b.Skip("symbol syntax unavailable")
		}
		benchLargeChunk(b, payload, payload)
	})
	b.Run("CoreEncode", benchCoreEncode)
	b.Run("MuhJSON", benchmarkStressCodec)
	b.Run("Reject", benchReject)
}

func stressChunkProbe(wire, want string) bool {
	doc, err := sx.Parse([]byte(wire))
	return err == nil && len(doc) == 1 && doc[0].Kind() == sx.ElementKindChunk && string(doc[0].Bytes()) == want
}

// Records contain an ID, a nested group with empty, sentinel, and binary
// chunks, and a short status field. The packed version frames each record as a byte chunk.
// The final marker is outside all spans so a skip must land on the right byte.
func benchMixed(b *testing.B, spelling string) {
	const records = 256
	var wire, packed bytes.Buffer
	raw := make([]byte, 1024)
	for i := range raw {
		raw[i] = byte(i) // includes every delimiter, NUL, and invalid UTF-8
	}
	field := func(s string) string {
		switch spelling {
		case "Sized":
			return fmt.Sprintf("[%d"+stressCountEnd+"%s", len(s), s)
		case "Braces":
			return "{" + s + "}"
		default:
			return s
		}
	}
	var recordSigil, blobSigil string
	if spelling == "Sigils" {
		recordSigil, blobSigil = "r", "b"
	}
	for i := range records {
		group := fmt.Sprintf("(%s %s # fields\n([0"+stressCountEnd+"[END]north roadEND%s[%d"+stressCountEnd+"%s) %s)",
			field("id"), field(strconv.Itoa(i)), blobSigil, len(raw), raw, field("ready"))
		record := recordSigil + group
		fmt.Fprintln(&wire, record)
		fmt.Fprintf(&packed, "[%d"+stressCountEnd+"%s", len(record), record)
	}
	wire.WriteString("[3" + stressCountEnd + "end")
	packed.WriteString("[3" + stressCountEnd + "end")
	data := wire.Bytes()

	// Verify payload contents and grouping once, outside the measurements.
	doc, err := sx.Parse(data)
	if err != nil || len(doc) != records+1 || string(doc[records].Bytes()) != "end" {
		b.Fatalf("invalid record sequence: length %d, error %v", len(doc), err)
	}
	for i, record := range doc[:records] {
		fields := record.Children()
		if len(fields) != 4 || string(fields[0].Bytes()) != "id" ||
			string(fields[1].Bytes()) != strconv.Itoa(i) || string(fields[3].Bytes()) != "ready" {
			b.Fatalf("wrong fields in record %d", i)
		}
		body := fields[2].Children()
		if len(body) != 3 || body[0].Kind() != sx.ElementKindChunk || len(body[0].Bytes()) != 0 ||
			string(body[1].Bytes()) != "north road" || !bytes.Equal(body[2].Bytes(), raw) {
			b.Fatalf("wrong nested payload in record %d", i)
		}
	}

	b.Run("Cursor", func(b *testing.B) {
		b.ReportAllocs()
		for b.Loop() {
			c := sx.NewCursor(data)
			var events int
			for {
				_, err := c.Next()
				if err == io.EOF {
					break
				}
				if err != nil {
					b.Fatal(err)
				}
				events++
			}
			if events != records*10+1 { // Six chunks and two group pairs per record.
				b.Fatalf("got %d events", events)
			}
		}
		b.ReportMetric(float64(len(data)), "wire-B")
	})
	b.Run("Tree", func(b *testing.B) {
		b.ReportAllocs()
		for b.Loop() {
			doc, err := sx.Parse(data)
			if err != nil || len(doc) != records+1 {
				b.Fatalf("got %d roots, error %v", len(doc), err)
			}
		}
		b.ReportMetric(float64(len(data)), "wire-B")
	})
	b.Run("Subparser", func(b *testing.B) {
		b.ReportAllocs()
		for b.Loop() {
			c := sx.NewCursor(packed.Bytes())
			for range records {
				ev, err := c.Next()
				if err != nil {
					b.Fatal(err)
				}
				// NewCursor also works on revisions predating the Subparser convenience method.
				sub := sx.NewCursor(ev.Bytes)
				var count int
				for {
					_, err := sub.Next()
					if err == io.EOF {
						break
					}
					if err != nil {
						b.Fatal(err)
					}
					count++
				}
				if count != 10 {
					b.Fatal(count)
				}
			}
		}
		b.ReportMetric(float64(packed.Len()), "wire-B")
	})
	b.Run("SkipSized", func(b *testing.B) {
		b.ReportAllocs()
		for b.Loop() {
			c := sx.NewCursor(packed.Bytes())
			for range records {
				if _, err := c.Next(); err != nil {
					b.Fatalf("skip failed: %v", err)
				}
			}
			ev, err := c.Next()
			if err != nil || ev.Kind != sx.Chunk || string(ev.Bytes) != "end" {
				b.Fatalf("missing final marker: %v", err)
			}
		}
		b.ReportMetric(float64(packed.Len()), "wire-B")
	})
}

func benchLargeChunk(b *testing.B, data, payload []byte) {
	doc, err := sx.Parse(data)
	if err != nil || len(doc) != 1 || doc[0].Kind() != sx.ElementKindChunk || !bytes.Equal(doc[0].Bytes(), payload) {
		b.Fatalf("incorrect large payload: %v", err)
	}
	b.ReportAllocs()
	for b.Loop() {
		c := sx.NewCursor(data)
		ev, err := c.Next()
		if err != nil || len(ev.Bytes) != len(payload) {
			b.Fatalf("read %d bytes: %v", len(ev.Bytes), err)
		}
	}
	b.ReportMetric(float64(len(data)), "wire-B")
}
