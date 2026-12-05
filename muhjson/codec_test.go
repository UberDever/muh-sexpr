package muhjson

import (
	"encoding/json"
	"reflect"
	"strings"
	"testing"
)

func TestMapping(t *testing.T) {
	for wire, want := range map[string]any{
		"({} {} {null} {a} {:first} {a} {::last})":      map[string]any{"": nil, "a": ":last"},
		"({true} {false} {1.00e+40} {:42} {:} () ({}))": []any{true, false, json.Number("1.00e+40"), "42", "", []any{}, map[string]any{}},
		"[5B]:}雪":                 "}雪",
		"({}s{:two words})":       map[string]any{"s": "two words"},
		"(:())":                   []any{"", []any{}},
		"[6E]a(1 2)":              []any{json.Number("1"), json.Number("2")},
		"s[5E]{:42}":              ":42",
		"a((s{}))":                []any{[]any{""}},
		"o(k s{} k s[END]a:bEND)": map[string]any{"k": "a:b"},
	} {
		got, err := Unmarshal([]byte(wire))
		if err != nil || !reflect.DeepEqual(got, want) {
			t.Fatalf("%q: %#v, %v", wire, got, err)
		}
		data, err := Marshal(want)
		if err != nil {
			t.Fatal(err)
		}
		got, err = Unmarshal(data)
		if err != nil || !reflect.DeepEqual(got, want) {
			t.Fatal(got, err)
		}
	}
	for _, wire := range []string{"", "{}", "{01}", "{1 }", "{NaN}", "{true}()", "({} {key})", "({} () {1})", "{:\xff}", "({} {\xff} {null})", "({1}", "q{}", "q()", "o(s{k} 3)", "s{\xff}", "o(x)"} {
		if _, err := Unmarshal([]byte(wire)); err == nil {
			t.Errorf("accepted %q", wire)
		}
	}
	for _, v := range []any{json.Number(""), json.Number("true"), "\xff", map[string]any{"\xff": nil}} {
		if _, err := Marshal(v); err == nil {
			t.Errorf("accepted %#v", v)
		}
	}
}

func TestCompactWire(t *testing.T) {
	v := map[string]any{"k": "value", "n": json.Number("123")}
	data, err := Marshal(v)
	if err != nil || string(data) != "o(k :value n 123)" {
		t.Fatalf("encoded %q: %v", data, err)
	}
	for _, s := range []string{"", "}", "{", "}{", "{x}", "#\x00\n", strings.Repeat("x", 63), strings.Repeat("x", 64), strings.Repeat("x", 65)} {
		v := map[string]any{s: s}
		data, err := Marshal(v)
		if err != nil {
			t.Fatal(err)
		}
		got, err := Unmarshal(data)
		if err != nil || !reflect.DeepEqual(got, v) {
			t.Fatalf("%q: %#v %v", s, got, err)
		}
	}
	old, err := Unmarshal([]byte("([0B][1B]k[6B]:value[1B]n[3B]123)"))
	if err != nil || !reflect.DeepEqual(old, v) {
		t.Fatalf("previous encoding: %#v %v", old, err)
	}
}

func TestSymbolEncoding(t *testing.T) {
	for _, tc := range []struct {
		value any
		wire  string
	}{
		{[]any{nil, true, false, json.Number("1.20e+3"), "", "雪"}, "a(null true false 1.20e+3 : :雪)"},
		{map[string]any{"": "a#b", "two words": ":"}, "o({}s{a#b}{two words}::)"},
		{map[string]any{"o": map[string]any{}, "s": "two words"}, "o(o o()s s{two words})"},
		{[]any{"", []any{}, json.Number("0"), map[string]any{}}, "a(: a()0 o())"},
		{strings.Repeat("x", 64), ":" + strings.Repeat("x", 64)},
		{strings.Repeat("x", 65), "s[65B]" + strings.Repeat("x", 65)},
	} {
		data, err := Marshal(tc.value)
		if err != nil || string(data) != tc.wire {
			t.Fatalf("Marshal(%v) = %q, %v; want %q", tc.value, data, err, tc.wire)
		}
		got, err := Unmarshal(data)
		if err != nil || !reflect.DeepEqual(got, tc.value) {
			t.Fatalf("Unmarshal(%q) = %#v, %v", data, got, err)
		}
	}
}
