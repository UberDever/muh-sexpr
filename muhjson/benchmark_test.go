package muhjson

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"reflect"
	"strconv"
	"strings"
	"testing"
)

func decodeJSON(data []byte) (any, error) {
	dec := json.NewDecoder(bytes.NewReader(data))
	dec.UseNumber()
	var value any
	if err := dec.Decode(&value); err != nil {
		return nil, err
	}
	var extra any
	if err := dec.Decode(&extra); err != io.EOF {
		if err != nil {
			return nil, err
		}
		return nil, fmt.Errorf("extra JSON value")
	}
	return value, nil
}

func BenchmarkCodecs(b *testing.B) {
	records := make([]any, 1024)
	for i := range records {
		records[i] = map[string]any{"port": json.Number(strconv.Itoa(8000 + i)), "host": fmt.Sprintf("node-%d", i), "enabled": i%2 == 0, "tags": []any{"edge", nil}}
	}
	config := strings.Repeat("endpoint \"Zürich\" {\n  enabled true\n}\n", 16384)
	for _, fixture := range []struct {
		name  string
		value any
	}{
		{"Fields", records},
		{"Text", map[string]any{"config": config}},
	} {
		for _, codec := range []struct {
			name   string
			encode func(any) ([]byte, error)
			decode func([]byte) (any, error)
		}{{"JSON", json.Marshal, decodeJSON}, {"MuhJSON", Marshal, Unmarshal}} {
			data, err := codec.encode(fixture.value)
			if err != nil {
				b.Fatal(err)
			}
			got, err := codec.decode(data)
			if err != nil || !reflect.DeepEqual(got, fixture.value) {
				b.Fatal("round trip failed", err)
			}
			name := fixture.name + "/" + codec.name
			b.Run(name+"/Encode", func(b *testing.B) {
				b.ReportAllocs()
				for b.Loop() {
					if _, err := codec.encode(fixture.value); err != nil {
						b.Fatal(err)
					}
				}
				b.ReportMetric(float64(len(data)), "wire-B")
			})
			b.Run(name+"/Decode", func(b *testing.B) {
				b.ReportAllocs()
				for b.Loop() {
					if _, err := codec.decode(data); err != nil {
						b.Fatal(err)
					}
				}
				b.ReportMetric(float64(len(data)), "wire-B")
			})
		}
	}
}
