// Package muhjson maps JSON values to muh-sexpr groups and chunks.
package muhjson

import (
	"encoding/json"
	"fmt"
	"io"
	"sort"
	"strconv"
	"strings"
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

// Keep short fields readable and leave long payloads directly skippable.
func braced(s string) bool {
	return len(s) <= 64 && strings.IndexByte(s, '{') < 0 && strings.IndexByte(s, '}') < 0
}

func shortSymbol(s string, prefix bool) bool {
	if len(s) > 64 || (s == "" && !prefix) {
		return false
	}
	for i := 0; i < len(s); i++ {
		if !syntax.SymbolByte(s[i]) {
			return false
		}
	}
	return true
}

func chunkSize(s string, stringValue bool) int {
	size := len(s) + 1 // Allow one separator after the preceding field.
	if stringValue {
		size++ // The colon in a symbol or the s sigil on a framed string.
	}
	if shortSymbol(s, stringValue) {
		return size
	}
	if braced(s) {
		return size + 2
	}
	total := size + 4 // One decimal digit plus the framing in [nB].
	for n := len(s); n >= 10; n /= 10 {
		total++
	}
	return total
}

func wireSizeBound(v any, depth int) (int, error) {
	if depth > maxDepth {
		return 0, fmt.Errorf("muhjson: nesting exceeds %d", maxDepth)
	}
	switch x := v.(type) {
	case nil:
		return 5, nil
	case bool:
		return len(strconv.FormatBool(x)) + 1, nil
	case string:
		if !utf8.ValidString(x) {
			return 0, fmt.Errorf("muhjson: invalid UTF-8 string")
		}
		return chunkSize(x, true), nil
	case json.Number:
		if !validNumber(string(x)) {
			return 0, fmt.Errorf("muhjson: invalid number %q", x)
		}
		return chunkSize(string(x), false), nil
	case []any:
		if x == nil {
			return 5, nil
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
			return 5, nil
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
			size += chunkSize(key, false) + n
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

func appendChunk(dst []byte, s string, stringValue bool) []byte {
	dst = separate(dst)
	if shortSymbol(s, stringValue) {
		if stringValue {
			dst = append(dst, ':')
		}
		return append(dst, s...)
	}
	if stringValue {
		dst = append(dst, 's')
	}
	if braced(s) {
		dst = append(dst, '{')
		dst = append(dst, s...)
		return append(dst, '}')
	}
	dst = append(dst, '[')
	dst = strconv.AppendInt(dst, int64(len(s)), 10)
	dst = append(dst, 'B', ']')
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
		return appendChunk(dst, "null", false)
	case bool:
		return appendChunk(dst, strconv.FormatBool(x), false)
	case string:
		return appendChunk(dst, x, true)
	case json.Number:
		return appendChunk(dst, string(x), false)
	case []any:
		if x == nil {
			return appendChunk(dst, "null", false)
		}
		dst = append(separate(dst), 'a', '(')
		for _, value := range x {
			dst = appendValue(dst, value)
		}
	case map[string]any:
		if x == nil {
			return appendChunk(dst, "null", false)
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
			dst = appendChunk(dst, key, false)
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
	// Earlier encoders emitted untagged containers. In those documents a
	// one-byte symbol could touch the next opener, e.g. (1()).
	if event.Kind == sx.BeginGroup && event.Sigil == 0 {
		c = sx.NewCursorWithoutSigils(data)
		event, err = c.Next()
		if err != nil {
			return nil, err
		}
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
		if event.Sigil != 0 && event.Sigil != 's' {
			return nil, fmt.Errorf("muhjson: unknown chunk sigil %q", event.Sigil)
		}
		if event.Sigil == 's' || (len(p) > 0 && p[0] == ':') {
			if event.Sigil == 0 {
				p = p[1:]
			}
			if !utf8.Valid(p) {
				return nil, fmt.Errorf("muhjson: invalid UTF-8 string")
			}
			return string(p), nil
		}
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
	groupSigil := event.Sigil
	switch groupSigil {
	case 'o':
		return readObject(c, depth)
	case 'a', 0:
	default:
		return nil, fmt.Errorf("muhjson: unknown group sigil %q", groupSigil)
	}
	event, err := c.Next()
	if err != nil {
		return nil, err
	}
	if groupSigil == 0 && event.Kind == sx.Chunk && event.Sigil == 0 && len(event.Bytes) == 0 {
		return readObject(c, depth)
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
		if key.Kind != sx.Chunk || key.Sigil != 0 || !utf8.Valid(key.Bytes) {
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
