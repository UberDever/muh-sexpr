package muhsexpr_test

import (
	"bytes"
	"fmt"
	"io"

	"github.com/UberDever/muh-sexpr"
)

func Example() {
	var buf bytes.Buffer
	enc := muhsexpr.NewEncoder(&buf)
	enc.BeginGroupWithSigil('r')
	enc.ChunkWithSigil('n', []byte("42"))
	enc.EndGroup()
	if err := enc.Finish(); err != nil {
		panic(err)
	}

	cur := muhsexpr.NewCursor(buf.Bytes())
	for {
		event, err := cur.Next()
		if err == io.EOF {
			break
		}
		if err != nil {
			panic(err)
		}
		switch event.Kind {
		case muhsexpr.BeginGroup:
			fmt.Printf("group %c\n", event.Sigil)
		case muhsexpr.Chunk:
			fmt.Printf("chunk %c = %s\n", event.Sigil, event.Bytes)
		}
	}
	// Output:
	// group r
	// chunk n = 42
}
