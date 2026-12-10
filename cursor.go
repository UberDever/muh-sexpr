package muhsexpr

import (
	"bytes"
	"fmt"
	"io"
	"strconv"

	"github.com/UberDever/muh-sexpr/internal/syntax"
)

// EventKind identifies a group boundary or a chunk.
type EventKind int

const (
	BeginGroup EventKind = iota
	EndGroup
	Chunk
)

// Event is one cursor step. Bytes holds the borrowed payload for a Chunk.
// Sigil is the optional tag on a BeginGroup or Chunk. It is zero on untagged
// elements and EndGroup events. IsSymbol reports whether a Chunk used symbol spelling.
type Event struct {
	Kind     EventKind
	Sigil    byte
	IsSymbol bool
	Bytes    []byte
}

// Subparser returns an independent cursor over the borrowed chunk bytes, or nil for a group boundary.
func (e Event) Subparser() *Cursor {
	if e.Kind != Chunk {
		return nil
	}
	return NewCursor(e.Bytes)
}

// Cursor walks nested elements in document order.
type Cursor struct {
	src               []byte
	pos, limit, depth int
	err               error
}

// NewCursor traverses src without copying its payloads.
func NewCursor(src []byte) *Cursor { return &Cursor{src: src, limit: len(src)} }

func (c *Cursor) fail(offset int, msg string) error {
	c.err = fmt.Errorf("muh-sexpr at byte %d: %s", offset, msg)
	return c.err
}
func (c *Cursor) chunk(start, end int, sigil byte) Event {
	return Event{Kind: Chunk, Sigil: sigil, Bytes: c.src[start:end:end]}
}

// ready skips inter-element trivia.
func (c *Cursor) ready() error {
	if c.err != nil {
		return c.err
	}
	for {
		if c.pos == c.limit {
			if c.depth != 0 {
				return c.fail(c.limit, "unclosed group")
			}
			return io.EOF
		}

		b := c.src[c.pos]
		if syntax.Space(b) {
			c.pos++
			continue
		}
		if b == '#' {
			for c.pos < c.limit && c.src[c.pos] != '\n' {
				c.pos++
			}
			continue
		}
		return nil
	}
}

func (c *Cursor) header(pos int) (kind byte, start, end int, err error) {
	tail := c.src[pos+1 : c.limit]
	i := bytes.IndexByte(tail, ']')
	if i < 0 {
		return 0, 0, 0, c.fail(c.limit, "unclosed header")
	}
	if i == 0 {
		return 0, 0, 0, c.fail(pos+1, "empty header")
	}
	header := tail[:i]
	numeric := i > 1 && header[i-1] == 'B'
	for j, b := range header {
		if syntax.Space(b) {
			return 0, 0, 0, c.fail(pos+1+j, "whitespace in header")
		}
		if j < i-1 && (b < '0' || b > '9') {
			numeric = false
		}
	}
	start = pos + i + 2
	if !numeric {
		return 0, start, 0, nil
	}
	n, err := strconv.ParseUint(string(header[:i-1]), 10, 64)
	if err != nil || n > uint64(c.limit-start) {
		return 0, 0, 0, c.fail(c.limit, "size exceeds available bytes")
	}
	return header[i-1], start, start + int(n), nil
}

// Next returns the next event, or io.EOF at document end.
func (c *Cursor) Next() (Event, error) {
	var sigil byte
	if err := c.ready(); err != nil {
		return Event{}, err
	}
dispatch:
	switch b := c.src[c.pos]; b {
	case '(':
		c.pos++
		c.depth++
		return Event{Kind: BeginGroup, Sigil: sigil}, nil
	case ')':
		if c.depth == 0 {
			return Event{}, c.fail(c.pos, "unexpected closing parenthesis")
		}
		c.pos++
		c.depth--
		return Event{Kind: EndGroup}, nil
	case '{':
		c.pos++
		start := c.pos
		depth := 1
		for c.pos < c.limit {
			b := c.src[c.pos]
			c.pos++
			switch b {
			case '{':
				depth++
			case '}':
				depth--
				if depth == 0 {
					return c.chunk(start, c.pos-1, sigil), nil
				}
			}
		}
		return Event{}, c.fail(c.limit, "unclosed brace")
	case '[':
		kind, start, end, err := c.header(c.pos)
		if err != nil {
			return Event{}, err
		}
		if kind == 'B' {
			c.pos = end
			return c.chunk(start, end, sigil), nil
		}
		sentinel := c.src[c.pos+1 : start-1]
		n := bytes.Index(c.src[start:c.limit], sentinel)
		if n < 0 {
			return Event{}, c.fail(c.limit, "missing closing sentinel")
		}
		c.pos = start + n + len(sentinel)
		return c.chunk(start, start+n, sigil), nil
	default:
		if syntax.SigilByte(b) && c.limit-c.pos >= 2 {
			switch c.src[c.pos+1] {
			case '(', '[', '{':
				sigil = b
				c.pos++
				goto dispatch
			}
		}
		start := c.pos
		for c.pos < c.limit && syntax.SymbolByte(c.src[c.pos]) {
			c.pos++
		}
		if c.pos == start {
			return Event{}, c.fail(c.pos, "unexpected byte between elements")
		}
		return Event{Kind: Chunk, IsSymbol: true, Bytes: c.src[start:c.pos:c.pos]}, nil
	}
}
