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
// elements and EndGroup events.
type Event struct {
	Kind  EventKind
	Sigil byte
	Bytes []byte
}
type boundary struct {
	limit, depth int
	seen         bool
}

// Cursor walks nested elements in document order.
type Cursor struct {
	src               []byte
	pos, limit, depth int
	bounds            []boundary
	withoutSigils     bool
	err               error
}

// NewCursor traverses src without copying its payloads.
func NewCursor(src []byte) *Cursor { return &Cursor{src: src, limit: len(src)} }

// NewCursorWithoutSigils reads documents written before sigils were introduced.
// For example, k{} yields the symbol k followed by an empty chunk.
func NewCursorWithoutSigils(src []byte) *Cursor {
	return &Cursor{src: src, limit: len(src), withoutSigils: true}
}

func (c *Cursor) fail(offset int, msg string) error {
	c.err = fmt.Errorf("muh-sexpr at byte %d: %s", offset, msg)
	return c.err
}
func (c *Cursor) chunk(start, end int, sigil byte) Event {
	return Event{Kind: Chunk, Sigil: sigil, Bytes: c.src[start:end:end]}
}

// sigilAtStart only looks ahead within the current sized span.
func (c *Cursor) sigilAtStart() byte {
	if !c.withoutSigils && c.limit-c.pos >= 2 {
		switch c.src[c.pos+1] {
		case '(', '{', '[':
			if b := c.src[c.pos]; syntax.SigilByte(b) {
				return b
			}
		}
	}
	return 0
}

// ready skips inter-element trivia and checks completed sized spans.
func (c *Cursor) ready() error {
	if c.err != nil {
		return c.err
	}
	for {
		if c.pos == c.limit {
			if len(c.bounds) == 0 {
				if c.depth != 0 {
					return c.fail(c.limit, "unclosed group")
				}
				return io.EOF
			}
			last := c.bounds[len(c.bounds)-1]
			if c.depth != last.depth {
				return c.fail(c.limit, "group crosses sized element boundary")
			}
			if !last.seen {
				return c.fail(c.limit, "empty sized element")
			}
			c.limit = last.limit
			c.bounds = c.bounds[:len(c.bounds)-1]
			continue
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
		if len(c.bounds) > 0 {
			last := &c.bounds[len(c.bounds)-1]
			if c.depth == last.depth && last.seen {
				return c.fail(c.pos, "extra element in sized span")
			}
		}
		return nil
	}
}

func (c *Cursor) markElement() {
	if len(c.bounds) > 0 {
		last := &c.bounds[len(c.bounds)-1]
		if c.depth == last.depth {
			last.seen = true
		}
	}
}

// header examines a bracket header without advancing the cursor. For B and E
// it also checks the declared length against the enclosing span.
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
	numeric := i > 1 && (header[i-1] == 'B' || header[i-1] == 'E')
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
	if header[i-1] == 'E' && n == 0 {
		return 0, 0, 0, c.fail(start, "empty sized element")
	}
	return header[i-1], start, start + int(n), nil
}

// SkipSized skips the next [nE] element using its declared length. It checks
// the header and bounds but trusts the skipped contents. It returns false for
// other elements and group ends, leaving them for Next, and io.EOF at document end.
func (c *Cursor) SkipSized() (bool, error) {
	if err := c.ready(); err != nil {
		return false, err
	}
	pos := c.pos
	if c.sigilAtStart() != 0 {
		pos++
	}
	if c.src[pos] != '[' {
		return false, nil
	}
	kind, _, end, err := c.header(pos)
	if err != nil || kind != 'E' {
		return false, err
	}
	c.markElement()
	c.pos = end
	return true, nil
}

// Next enters sized elements transparently and returns io.EOF at document end.
func (c *Cursor) Next() (Event, error) {
	var sigil byte
	for {
		if err := c.ready(); err != nil {
			return Event{}, err
		}
		c.markElement()
		if tag := c.sigilAtStart(); tag != 0 {
			if sigil != 0 {
				return Event{}, c.fail(c.pos, "multiple sigils on one element")
			}
			sigil = tag
			c.pos++
		}
		switch c.src[c.pos] {
		case '(':
			c.pos++
			c.depth++
			return Event{Kind: BeginGroup, Sigil: sigil}, nil
		case ')':
			if c.depth == 0 || (len(c.bounds) > 0 && c.depth == c.bounds[len(c.bounds)-1].depth) {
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
			switch kind {
			case 'B':
				c.pos = end
				return c.chunk(start, end, sigil), nil
			case 'E':
				c.bounds = append(c.bounds, boundary{limit: c.limit, depth: c.depth})
				c.pos = start
				c.limit = end
				continue
			}
			sentinel := c.src[c.pos+1 : start-1]
			n := bytes.Index(c.src[start:c.limit], sentinel)
			if n < 0 {
				return Event{}, c.fail(c.limit, "missing closing sentinel")
			}
			c.pos = start + n + len(sentinel)
			return c.chunk(start, start+n, sigil), nil
		default:
			if sigil != 0 {
				return Event{}, c.fail(c.pos, "expected a group or chunk after sigil")
			}
			start := c.pos
			for c.pos < c.limit && syntax.SymbolByte(c.src[c.pos]) {
				c.pos++
			}
			if c.pos == start {
				return Event{}, c.fail(c.pos, "unexpected byte between elements")
			}
			return c.chunk(start, c.pos, 0), nil
		}
	}
}
