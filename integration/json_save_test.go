//go:build integration

package integration_test

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"reflect"
	"testing"
)

// The array contains a header, followed by level records and texture assets.
// Encoding one record at a time bounds the JSON encoder's scratch space.
type campaignHeader struct {
	Version   int            `json:"version"`
	Title     string         `json:"title"`
	Seed      int            `json:"seed"`
	Turn      int            `json:"turn"`
	Inventory map[string]int `json:"inventory"`
	Names     []string       `json:"names"`
}
type queuedEvent struct {
	Kind  string `json:"kind"`
	Turn  int    `json:"turn"`
	Actor int    `json:"actor"`
}
type levelRecord struct {
	ID     int           `json:"level"`
	Name   string        `json:"name"`
	Actors []byte        `json:"actors_u16le"`
	Events []queuedEvent `json:"events"`
	Width  int           `json:"width"`
	Height int           `json:"height"`
	Tiles  []byte        `json:"tiles_u32le"`
}
type atlasRecord struct {
	ID     int    `json:"atlas"`
	Width  int    `json:"width"`
	Height int    `json:"height"`
	Pixels []byte `json:"rgba8"`
}

func writeJSONCampaign(path string, game *campaign) error {
	return replaceSnapshot(path, func(out io.Writer) error {
		enc := json.NewEncoder(out)
		if _, err := io.WriteString(out, "["); err != nil {
			return err
		}
		header := campaignHeader{4, "The Lantern Below", 1729, 804031, map[string]int{"silver key": 2, "torch": 7}, names[:]}
		if err := enc.Encode(header); err != nil {
			return err
		}
		emit := func(record any) error {
			if _, err := io.WriteString(out, ","); err != nil {
				return err
			}
			return enc.Encode(record)
		}
		var packed [actors * 10]byte
		for i := range levels {
			packActors(packed[:], game.residents[i][:])
			level := levelRecord{i, fmt.Sprintf("洞窟 %d", i), packed[:], []queuedEvent{{"door.opens", 804032 + i, i % actors}}, 512, 512, game.blobs[i]}
			if err := emit(&level); err != nil {
				return err
			}
		}
		for i := range assets {
			if err := emit(&atlasRecord{i, 512, 512, game.blobs[levels+i]}); err != nil {
				return err
			}
		}
		_, err := io.WriteString(out, "]")
		return err
	})
}

func TestJSONCampaignSaveLoad(t *testing.T) {
	path := filepath.Join(t.TempDir(), "campaign.json")
	game := makeCampaign()
	if err := writeJSONCampaign(path, game); err != nil {
		t.Fatal(err)
	}
	f, err := os.Open(path)
	if err != nil {
		t.Fatal(err)
	}
	defer f.Close()
	dec := json.NewDecoder(f)
	delim := func(want json.Delim) {
		t.Helper()
		tok, err := dec.Token()
		if err != nil || tok != want {
			t.Fatalf("expected %v, got %v (%v)", want, tok, err)
		}
	}
	delim('[')
	var header campaignHeader
	if err := dec.Decode(&header); err != nil {
		t.Fatal(err)
	}
	if header.Version != 4 || header.Title != "The Lantern Below" || header.Seed != 1729 || header.Turn != 804031 || !reflect.DeepEqual(header.Names, names[:]) || !reflect.DeepEqual(header.Inventory, map[string]int{"silver key": 2, "torch": 7}) {
		t.Fatalf("wrong header: %+v", header)
	}
	var packed [actors * 10]byte
	for i := range levels {
		var level levelRecord
		if err := dec.Decode(&level); err != nil {
			t.Fatal(err)
		}
		packActors(packed[:], game.residents[i][:])
		if level.ID != i || level.Name != fmt.Sprintf("洞窟 %d", i) || level.Width != 512 || level.Height != 512 || !bytes.Equal(level.Actors, packed[:]) || len(level.Events) != 1 || level.Events[0] != (queuedEvent{"door.opens", 804032 + i, i % actors}) || !bytes.Equal(level.Tiles, game.blobs[i]) {
			t.Fatalf("level %d differs", i)
		}
	}
	for i := range assets {
		var atlas atlasRecord
		if err := dec.Decode(&atlas); err != nil {
			t.Fatal(err)
		}
		if atlas.ID != i || atlas.Width != 512 || atlas.Height != 512 || !bytes.Equal(atlas.Pixels, game.blobs[levels+i]) {
			t.Fatalf("atlas %d differs", i)
		}
	}
	delim(']')
	if _, err := dec.Token(); err != io.EOF {
		t.Fatalf("expected EOF: %v", err)
	}
}
