package muhsexpr_test

import (
	"bytes"
	"fmt"
	"strconv"
	"strings"
	"testing"

	sx "github.com/UberDever/muh-sexpr"
)

// Encode a batch of packets to a reusable memory buffer. The fixture mixes
// small fields with periodic 4 KiB payloads. Every revision emits sized chunks.
func benchCoreEncode(b *testing.B) {
	const packets = 256
	rows := make([][][]byte, packets)
	var expected bytes.Buffer
	expected.WriteByte('(')
	for i := range rows {
		size := 16 + i%64
		if i%16 == 0 {
			size = 4096
		}
		payload := make([]byte, size)
		for j := range payload {
			payload[j] = byte(i + 31*j)
		}
		rows[i] = [][]byte{
			[]byte("seq"), []byte(strconv.Itoa(i)),
			[]byte("source"), []byte(fmt.Sprintf("sensor-%02d", i%32)),
			[]byte("packet"), payload,
		}
		expected.WriteByte('(')
		for _, field := range rows[i] {
			fmt.Fprintf(&expected, "[%d"+stressCountEnd, len(field))
			expected.Write(field)
		}
		expected.WriteByte(')')
	}
	expected.WriteByte(')')

	var out bytes.Buffer
	out.Grow(expected.Len())
	b.SetBytes(int64(expected.Len()))
	b.ReportAllocs()
	for b.Loop() {
		out.Reset()
		enc := sx.NewEncoder(&out)
		enc.BeginGroup()
		for _, row := range rows {
			enc.BeginGroup()
			for _, field := range row {
				enc.Chunk(field)
			}
			enc.EndGroup()
		}
		enc.EndGroup()
		if err := enc.Finish(); err != nil {
			b.Fatal(err)
		}
	}
	if !bytes.Equal(out.Bytes(), expected.Bytes()) {
		b.Fatal("encoded packet batch differs from the reference wire bytes")
	}
	b.ReportMetric(float64(expected.Len()), "wire-B")
}

func benchReject(b *testing.B) {
	const size = 1 << 20
	for _, tc := range []struct {
		name   string
		header string
		reason string
	}{
		{"TruncatedSized", fmt.Sprintf("[%d"+stressCountEnd, size+1), "size exceeds available bytes"},
		{"MissingSentinel", "[END]", "missing closing sentinel"},
	} {
		b.Run(tc.name, func(b *testing.B) {
			wire := append([]byte(tc.header), bytes.Repeat([]byte{'x'}, size)...)
			reject := func() error {
				_, err := sx.NewCursor(wire).Next()
				return err
			}
			err := reject()
			if err == nil || !strings.Contains(err.Error(), tc.reason) {
				b.Fatalf("expected %q, got %v", tc.reason, err)
			}
			b.ReportAllocs()
			for b.Loop() {
				if reject() == nil {
					b.Fatal("accepted incomplete chunk")
				}
			}
			b.ReportMetric(float64(len(wire)), "wire-B")
		})
	}
}
