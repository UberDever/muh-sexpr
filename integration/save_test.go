//go:build integration

package integration_test

import (
	"bytes"
	"crypto/sha256"
	"encoding/binary"
	"fmt"
	"io"
	"math/rand"
	"strconv"
	"testing"

	sx "github.com/UberDever/muh-sexpr"
)

const (
	levels = 380
	assets = 4
	actors = 64
)

// Group sigils identify records in the campaign layout.
const (
	campaignGroup  = 'c'
	inventoryGroup = 'i'
	namesGroup     = 'n'
	levelGroup     = 'l'
	actorsGroup    = 'a'
	eventsGroup    = 'e'
	tileGroup      = 't'
	atlasGroup     = 'x'
)

var names = [...]string{"Márta", "灰の騎士", "Крот", "Écho"}

// In-memory game state. Each tile already occupies four little-endian bytes.
type actor struct{ id, name, x, y, hp uint16 }
type campaign struct {
	blobs     [][]byte
	residents [levels][actors]actor
}

func makeCampaign() *campaign {
	game := &campaign{blobs: make([][]byte, levels+assets)}
	rng := rand.New(rand.NewSource(1729))
	for i := range game.blobs {
		raw := make([]byte, 1<<20)
		game.blobs[i] = raw
		if i >= levels {
			rng.Read(raw)
			continue
		}
		for j := 0; j < len(raw); j += 4 {
			binary.LittleEndian.PutUint32(raw[j:], rng.Uint32()&0x01ff3fff)
		}
		for id := 0; id < actors; id++ {
			game.residents[i][id] = actor{uint16(id), uint16(id % len(names)), uint16((id*71 + i) % 512), uint16(id * 19 % 512), uint16(10 + id)}
		}
	}
	return game
}

func encodeCampaign(out io.Writer, game *campaign) error {
	enc := sx.NewEncoder(out)
	begin := func(tag byte) { enc.BeginGroupWithSigil(tag) }
	end := func() { enc.EndGroup() }
	var writeErr error
	// A trailing space separates a symbol from the next symbol or tagged element.
	field := func(s string) {
		if writeErr == nil {
			_, writeErr = io.WriteString(out, s)
		}
		if writeErr == nil {
			_, writeErr = io.WriteString(out, " ")
		}
	}
	number := func(n int) { field(strconv.Itoa(n)) }
	var packed [actors * 10]byte
	begin(campaignGroup)
	number(4)
	enc.Chunk([]byte("The Lantern Below"))
	number(1729)
	number(804031)
	begin(inventoryGroup)
	enc.Chunk([]byte("silver key"))
	number(2)
	field("torch")
	number(7)
	end()
	begin(namesGroup)
	for _, name := range names {
		field(name)
	}
	end()
	for level := 0; level < levels; level++ {
		begin(levelGroup)
		number(level)
		enc.Chunk(fmt.Appendf(nil, "洞窟 %d", level))
		begin(actorsGroup)
		packActors(packed[:], game.residents[level][:])
		enc.Chunk(packed[:])
		end()
		begin(eventsGroup)
		field("door.opens")
		number(804032 + level)
		number(level % actors)
		end()
		begin(tileGroup)
		number(512)
		number(512)
		enc.Chunk(game.blobs[level])
		end()
		end()
	}
	for id := 0; id < assets; id++ {
		begin(atlasGroup)
		number(id)
		number(512)
		number(512)
		enc.Chunk(game.blobs[levels+id])
		end()
	}
	end()
	if writeErr != nil {
		return writeErr
	}
	return enc.Finish()
}

func packActors(packed []byte, residents []actor) {
	for i, a := range residents {
		record := packed[i*10:]
		binary.LittleEndian.PutUint16(record, a.id)
		binary.LittleEndian.PutUint16(record[2:], a.name)
		binary.LittleEndian.PutUint16(record[4:], a.x)
		binary.LittleEndian.PutUint16(record[6:], a.y)
		binary.LittleEndian.PutUint16(record[8:], a.hp)
	}
}

func TestCampaignRoundTrip(t *testing.T) {
	game := makeCampaign()
	var hashes [levels + assets][sha256.Size]byte
	for i, p := range game.blobs {
		hashes[i] = sha256.Sum256(p)
	}
	check := func(err error) {
		t.Helper()
		if err != nil {
			t.Fatal(err)
		}
	}
	var wire bytes.Buffer
	wire.Grow((levels + assets + 1) << 20)
	check(encodeCampaign(&wire, game))
	data := wire.Bytes()
	if len(data) < 384<<20 || len(data) > 385<<20 {
		t.Fatalf("unexpected size %d", len(data))
	}
	cur := sx.NewCursor(data)
	next := func(kind sx.EventKind) sx.Event {
		t.Helper()
		ev, err := cur.Next()
		check(err)
		if ev.Kind != kind {
			t.Fatalf("expected event %v, got %v", kind, ev.Kind)
		}
		return ev
	}
	open := func(tag byte) {
		t.Helper()
		if got := next(sx.BeginGroup).Sigil; got != tag {
			t.Fatalf("want group %q, got %q", tag, got)
		}
	}
	closeGroup := func() { next(sx.EndGroup) }
	label := func(want string) {
		t.Helper()
		got := next(sx.Chunk).Bytes
		if string(got) != want {
			t.Fatalf("want %q, got %q", want, got)
		}
	}
	integer := func(want int) {
		t.Helper()
		got, err := strconv.Atoi(string(next(sx.Chunk).Bytes))
		check(err)
		if got != want {
			t.Fatalf("want %d, got %d", want, got)
		}
	}
	readBlob := func(index int) {
		t.Helper()
		payload := next(sx.Chunk).Bytes
		if len(payload) != 1<<20 || sha256.Sum256(payload) != hashes[index] {
			t.Fatalf("corrupted blob %d", index)
		}
	}
	open(campaignGroup)
	integer(4)
	label("The Lantern Below")
	integer(1729)
	integer(804031)
	open(inventoryGroup)
	label("silver key")
	integer(2)
	label("torch")
	integer(7)
	closeGroup()
	open(namesGroup)
	for _, name := range names {
		label(name)
	}
	closeGroup()
	for level := 0; level < levels; level++ {
		open(levelGroup)
		integer(level)
		label(fmt.Sprintf("洞窟 %d", level))
		open(actorsGroup)
		packed := next(sx.Chunk).Bytes
		if len(packed) != actors*10 {
			t.Fatalf("actor data length %d", len(packed))
		}
		for id := 0; id < actors; id++ {
			r := packed[10*id:]
			got := actor{binary.LittleEndian.Uint16(r), binary.LittleEndian.Uint16(r[2:]), binary.LittleEndian.Uint16(r[4:]), binary.LittleEndian.Uint16(r[6:]), binary.LittleEndian.Uint16(r[8:])}
			if got != game.residents[level][id] {
				t.Fatalf("level %d actor %d: %+v", level, id, got)
			}
		}
		closeGroup()
		open(eventsGroup)
		label("door.opens")
		integer(804032 + level)
		integer(level % actors)
		closeGroup()
		open(tileGroup)
		integer(512)
		integer(512)
		readBlob(level)
		closeGroup()
		closeGroup()
	}
	for id := 0; id < assets; id++ {
		open(atlasGroup)
		integer(id)
		integer(512)
		integer(512)
		readBlob(levels + id)
		closeGroup()
	}
	closeGroup()
	if _, err := cur.Next(); err != io.EOF {
		t.Fatalf("after campaign: %v", err)
	}
	t.Logf("verified %.1f MiB save", float64(len(data))/(1<<20))
}
