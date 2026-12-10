package muhsexpr

import (
	"fmt"
	"io"
)

// ElementKind identifies a group or a byte chunk.
type ElementKind int

const (
	ElementKindGroup ElementKind = iota
	ElementKindChunk
)

// Element is one node in a parsed document.
type Element struct {
	kind     uint8
	sigil    byte
	symbol   bool
	children []Element
	data     []byte
}

// Kind reports the element type.
func (e Element) Kind() ElementKind { return ElementKind(e.kind) }

// Sigil reports the element's one-byte tag, or zero when absent.
func (e Element) Sigil() byte { return e.sigil }

// IsSymbol reports whether the chunk was written as a symbol.
func (e Element) IsSymbol() bool { return e.symbol }

// Children returns the elements inside a group, in order.
func (e Element) Children() []Element { return e.children }

// Bytes returns the payload of a chunk.
func (e Element) Bytes() []byte { return e.data }

// Parse returns the top-level sequence. Chunk data borrows src.
func Parse(src []byte) ([]Element, error) {
	c := NewCursor(src)
	var root []Element
	lists := []*[]Element{&root}
	for {
		ev, err := c.Next()
		if err == io.EOF {
			return root, nil
		}
		if err != nil {
			return nil, err
		}
		list := lists[len(lists)-1]
		switch ev.Kind {
		case BeginGroup:
			*list = append(*list, Element{kind: uint8(ElementKindGroup), sigil: ev.Sigil})
			lists = append(lists, &(*list)[len(*list)-1].children)
		case EndGroup:
			lists = lists[:len(lists)-1]
		case Chunk:
			*list = append(*list, Element{kind: uint8(ElementKindChunk), sigil: ev.Sigil, symbol: ev.IsSymbol, data: ev.Bytes})
		}
	}
}

// Unmarshal reads r to EOF and requires exactly one top-level element.
func Unmarshal(r io.ByteReader) (Element, error) {
	data, err := readDocument(r)
	if err != nil {
		return Element{}, err
	}
	doc, err := Parse(data)
	if err != nil {
		return Element{}, err
	}
	if len(doc) != 1 {
		return Element{}, fmt.Errorf("expected one element, got %d", len(doc))
	}
	return doc[0], nil
}

func readDocument(r io.ByteReader) ([]byte, error) {
	if reader, ok := r.(io.Reader); ok {
		return io.ReadAll(reader)
	}
	var data []byte
	for {
		b, err := r.ReadByte()
		if err == io.EOF {
			break
		}
		if err != nil {
			return nil, err
		}
		data = append(data, b)
	}
	return data, nil
}

// Subparser returns an independent cursor over the borrowed chunk bytes, or nil for a group.
func (e Element) Subparser() *Cursor {
	if e.Kind() != ElementKindChunk {
		return nil
	}
	return NewCursor(e.data)
}
