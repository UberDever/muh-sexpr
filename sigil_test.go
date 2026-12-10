package muhsexpr_test

import (
	"io"
	"strings"
	"testing"

	sx "github.com/UberDever/muh-sexpr"
)

func TestSigilEvents(t *testing.T) {
	c := sx.NewCursor([]byte("g(k[3B]fox![3B])#}s[END]a bEND bob() x ())"))
	for _, want := range []struct {
		kind   sx.EventKind
		sigil  byte
		text   string
		symbol bool
	}{
		{sx.BeginGroup, 'g', "", false},
		{sx.Chunk, 'k', "fox", false},
		{sx.Chunk, '!', ")#}", false},
		{sx.Chunk, 's', "a b", false},
		{sx.Chunk, 0, "bob", true},
		{sx.BeginGroup, 0, "", false},
		{sx.EndGroup, 0, "", false},
		{sx.Chunk, 0, "x", true},
		{sx.BeginGroup, 0, "", false},
		{sx.EndGroup, 0, "", false},
		{sx.EndGroup, 0, "", false},
	} {
		got, err := c.Next()
		if err != nil || got.Kind != want.kind || got.Sigil != want.sigil || got.IsSymbol != want.symbol || string(got.Bytes) != want.text {
			t.Fatalf("Next() = %+v, %v; want %+v", got, err, want)
		}
	}
	if _, err := c.Next(); err != io.EOF {
		t.Fatalf("end of document: %v", err)
	}
}

func TestSigilAlphabet(t *testing.T) {
	for i := 0; i < 256; i++ {
		b := byte(i)
		if strings.IndexByte("()[]{}# \t\n\v\f\r", b) >= 0 {
			continue // These bytes already have structural meaning.
		}
		doc, err := sx.Parse([]byte{b, '[', '0', 'B', ']'})
		if err != nil {
			t.Fatalf("prefix %02x: %v", b, err)
		}
		if b >= '!' && b <= '~' && b != '{' && b != '}' {
			if len(doc) != 1 || doc[0].Sigil() != b {
				t.Fatalf("prefix %02x: expected tagged chunk, got %+v", b, doc)
			}
		} else if len(doc) != 2 || doc[0].Sigil() != 0 || !doc[0].IsSymbol() || string(doc[0].Bytes()) != string([]byte{b}) || doc[1].Sigil() != 0 {
			t.Fatalf("prefix %02x: expected symbol and untagged chunk, got %+v", b, doc)
		}
	}
}
