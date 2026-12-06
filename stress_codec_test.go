package muhsexpr_test

import (
	"encoding/json"
	"reflect"
	"strconv"
	"strings"
	"testing"

	"github.com/UberDever/muh-sexpr/muhjson"
)

// Generate logical JSON values, then let each revision produce its own wire data.
func benchmarkStressCodec(b *testing.B) {
	records := make([]any, 1024)
	for i := range records {
		records[i] = map[string]any{
			"port":    json.Number(strconv.Itoa(8000 + i)),
			"host":    "node-" + strconv.Itoa(i),
			"enabled": i%2 == 0,
			"tags":    []any{"edge", nil},
		}
	}
	text := map[string]any{
		"config": strings.Repeat("endpoint \"Zürich\" {\n  enabled true\n}\n", 16384),
		"notes":  []any{"", ":true", "two words", "a#b", strings.Repeat("x", 65)},
	}
	var nested any = json.Number("1.20e+3")
	for level := 0; level < 128; level++ {
		nested = map[string]any{"children": []any{nested}}
	}

	for _, fixture := range []struct {
		name  string
		value any
	}{
		{"Records", records},
		{"Text", text},
		{"Nested", nested},
	} {
		b.Run(fixture.name, func(b *testing.B) {
			wire, err := muhjson.Marshal(fixture.value)
			if err != nil {
				b.Fatal(err)
			}
			got, err := muhjson.Unmarshal(wire)
			if err != nil || !reflect.DeepEqual(got, fixture.value) {
				b.Fatalf("round trip failed: %v", err)
			}

			b.Run("Encode", func(b *testing.B) {
				b.ReportAllocs()
				for b.Loop() {
					if _, err := muhjson.Marshal(fixture.value); err != nil {
						b.Fatal(err)
					}
				}
				b.ReportMetric(float64(len(wire)), "wire-B")
			})
			b.Run("Decode", func(b *testing.B) {
				b.ReportAllocs()
				for b.Loop() {
					if _, err := muhjson.Unmarshal(wire); err != nil {
						b.Fatal(err)
					}
				}
				b.ReportMetric(float64(len(wire)), "wire-B")
			})
		})
	}
}
