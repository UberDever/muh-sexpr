package muhsexpr_test

import (
	"bytes"
	"fmt"
	"io"
	"strings"
	"testing"

	sx "github.com/UberDever/muh-sexpr"
)

func TestCodec(t *testing.T) {
	input := []byte("# lead\r\n([6E]{a{b}} [5B]x)#{} [9x]END9x) {}")
	doc, err := sx.Parse(input)
	if err != nil {
		t.Fatal(err)
	}
	if len(doc) != 2 || doc[0].Kind() != sx.ElementKindGroup || doc[1].Kind() != sx.ElementKindChunk {
		t.Fatal(doc)
	}
	children := doc[0].Children()
	if len(children) != 3 {
		t.Fatal(children)
	}
	for i, want := range []string{"a{b}", "x)#{}", "END"} {
		if string(children[i].Bytes()) != want {
			t.Fatal(i, children[i])
		}
	}
	input[bytes.Index(input, []byte("a{b}"))] = 'z'
	if string(children[0].Bytes()) != "z{b}" {
		t.Fatal("payload was copied")
	}
	var out bytes.Buffer
	enc := sx.NewEncoder(&out)
	for _, err := range []error{enc.BeginGroup(), enc.Chunk(children[1].Bytes()), enc.EndGroup(), enc.Finish()} {
		if err != nil {
			t.Fatal(err)
		}
	}
	if out.String() != "([5B]x)#{})" {
		t.Fatal(out.String())
	}
	for _, bad := range []string{"(", ")", "{", "[]", "[a b]", "[3B]ab", "[EOF]x", "[1E](", "([1E]))", "[2E]{x}", "[9999999999999999999999999B]", "x]", "x}"} {
		if _, err := sx.Parse([]byte(bad)); err == nil {
			t.Errorf("accepted %q", bad)
		}
	}
	for _, sentinel := range []string{"終", "\xff"} {
		doc, err := sx.Parse([]byte("[" + sentinel + "]data" + sentinel))
		if err != nil || len(doc) != 1 || string(doc[0].Bytes()) != "data" {
			t.Fatalf("sentinel %q: doc=%v err=%v", sentinel, doc, err)
		}
	}
	for input, offset := range map[string]int{"[a b]": 2, ")": 0, "[3B]a": 5, "[abc": 4, "[]": 1} {
		_, err := sx.Parse([]byte(input))
		if err == nil || !strings.Contains(err.Error(), fmt.Sprintf("at byte %d:", offset)) {
			t.Errorf("%q: want error at %d, got %v", input, offset, err)
		}
	}
	c := sx.NewCursor(nil)
	if _, err := c.Next(); err != io.EOF {
		t.Fatal(err)
	}
}

func TestSymbols(t *testing.T) {
	const binary = "\x00\x10\x7f\xff"
	input := []byte("(hp 0042# comment\n" + binary + "{fox}a/b[3E]abcdef)")
	doc, err := sx.Parse(input)
	if err != nil {
		t.Fatal(err)
	}
	children := doc[0].Children()
	want := []string{"hp", "0042", binary, "fox", "a/b", "abc", "def"}
	if len(children) != len(want) {
		t.Fatalf("got %d children, want %d", len(children), len(want))
	}
	for i, child := range children {
		if child.Kind() != sx.ElementKindChunk || string(child.Bytes()) != want[i] {
			t.Errorf("child %d: got %v, want chunk %q", i, child, want[i])
		}
	}
}
