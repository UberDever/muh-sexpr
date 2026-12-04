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
		var sized bytes.Buffer
		enc := sx.NewEncoder(&sized)
		enc.BeginGroup()
		enc.Chunk([]byte("payload"))
		enc.Chunk(payload)
		enc.Chunk([]byte("target"))
		enc.Chunk([]byte(record.Target))
		enc.EndGroup()
		if err := enc.Finish(); err != nil {
			b.Fatal(err)
		}
		var braced bytes.Buffer
		braced.WriteString("({payload}{")
		braced.Write(payload)
		braced.WriteString("}{target}{checkpoint})")
		for _, tc := range []struct {
			name string
			data []byte
			read func([]byte) (string, error)
		}{
			{"JSON", jsonData, readJSONTarget}, {"Sized", sized.Bytes(), readTarget}, {"Braced", braced.Bytes(), readTarget},
		} {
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
