package muhsexpr_test

import (
	"bytes"
	"testing"

	sx "github.com/UberDever/muh-sexpr"
)

func TestEncodeSigils(t *testing.T) {
	var out bytes.Buffer
	enc := sx.NewEncoder(&out)
	enc.BeginGroupWithSigil('g')
	enc.ChunkWithSigil('!', []byte("a]b"))
	enc.BeginGroupWithSigil(0)
	enc.ChunkWithSigil(0, nil)
	enc.EndGroup()
	enc.EndGroup()
	if err := enc.Finish(); err != nil {
		t.Fatal(err)
	}
	if got, want := out.String(), "g(![3B]a]b([0B]))"; got != want {
		t.Fatalf("got %q, want %q", got, want)
	}
}

func TestEncoderRejectsInvalidSigil(t *testing.T) {
	for _, sigil := range []byte{' ', '#', ')', '[', '{', '}', 0x7f, 0xff} {
		var out bytes.Buffer
		for _, group := range []bool{false, true} {
			enc := sx.NewEncoder(&out)
			var err error
			if group {
				err = enc.BeginGroupWithSigil(sigil)
			} else {
				err = enc.ChunkWithSigil(sigil, []byte("x"))
			}
			if err == nil || enc.Finish() != err || out.Len() != 0 {
				t.Fatalf("sigil %q, group %t: err %v, output %q", sigil, group, err, out.Bytes())
			}
		}
	}
}
