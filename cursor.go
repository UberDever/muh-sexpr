package muhsexpr

import (
	"bytes"
	"fmt"
	"io"
	"strconv"
)

// EventKind identifies a group boundary or a chunk.
type EventKind int

const (
	BeginGroup EventKind = iota
	EndGroup
	Chunk
)

// Event is one cursor step. Bytes holds the borrowed payload for a Chunk.
type Event struct {
	Kind  EventKind
	Bytes []byte
}
type boundary struct{ limit, depth int }

// Cursor walks nested elements in document order.
type Cursor struct {
	src               []byte
	pos, limit, depth int
	bounds            []boundary
	err               error
}

// NewCursor traverses src without copying its payloads.
func NewCursor(src []byte) *Cursor { return &Cursor{src: src, limit: len(src)} }
func space(b byte) bool            { return b == ' ' || (b >= '\t' && b <= '\r') }
func (c *Cursor) fail(offset int, msg string) (Event, error) {
	c.err = fmt.Errorf("muh-sexpr at byte %d: %s", offset, msg)
	return Event{}, c.err
}
func (c *Cursor) chunk(start, end int) Event { return Event{Chunk, c.src[start:end:end]} }

// Next returns io.EOF after the last complete element. Sized documents are transparent.
func (c *Cursor) Next() (Event, error) {
	if c.err != nil {
		return Event{}, c.err
	}
	for {
		if c.pos == c.limit {
			if len(c.bounds) == 0 {
				if c.depth != 0 {
					return c.fail(c.limit, "unclosed group")
				}
				return Event{}, io.EOF
			}
			last := c.bounds[len(c.bounds)-1]
			if c.depth != last.depth {
				return c.fail(c.limit, "group crosses sized document boundary")
			}
			c.limit = last.limit
			c.bounds = c.bounds[:len(c.bounds)-1]
			continue
		}
		b := c.src[c.pos]
		c.pos++
		switch b {
		case '#':
			for c.pos < c.limit && c.src[c.pos] != '\n' {
				c.pos++
			}
		case '(':
			c.depth++
			return Event{Kind: BeginGroup}, nil
		case ')':
			if c.depth == 0 || (len(c.bounds) > 0 && c.depth == c.bounds[len(c.bounds)-1].depth) {
				return c.fail(c.pos-1, "unexpected closing parenthesis")
			}
			c.depth--
			return Event{Kind: EndGroup}, nil
		case '{':
			start := c.pos
			depth := 1
			for c.pos < c.limit {
				b = c.src[c.pos]
				c.pos++
				switch b {
				case '{':
					depth++
				case '}':
					depth--
					if depth == 0 {
						return c.chunk(start, c.pos-1), nil
					}
				}
			}
			return c.fail(c.limit, "unclosed brace")
		case '[':
			tail := c.src[c.pos:c.limit]
			i := bytes.IndexByte(tail, ']')
			if i < 0 {
				return c.fail(c.limit, "unclosed header")
			}
			if i == 0 {
				return c.fail(c.pos, "empty header")
			}
			header := tail[:i]
			numeric := len(header) > 1 && (header[i-1] == 'B' || header[i-1] == 'E')
			for j, b := range header {
				if space(b) {
					return c.fail(c.pos+j, "whitespace in header")
				}
				if j < i-1 && (b < '0' || b > '9') {
					numeric = false
				}
			}
			c.pos += i + 1
			if numeric {
				n, err := strconv.ParseUint(string(header[:i-1]), 10, 64)
				if err != nil || n > uint64(c.limit-c.pos) {
					return c.fail(c.limit, "size exceeds available bytes")
				}
				end := c.pos + int(n)
				if header[i-1] == 'B' {
					ev := c.chunk(c.pos, end)
					c.pos = end
					return ev, nil
				}
				c.bounds = append(c.bounds, boundary{c.limit, c.depth})
				c.limit = end
				continue
			}
			n := bytes.Index(c.src[c.pos:c.limit], header)
			if n < 0 {
				return c.fail(c.limit, "missing closing sentinel")
			}
			ev := c.chunk(c.pos, c.pos+n)
			c.pos += n + i
			return ev, nil
		default:
			if !space(b) {
				return c.fail(c.pos-1, "unexpected byte between elements")
			}
		}
	}
}
