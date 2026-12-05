package muhsexpr_test

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"strconv"
	"testing"

	sx "github.com/UberDever/muh-sexpr"
)

// The fixture is a flat record of string fields. Read the whole record,
// retaining only the requested field, just like the partial JSON struct.
func readTarget(data []byte) (string, error) {
	c := sx.NewCursor(data)
	event, err := c.Next()
	if err != nil {
		return "", err
	}
	if event.Kind != sx.BeginGroup {
		return "", fmt.Errorf("expected record")
	}
	var target string
	for {
		key, err := c.Next()
		if err != nil {
			return "", err
		}
		if key.Kind == sx.EndGroup {
			break
		}
		if key.Kind != sx.Chunk {
			return "", fmt.Errorf("expected field name")
		}
		value, err := c.Next()
		if err != nil {
			return "", err
		}
		if value.Kind != sx.Chunk {
			return "", fmt.Errorf("expected field value")
		}
		if string(key.Bytes) == "target" {
			target = string(value.Bytes)
		}
	}
	if _, err = c.Next(); err != io.EOF {
		if err != nil {
			return "", err
		}
		return "", fmt.Errorf("extra record")
	}
	return target, nil
}

func readJSONTarget(data []byte) (string, error) {
	var record struct {
		Target string `json:"target"`
	}
	err := json.Unmarshal(data, &record)
	return record.Target, err
}

func BenchmarkPartialRead(b *testing.B) {
	for _, size := range []int{0, 64 << 10, 8 << 20} {
		payload := bytes.Repeat([]byte("x"), size)
		record := struct {
			Payload string `json:"payload"`
			Target  string `json:"target"`
		}{string(payload), "checkpoint"}
		jsonData, err := json.Marshal(record)
		if err != nil {
			b.Fatal(err)
		}
		type fixture struct {
			name string
			data []byte
			read func([]byte) (string, error)
		}
		fixtures := []fixture{
			{"JSON", jsonData, readJSONTarget},
			{"Sized", fmt.Appendf(nil, "(payload[%dB]%s target checkpoint)", size, payload), readTarget},
			{"Braced", fmt.Appendf(nil, "(payload{%s}target checkpoint)", payload), readTarget},
		}
		if size > 0 {
			fixtures = append(fixtures, fixture{"Symbol", fmt.Appendf(nil, "(payload %s target checkpoint)", payload), readTarget})
		}
		for _, tc := range fixtures {
			b.Run(strconv.Itoa(size)+"/"+tc.name, func(b *testing.B) {
				b.ReportAllocs()
				for b.Loop() {
					got, err := tc.read(tc.data)
					if err != nil || got != record.Target {
						b.Fatalf("got %q, err %v", got, err)
					}
				}
			})
		}
	}
}
