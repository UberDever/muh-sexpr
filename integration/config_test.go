//go:build integration

package integration_test

import (
	"bufio"
	"bytes"
	_ "embed"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"

	sx "github.com/UberDever/muh-sexpr"
)

//go:embed testdata/gateway.conf
var routeTemplate string

func TestLargeTextConfig(t *testing.T) {
	const routes = 65536
	// Split around the route ID so the generated file stays human-readable.
	before, after, ok := strings.Cut(routeTemplate, "api-000000")
	if !ok {
		t.Fatal("missing route ID in fixture")
	}
	path := filepath.Join(t.TempDir(), "gateway.conf")
	file, err := os.Create(path)
	if err != nil {
		t.Fatal(err)
	}
	defer file.Close()
	out := bufio.NewWriter(file)
	for i := 0; i < routes; i++ {
		if _, err := fmt.Fprintf(out, "%sapi-%06d%s", before, i, after); err != nil {
			t.Fatal(err)
		}
	}
	if err := out.Flush(); err != nil {
		t.Fatal(err)
	}
	if err := file.Close(); err != nil {
		t.Fatal(err)
	}
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	if len(data) != routes*len(routeTemplate) {
		t.Fatalf("unexpected file size %d", len(data))
	}
	cur := sx.NewCursor(data)
	expect := func(kind sx.EventKind, value []byte) {
		t.Helper()
		event, err := cur.Next()
		if err != nil || event.Kind != kind || !bytes.Equal(event.Bytes, value) {
			t.Fatalf("want (%v, %q), got (%v, %q), err=%v", kind, value, event.Kind, event.Bytes, err)
		}
	}
	// Keep the oracle independent of the sentinel spelling and parser.
	upstream := []byte(`# Zürich edge pool — primary and fallback
upstream api {
    server 10.1.0.4:9000 weight=3;
    server 10.1.0.5:9000 backup;

    # Preserve the literal header value, including spaces.
    header X-Route-Label " API (β) [primary] ";
}
`)
	for i := 0; i < routes; i++ {
		expect(sx.BeginGroup, nil)
		expect(sx.Chunk, []byte("route"))
		expect(sx.Chunk, []byte(fmt.Sprintf("api-%06d", i)))
		expect(sx.BeginGroup, nil)
		expect(sx.Chunk, []byte("listen"))
		expect(sx.Chunk, []byte("127.0.0.1:8080"))
		expect(sx.EndGroup, nil)
		expect(sx.BeginGroup, nil)
		expect(sx.Chunk, []byte("upstream"))
		expect(sx.Chunk, upstream)
		expect(sx.EndGroup, nil)
		expect(sx.EndGroup, nil)
	}
	if _, err := cur.Next(); err != io.EOF {
		t.Fatalf("after last route: %v", err)
	}
	t.Logf("verified %.1f MiB of verbatim configuration", float64(len(data))/(1<<20))
}
