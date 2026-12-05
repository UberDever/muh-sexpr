//go:build integration

package integration_test

import (
	"bufio"
	"crypto/sha256"
	"encoding/base64"
	"encoding/binary"
	"fmt"
	"io"
	"math/rand"
	"os"
	"path/filepath"
	"strconv"
	"testing"

	sx "github.com/UberDever/muh-sexpr"
)

const (
	levels = 380
	assets = 4
	actors = 64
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

// Replace the previous snapshot only after the new file has been flushed and synced.
func writeCampaign(path string, game *campaign, legacy bool) error {
	return replaceSnapshot(path, func(out io.Writer) error { return encodeCampaign(out, game, legacy) })
}

func replaceSnapshot(path string, encode func(io.Writer) error) error {
	dir := filepath.Dir(path)
	f, err := os.CreateTemp(dir, ".campaign-*")
	if err != nil {
		return err
	}
	tmp := f.Name()
	defer os.Remove(tmp)
	out := bufio.NewWriterSize(f, 128<<10)
	if err = encode(out); err == nil {
		err = out.Flush()
	}
	if err == nil {
		err = f.Sync()
	}
	closeErr := f.Close()
	if err != nil {
		return err
	}
	if closeErr != nil {
		return closeErr
	}
	if err = os.Rename(tmp, path); err != nil {
		return err
	}
	directory, err := os.Open(dir)
	if err != nil {
		return err
	}
	defer directory.Close()
	return directory.Sync()
}

func encodeCampaign(out io.Writer, game *campaign, legacy bool) error {
	enc := sx.NewEncoder(out)
	begin := func() { enc.BeginGroup() }
	end := func() { enc.EndGroup() }
	var writeErr error
	// Separate each symbol from the preceding field, including another symbol.
	symbol := func(data []byte) {
		if writeErr == nil {
			_, writeErr = io.WriteString(out, " ")
		}
		if writeErr == nil {
			_, writeErr = out.Write(data)
		}
	}
	field := func(s string) { symbol([]byte(s)) }
	number := func(n int) { field(strconv.Itoa(n)) }
	var encoded []byte
	if legacy {
		encoded = make([]byte, base64.StdEncoding.EncodedLen(1<<20))
	}
	blob := func(raw []byte) {
		if legacy {
			base64.StdEncoding.Encode(encoded, raw)
			symbol(encoded)
		} else {
			enc.Chunk(raw)
		}
	}
	var packed [actors * 10]byte
	begin()
	field("campaign")
	if legacy {
		number(3)
	} else {
		number(4)
	}
	enc.Chunk([]byte("The Lantern Below"))
	number(1729)
	number(804031)
	begin()
	field("inventory")
	enc.Chunk([]byte("silver key"))
	number(2)
	field("torch")
	number(7)
	end()
	if !legacy {
		begin()
		field("names")
		for _, name := range names {
			field(name)
		}
		end()
	}
	for level := 0; level < levels; level++ {
		begin()
		field("level")
		number(level)
		enc.Chunk(fmt.Appendf(nil, "洞窟 %d", level))
		begin()
		field("actors")
		if legacy {
			for _, a := range game.residents[level] {
				begin()
				number(int(a.id))
				field(names[a.name])
				number(int(a.x))
				number(int(a.y))
				number(int(a.hp))
				end()
			}
		} else {
			packActors(packed[:], game.residents[level][:])
			enc.Chunk(packed[:])
		}
		end()
		begin()
		field("events")
		field("door.opens")
		number(804032 + level)
		number(level % actors)
		end()
		begin()
		field("tiles/u32le")
		number(512)
		number(512)
		blob(game.blobs[level])
		end()
		end()
	}
	for id := 0; id < assets; id++ {
		begin()
		field("atlas/rgba8")
		number(id)
		number(512)
		number(512)
		blob(game.blobs[levels+id])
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

func TestRoguelikeSaveLoad(t *testing.T) {
	path := filepath.Join(t.TempDir(), "campaign.muh")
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
	check(writeCampaign(path, game, false))
	data, err := os.ReadFile(path)
	check(err)
	if len(data) < 384<<20 || len(data) > 385<<20 {
		t.Fatalf("unexpected size %d", len(data))
	}
	cur := sx.NewCursor(data)
	next := func(kind sx.EventKind) []byte {
		t.Helper()
		ev, err := cur.Next()
		check(err)
		if ev.Kind != kind {
			t.Fatalf("expected event %v, got %v", kind, ev.Kind)
		}
		return ev.Bytes
	}
	open := func() { next(sx.BeginGroup) }
	closeGroup := func() { next(sx.EndGroup) }
	label := func(want string) {
		t.Helper()
		got := next(sx.Chunk)
		if string(got) != want {
			t.Fatalf("want %q, got %q", want, got)
		}
	}
	integer := func(want int) {
		t.Helper()
		got, err := strconv.Atoi(string(next(sx.Chunk)))
		check(err)
		if got != want {
			t.Fatalf("want %d, got %d", want, got)
		}
	}
	readBlob := func(index int) {
		t.Helper()
		payload := next(sx.Chunk)
		if len(payload) != 1<<20 || sha256.Sum256(payload) != hashes[index] {
			t.Fatalf("corrupted blob %d", index)
		}
	}
	open()
	label("campaign")
	integer(4)
	label("The Lantern Below")
	integer(1729)
	integer(804031)
	open()
	label("inventory")
	label("silver key")
	integer(2)
	label("torch")
	integer(7)
	closeGroup()
	open()
	label("names")
	for _, name := range names {
		label(name)
	}
	closeGroup()
	for level := 0; level < levels; level++ {
		open()
		label("level")
		integer(level)
		label(fmt.Sprintf("洞窟 %d", level))
		open()
		label("actors")
		packed := next(sx.Chunk)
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
		open()
		label("events")
		label("door.opens")
		integer(804032 + level)
		integer(level % actors)
		closeGroup()
		open()
		label("tiles/u32le")
		integer(512)
		integer(512)
		readBlob(level)
		closeGroup()
		closeGroup()
	}
	for id := 0; id < assets; id++ {
		open()
		label("atlas/rgba8")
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

func BenchmarkCampaignSave(b *testing.B) {
	game := makeCampaign()
	for _, tc := range []struct {
		name  string
		write func(string, *campaign) error
	}{{"Base64", func(p string, g *campaign) error { return writeCampaign(p, g, true) }}, {"Raw", func(p string, g *campaign) error { return writeCampaign(p, g, false) }}, {"JSON", writeJSONCampaign}} {
		b.Run(tc.name, func(b *testing.B) {
			path := filepath.Join(b.TempDir(), "campaign.muh")
			b.ReportAllocs()
			for b.Loop() {
				if err := tc.write(path, game); err != nil {
					b.Fatal(err)
				}
			}
			info, err := os.Stat(path)
			if err != nil {
				b.Fatal(err)
			}
			b.ReportMetric(float64(info.Size()), "wire-B")
		})
	}
}
