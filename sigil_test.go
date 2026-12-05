package muhsexpr_test

import (
	"io"
	"strings"
	"testing"

	sx "github.com/UberDever/muh-sexpr"
)

func TestSigilEvents(t *testing.T) {
	c := sx.NewCursor([]byte("g(k{fox}![3B])#}s[END]a bEND bob() x ())"))
	for _, want := range []struct {
		kind  sx.EventKind
		sigil byte
		text  string
	}{
		{sx.BeginGroup, 'g', ""},
		{sx.Chunk, 'k', "fox"},
		{sx.Chunk, '!', ")#}"},
		{sx.Chunk, 's', "a b"},
		{sx.Chunk, 0, "bob"},
		{sx.BeginGroup, 0, ""},
		{sx.EndGroup, 0, ""},
		{sx.Chunk, 0, "x"},
		{sx.BeginGroup, 0, ""},
		{sx.EndGroup, 0, ""},
		{sx.EndGroup, 0, ""},
	} {
		got, err := c.Next()
		if err != nil || got.Kind != want.kind || got.Sigil != want.sigil || string(got.Bytes) != want.text {
			t.Fatalf("Next() = %+v, %v; want %+v", got, err, want)
		}
	}
	if _, err := c.Next(); err != io.EOF {
		t.Fatalf("end of document: %v", err)
	}
}

func TestSigilOnSizedElement(t *testing.T) {
	for _, src := range []string{"g[10E][6E](k{x})", "[11E]g[6E](k{x})", "[11E][7E]g(k{x})", "g[11E]#ok\n(k{x}) "} {
		e, err := sx.Unmarshal(strings.NewReader(src))
		if err != nil {
			t.Fatalf("%q: %v", src, err)
		}
		kids := e.Children()
		if e.Kind() != sx.ElementKindGroup || e.Sigil() != 'g' || len(kids) != 1 || kids[0].Sigil() != 'k' || string(kids[0].Bytes()) != "x" {
			t.Fatalf("%q: %+v", src, e)
		}
	}
	for _, src := range []string{"a[3E]b()", "a[7E][3E]a()", "a[3E]foo", "a[1E]k{}", "a[1E] ", "a[3E](x"} {
		if _, err := sx.Parse([]byte(src)); err == nil {
			t.Errorf("accepted %q", src)
		}
	}
}

func TestSigilAlphabet(t *testing.T) {
	for i := 0; i < 256; i++ {
		b := byte(i)
		if strings.IndexByte("()[]{}# \t\n\v\f\r", b) >= 0 {
			continue // These bytes already have structural meaning.
		}
		doc, err := sx.Parse([]byte{b, '{', '}'})
		if err != nil {
			t.Fatalf("prefix %02x: %v", b, err)
		}
		if b >= '!' && b <= '~' {
			if len(doc) != 1 || doc[0].Sigil() != b {
				t.Fatalf("prefix %02x: expected tagged chunk, got %+v", b, doc)
			}
		} else if len(doc) != 2 || doc[0].Sigil() != 0 || string(doc[0].Bytes()) != string([]byte{b}) || doc[1].Sigil() != 0 {
			t.Fatalf("prefix %02x: expected symbol and untagged chunk, got %+v", b, doc)
		}
	}
}

func TestSkipTaggedSized(t *testing.T) {
	// Skipping trusts even malformed contents. Probing a tagged byte chunk
	// must leave both its header and sigil for the next call.
	c := sx.NewCursor([]byte("x[2E]]}y[1B]z"))
	if ok, err := c.SkipSized(); !ok || err != nil {
		t.Fatalf("SkipSized() = %v, %v", ok, err)
	}
	if ok, err := c.SkipSized(); ok || err != nil {
		t.Fatalf("SkipSized() on byte chunk = %v, %v", ok, err)
	}
	if got, err := c.Next(); err != nil || got.Kind != sx.Chunk || got.Sigil != 'y' || string(got.Bytes) != "z" {
		t.Fatalf("next sibling = %+v, %v", got, err)
	}
}
