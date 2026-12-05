package muhsexpr

import (
	"errors"
	"io"
	"strconv"

	"github.com/UberDever/muh-sexpr/internal/syntax"
)

// Encoder emits canonical sized chunks directly to w. Buffer w for small fields.
type Encoder struct {
	w      io.Writer
	depth  int
	err    error
	header [32]byte
}

// NewEncoder returns an encoder that writes to w.
func NewEncoder(w io.Writer) *Encoder { return &Encoder{w: w} }
func (e *Encoder) write(p []byte) error {
	if e.err == nil {
		var n int
		n, e.err = e.w.Write(p)
		if e.err == nil && n != len(p) {
			e.err = io.ErrShortWrite
		}
	}
	return e.err
}

// prefix prepares the optional sigil and opener in the encoder's header buffer.
func (e *Encoder) prefix(sigil, opener byte) []byte {
	h := e.header[:0]
	if sigil != 0 {
		if !syntax.SigilByte(sigil) && e.err == nil {
			e.err = errors.New("invalid sigil")
		}
		h = append(h, sigil)
	}
	return append(h, opener)
}

// BeginGroup opens an untagged group.
func (e *Encoder) BeginGroup() error {
	return e.BeginGroupWithSigil(0)
}

// BeginGroupWithSigil opens a group carrying sigil. Zero opens an untagged group.
func (e *Encoder) BeginGroupWithSigil(sigil byte) error {
	if err := e.write(e.prefix(sigil, '(')); err != nil {
		return err
	}
	e.depth++
	return nil
}

// EndGroup closes the innermost open group.
func (e *Encoder) EndGroup() error {
	if e.depth == 0 && e.err == nil {
		e.err = errors.New("unexpected end of group")
	}
	if e.err != nil {
		return e.err
	}
	e.depth--
	e.header[0] = ')'
	return e.write(e.header[:1])
}

// Chunk writes data with a byte-length header.
func (e *Encoder) Chunk(data []byte) error {
	return e.ChunkWithSigil(0, data)
}

// ChunkWithSigil writes a sized chunk carrying sigil. Zero writes an untagged chunk.
func (e *Encoder) ChunkWithSigil(sigil byte, data []byte) error {
	h := e.prefix(sigil, '[')
	h = strconv.AppendInt(h, int64(len(data)), 10)
	h = append(h, 'B', ']')
	if err := e.write(h); err != nil {
		return err
	}
	return e.write(data)
}

// Finish checks for write errors and unclosed groups. The caller owns flushing.
func (e *Encoder) Finish() error {
	if e.err != nil {
		return e.err
	}
	if e.depth != 0 {
		return errors.New("unclosed group")
	}
	return nil
}
