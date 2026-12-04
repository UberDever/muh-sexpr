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
	enc.BeginGroup()
	enc.Chunk([]byte("count"))
	enc.Chunk([]byte("42"))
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
		if event.Kind == muhsexpr.Chunk {
			fmt.Println(string(event.Bytes))
		}
	}
	// Output:
	// count
	// 42
}
