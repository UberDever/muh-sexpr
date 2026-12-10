package muhsexpr_test

import (
	sx "github.com/UberDever/muh-sexpr"
	"io"
	"testing"
)

func TestSubparser(t *testing.T) {
	for _, wire := range []string{"name", "s{name}", "[4]name", "[004]name", "[3E]name3E"} {
		data := []byte(wire + " ()")
		parent := sx.NewCursor(data)
		ev, err := parent.Next()
		if err != nil {
			t.Fatal(err)
		}
		doc, err := sx.Parse(data)
		if err != nil {
			t.Fatal(err)
		}
		for _, c := range []*sx.Cursor{ev.Subparser(), doc[0].Subparser()} {
			got, err := c.Next()
			if err != nil || !got.IsSymbol || string(got.Bytes) != "name" || &got.Bytes[0] != &ev.Bytes[0] {
				t.Fatal(got, err)
			}
			if _, err = c.Next(); err != io.EOF {
				t.Fatal(err)
			}
		}
		g, err := parent.Next()
		if err != nil || g.Kind != sx.BeginGroup || g.Subparser() != nil || doc[1].Subparser() != nil {
			t.Fatal(g, err)
		}
	}
	for _, tc := range []struct {
		wire   string
		events int
		valid  bool
	}{{"{}", 0, true}, {"{a b}", 2, true}, {"[1]()", 1, false}} {
		c := sx.NewCursor([]byte(tc.wire))
		ev, err := c.Next()
		if err != nil {
			t.Fatal(err)
		}
		sub := ev.Subparser()
		for range tc.events {
			if _, err = sub.Next(); err != nil {
				t.Fatal(err)
			}
		}
		if _, err = sub.Next(); err == nil || (err == io.EOF) != tc.valid {
			t.Fatal(tc, err)
		}
	}
}

func TestNestedSubparser(t *testing.T) {
	parent := sx.NewCursor([]byte("r[8]s[3](x)z tail"))
	next := func(c *sx.Cursor) sx.Event {
		t.Helper()
		ev, err := c.Next()
		if err != nil {
			t.Fatal(err)
		}
		return ev
	}
	outer := next(parent)
	middle := outer.Subparser()
	inner := next(middle)
	leaf := inner.Subparser()
	if outer.Sigil != 'r' || inner.Sigil != 's' || string(next(parent).Bytes) != "tail" || string(next(middle).Bytes) != "z" {
		t.Fatal("incorrect sigil or sibling")
	}
	if next(leaf).Kind != sx.BeginGroup || string(next(leaf).Bytes) != "x" || next(leaf).Kind != sx.EndGroup {
		t.Fatal("incorrect nested group")
	}
	for _, c := range []*sx.Cursor{leaf, middle, parent} {
		if _, err := c.Next(); err != io.EOF {
			t.Fatal(err)
		}
	}
}
