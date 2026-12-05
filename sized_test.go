package muhsexpr_test

import (
	"io"
	"testing"

	sx "github.com/UberDever/muh-sexpr"
)

func TestSizedElement(t *testing.T) {
	for _, src := range []string{"[0E]", "[3E] #x", "[6E]{a}{b}", "[8E][2E]()()", "[6E][2E]{x}", "([1E]))"} {
		if _, err := sx.Parse([]byte(src)); err == nil {
			t.Errorf("accepted %q", src)
		}
	}
	for _, src := range []string{"[2E]()", "[4E][0B]", "[10E][6B]Hello!", "[6E][2E]()", "[11E] #x\n({a})  "} {
		doc, err := sx.Parse([]byte(src))
		if err != nil || len(doc) != 1 {
			t.Errorf("%q: %#v %v", src, doc, err)
		}
	}
}

func TestSkipSized(t *testing.T) {
	// Skipping trusts the contents, stops at the next sibling, and leaves
	// ordinary elements available to Next.
	c := sx.NewCursor([]byte("# comment\n[3E]]]}[1B]x"))
	for _, want := range []bool{true, false} {
		if got, err := c.SkipSized(); err != nil || got != want {
			t.Fatalf("SkipSized() = %v, %v; want %v", got, err, want)
		}
	}
	if ev, err := c.Next(); err != nil || ev.Kind != sx.Chunk || string(ev.Bytes) != "x" {
		t.Fatalf("next sibling: %v, %v", ev, err)
	}
	if _, err := c.SkipSized(); err != io.EOF {
		t.Fatalf("end of document: %v", err)
	}

	for _, src := range []string{"[0E]", "[3E]x", "[9999999999999999999999E]"} {
		if _, err := sx.NewCursor([]byte(src)).SkipSized(); err == nil {
			t.Errorf("skipped invalid span %q", src)
		}
	}
}

func TestSkipInsideSizedGroup(t *testing.T) {
	c := sx.NewCursor([]byte("[10E]([2E]()){}"))
	if ev, err := c.Next(); err != nil || ev.Kind != sx.BeginGroup {
		t.Fatal(ev, err)
	}
	if skipped, err := c.SkipSized(); err != nil || !skipped {
		t.Fatal(skipped, err)
	}
	if ev, err := c.Next(); err != nil || ev.Kind != sx.EndGroup {
		t.Fatal(ev, err)
	}
	if _, err := c.Next(); err == nil || err == io.EOF {
		t.Fatal("expected an error for the extra element in the enclosing span")
	}
}
