// Package muhjson maps JSON values to muh-sexpr groups and chunks.
package muhjson

import (
	"encoding/json"
	"fmt"
	"io"
	"sort"
	"strconv"
	"unicode/utf8"

	sx "github.com/UberDever/muh-sexpr"
	"github.com/UberDever/muh-sexpr/internal/syntax"
)

const maxDepth = 10000

// Marshal encodes nil, bool, string, json.Number, []any, and map[string]any.
// Nil maps and slices encode as null. Object keys are sorted.
func Marshal(v any) ([]byte, error) {
	size, err := wireSizeBound(v, 0)
	if err != nil {
		return nil, err
	}
	return appendValue(make([]byte, 0, size), v), nil
}

func shortSymbol(s string, key bool) bool {
	if len(s) == 0 || len(s) > 64 || (!key && s[0] == ':') {
		return false
	}
	for i := 0; i < len(s); i++ {
		if !syntax.SymbolByte(s[i]) {
			return false
		}
	}
	return true
}

func stringSize(s string, key bool) int {
	size := len(s) + 1 // Allow one separator after the preceding field.
	if shortSymbol(s, key) {
		return size
	}
	size += 4 // One decimal digit plus the framing in [nB].
	for n := len(s); n >= 10; n /= 10 {
		size++
	}
	return size
}

func wireSizeBound(v any, depth int) (int, error) {
	if depth > maxDepth {
		return 0, fmt.Errorf("muhjson: nesting exceeds %d", maxDepth)
	}
	switch x := v.(type) {
	case nil:
		return 6, nil
	case bool:
		return len(strconv.FormatBool(x)) + 2, nil
	case string:
		if !utf8.ValidString(x) {
			return 0, fmt.Errorf("muhjson: invalid UTF-8 string")
		}
		return stringSize(x, false), nil
	case json.Number:
		if !validNumber(string(x)) {
			return 0, fmt.Errorf("muhjson: invalid number %q", x)
		}
		return len(x) + 2, nil
	case []any:
		if x == nil {
			return 6, nil
		}
		size := 4 // Optional separator, sigil, and parentheses.
		for _, value := range x {
			n, err := wireSizeBound(value, depth+1)
			if err != nil {
				return 0, err
			}
			size += n
		}
		return size, nil
	case map[string]any:
		if x == nil {
			return 6, nil
		}
		size := 4
		for key, value := range x {
			if !utf8.ValidString(key) {
				return 0, fmt.Errorf("muhjson: invalid UTF-8 key")
			}
			n, err := wireSizeBound(value, depth+1)
			if err != nil {
				return 0, err
			}
			size += stringSize(key, true) + n
		}
		return size, nil
	default:
		return 0, fmt.Errorf("muhjson: unsupported type %T", v)
	}
}

// A separator prevents neighboring symbols from merging or a one-byte
// symbol from becoming the sigil of the next framed element.
func separate(dst []byte) []byte {
	if len(dst) > 0 && syntax.SymbolByte(dst[len(dst)-1]) {
		return append(dst, ' ')
	}
	return dst
}

func appendString(dst []byte, s string, key bool) []byte {
	dst = separate(dst)
	if !shortSymbol(s, key) {
		dst = append(dst, '[')
		dst = strconv.AppendInt(dst, int64(len(s)), 10)
		dst = append(dst, 'B', ']')
	}
	return append(dst, s...)
}

func appendScalar(dst []byte, s string) []byte {
	dst = append(separate(dst), ':')
	return append(dst, s...)
}

func validNumber(s string) bool {
	if len(s) == 0 {
		return false
	}
	first, last := s[0], s[len(s)-1]
	return (first == '-' || first >= '0' && first <= '9') && last >= '0' && last <= '9' && json.Valid([]byte(s))
}

// appendValue writes a value already validated by wireSizeBound.
func appendValue(dst []byte, v any) []byte {
	switch x := v.(type) {
	case nil:
		return appendScalar(dst, "null")
	case bool:
		return appendScalar(dst, strconv.FormatBool(x))
	case string:
		return appendString(dst, x, false)
	case json.Number:
		return appendScalar(dst, string(x))
	case []any:
		if x == nil {
			return appendScalar(dst, "null")
		}
		dst = append(separate(dst), 'a', '(')
		for _, value := range x {
			dst = appendValue(dst, value)
		}
	case map[string]any:
		if x == nil {
			return appendScalar(dst, "null")
		}
		dst = append(separate(dst), 'o', '(')
		var local [8]string
		keys := local[:0]
		if len(x) > len(local) {
			keys = make([]string, 0, len(x))
		}
		for key := range x {
			keys = append(keys, key)
		}
		sort.Strings(keys)
		for _, key := range keys {
			dst = appendString(dst, key, true)
			dst = appendValue(dst, x[key])
		}

	}
	return append(dst, ')')
}

// Unmarshal decodes exactly one value. Numbers retain their spelling as json.Number.
func Unmarshal(data []byte) (any, error) {
	c := sx.NewCursor(data)
	event, err := c.Next()
	if err != nil {
		return nil, err
	}
	value, err := readValue(c, event, 0)
	if err != nil {
		return nil, err
	}
	if _, err = c.Next(); err == io.EOF {
		return value, nil
	}
	if err != nil {
		return nil, err
	}
	return nil, fmt.Errorf("muhjson: extra root value")
}

func readValue(c *sx.Cursor, event sx.Event, depth int) (any, error) {
	if depth > maxDepth {
		return nil, fmt.Errorf("muhjson: nesting exceeds %d", maxDepth)
	}
	switch event.Kind {
	case sx.Chunk:
		p := event.Bytes
		if !event.IsSymbol || len(p) == 0 || p[0] != ':' {
			if !utf8.Valid(p) {
				return nil, fmt.Errorf("muhjson: invalid UTF-8 string")
			}
			return string(p), nil
		}
		p = p[1:]
		switch string(p) {
		case "true":
			return true, nil
		case "false":
			return false, nil
		case "null":
			return nil, nil
		}
		if s := string(p); validNumber(s) {
			return json.Number(s), nil
		}
		return nil, fmt.Errorf("muhjson: invalid scalar")
	case sx.EndGroup:
		return nil, fmt.Errorf("muhjson: missing value")
	}
	switch event.Sigil {
	case 'o':
		return readObject(c, depth)
	case 'a':
	default:
		return nil, fmt.Errorf("muhjson: unknown group sigil %q", event.Sigil)
	}
	event, err := c.Next()
	if err != nil {
		return nil, err
	}
	array := []any{}
	for event.Kind != sx.EndGroup {
		value, err := readValue(c, event, depth+1)
		if err != nil {
			return nil, err
		}
		array = append(array, value)
		event, err = c.Next()
		if err != nil {
			return nil, err
		}
	}
	return array, nil
}

func readObject(c *sx.Cursor, depth int) (any, error) {
	object := make(map[string]any)
	for {
		key, err := c.Next()
		if err != nil {
			return nil, err
		}
		if key.Kind == sx.EndGroup {
			return object, nil
		}
		if key.Kind != sx.Chunk || !utf8.Valid(key.Bytes) {
			return nil, fmt.Errorf("muhjson: expected UTF-8 key")
		}
		value, err := c.Next()
		if err != nil {
			return nil, err
		}
		object[string(key.Bytes)], err = readValue(c, value, depth+1)
		if err != nil {
			return nil, err
		}
	}
}
