/*
 * Isometric tiled Wave Function Collapse viewer, C11 / raylib 5.5+.
 * cc -std=c11 -O2 -Wall -Wextra main.c -o wfc $(pkg-config --cflags --libs raylib) -lm
 * ./wfc [tiles.sexpr]       ./wfc --check [tiles.sexpr]   (no display or art needed)
 *
 * Export writes map-<unix-timestamp>.sexpr in the working directory. Import
 * opens that directory's map picker (Up/Down, Enter, Esc). Reroll uses a new seed.
 *
 * Minimal manifest (paths relative to manifest, image relative to assets):
 * m(version 1 assets assets diamond-px (64 32) map-size (80 60) seed 42
 *   t(id grass footprint (1 1) weight 1 edges (land land land land)
 *     v(turn 0 image grass.png anchor (32 32))))
 *
 * N,E,S,W edges are clockwise in map coordinates (east = +x, south = +y).
 * Each edge is one socket or a clockwise list of sockets, one per boundary cell.
 * A view can include rect (x y width height); anchor is relative to that rect.
 * anchor is the front ground corner, measured in pixel-edge coordinates.
 * Map boundaries are open; optional m field "boundary land" imposes a socket.
 */
#define _POSIX_C_SOURCE 200809L
#include <raylib.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NORTH, EAST, SOUTH, WEST, DIRS };
enum { MESSAGE_SIZE = 320, MAP_BYTES = 192 * 1024 * 1024 };
enum { MAX_CELLS = 1000000, MAX_STATES = 1000000 };
static const char *manifest_path;

static void fail(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(EXIT_FAILURE);
}

static void *resize(void *p, size_t count, size_t size)
{
    if (count > SIZE_MAX / size) fail("Allocation size overflow");
    void *result = realloc(p, count * size);
    if (!result && count) fail("Out of memory");
    return result;
}

static void *zero(size_t count, size_t size)
{
    void *p = calloc(count, size);
    if (!p && count) fail("Out of memory");
    return p;
}

static void *grow(void *p, size_t *cap, size_t n, size_t stride)
{
    if (n <= *cap) return p;
    *cap = n + n / 2 + 8;
    return resize(p, *cap, stride);
}

/* muh-sexpr reader. Wrappers restrict the input span of their nested element.
 * Keep node strings alive until all catalog references have been released. */
typedef struct Node {
    struct Node *child, *next;
    char *text;                     /* NULL means group (including an empty group) */
    size_t at;
    unsigned char tag;
} Node;

typedef struct {
    const unsigned char *data;
    size_t pos, end;
    const char *error;
    int *node_budget;                /* Optional node limit for a fixed-size save record */
} Reader;

static const unsigned char *source;

static void invalid(size_t pos, const char *fmt, ...)
{
    size_t line = 1, col = 1;
    for (size_t i = 0; i < pos; i++) {
        if (source[i] == '\n') { line++; col = 1; }
        else col++;
    }
    fprintf(stderr, "%s:%zu:%zu: ", manifest_path, line, col);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(EXIT_FAILURE);
}

static bool white(unsigned char c) { return c == ' ' || (c >= 9 && c <= 13); }

static void skip(Reader *r)
{
    while (r->pos < r->end) {
        if (white(r->data[r->pos])) r->pos++;
        else if (r->data[r->pos] == '#') {
            while (r->pos < r->end && r->data[r->pos] != '\n') r->pos++;
        } else break;
    }
}

static char *chunk(const unsigned char *bytes, size_t n, size_t at)
{
    if (memchr(bytes, 0, n)) invalid(at, "NUL in a manifest value");
    char *s = resize(NULL, n + 1, 1);
    memcpy(s, bytes, n);
    s[n] = 0;
    return s;
}

static void free_tree(Node *n)
{
    while (n) {
        Node *next = n->next;
        free_tree(n->child);
        free(n->text);
        free(n);
        n = next;
    }
}

static Node *bad_element(Reader *r, Node *partial, const char *message)
{
    r->error = message;
    free_tree(partial);
    return NULL;
}

static Node *element(Reader *r, int depth)
{
    skip(r);
    size_t start = r->pos;
    if (r->node_budget && --*r->node_budget < 0) return bad_element(r, NULL, "oversized map record");
    if (depth > 64 || start == r->end) return bad_element(r, NULL, "expected element or nesting too deep");
    const unsigned char *data = r->data;
    unsigned char c = data[r->pos], tag = 0;
    if (r->pos + 1 < r->end && c >= '!' && c <= '~' && !strchr("()[]{}#", c)
        && (data[r->pos + 1] == '(' || data[r->pos + 1] == '[')) {
        tag = c;
        c = data[++r->pos];
    }
    Node *node = zero(1, sizeof *node);
    node->at = start;
    if (c == '(') {
        r->pos++;
        Node **tail = &node->child;
        skip(r);
        while (r->pos < r->end && data[r->pos] != ')') {
            *tail = element(r, depth + 1);
            if (!*tail) return bad_element(r, node, r->error);
            tail = &(*tail)->next;
            skip(r);
        }
        if (r->pos == r->end) return bad_element(r, node, "unclosed group");
        r->pos++;
    } else if (c == '[') {
        size_t header = ++r->pos;
        while (r->pos < r->end && data[r->pos] != ']') {
            if (white(data[r->pos])) return bad_element(r, node, "whitespace in header");
            r->pos++;
        }
        size_t len = r->pos - header;
        if (!len || r->pos == r->end) return bad_element(r, node, "invalid chunk header");
        r->pos++;
        unsigned char kind = data[header + len - 1];
        bool sized = len > 1 && (kind == 'B' || kind == 'E');
        for (size_t j = 0; sized && j < len - 1; j++)
            sized = data[header + j] >= '0' && data[header + j] <= '9';
        if (sized) {
            size_t n = 0;
            for (size_t j = 0; j < len - 1; j++) {
                unsigned digit = data[header + j] - '0';
                if (n > (SIZE_MAX - digit) / 10) return bad_element(r, node, "chunk length overflow");
                n = n * 10 + digit;
            }
            if (n > r->end - r->pos) return bad_element(r, node, "chunk exceeds enclosing span");
            if (kind == 'E') {
                Reader sub = {data, r->pos, r->pos + n, NULL, r->node_budget};
                free(node);
                node = element(&sub, depth + 1);
                if (!node) { r->pos = sub.pos; return bad_element(r, NULL, sub.error); }
                skip(&sub);
                if (sub.pos != sub.end) return bad_element(r, node, "expected one sized element");
            } else {
                if (memchr(data + r->pos, 0, n)) return bad_element(r, node, "NUL in text");
                node->text = chunk(data + r->pos, n, start);
            }
            r->pos += n;
        } else {
            size_t payload = r->pos;
            while (len <= r->end - r->pos && memcmp(data + r->pos, data + header, len)) r->pos++;
            if (len > r->end - r->pos) return bad_element(r, node, "missing closing sentinel");
            if (memchr(data + payload, 0, r->pos - payload)) return bad_element(r, node, "NUL in text");
            node->text = chunk(data + payload, r->pos - payload, start);
            r->pos += len;
        }
    } else {
        while (r->pos < r->end && !white(data[r->pos]) && !strchr("()[]#", data[r->pos]))
            r->pos++;
        if (r->pos == start) return bad_element(r, node, "unexpected byte");
        node->text = chunk(data + start, r->pos - start, start);
    }
    if (tag && node->tag) return bad_element(r, node, "multiple sigils");
    if (tag) node->tag = tag;
    return node;
}

static unsigned char *read_file(const char *path, size_t *length)
{
    FILE *f = fopen(path, "rb");
    if (!f) fail("%s: %s", path, strerror(errno));
    if (fseek(f, 0, SEEK_END)) fail("%s: cannot seek", path);
    long n = ftell(f);
    if (n < 0 || n > 16 * 1024 * 1024) fail("%s: invalid or oversized manifest (16 MiB limit)", path);
    rewind(f);
    unsigned char *data = resize(NULL, (size_t)n + 1, 1);
    if (fread(data, 1, (size_t)n, f) != (size_t)n) fail("%s: read failed", path);
    fclose(f);
    *length = (size_t)n;
    return data;
}

/* A record contains key/value pairs and repeated tagged subrecords. */
static void fields(Node *record, const char *const *names, Node **values, size_t count, int subtag)
{
    for (Node *n = record->child; n;) {
        if (subtag && n->tag == subtag && !n->text) { n = n->next; continue; }
        if (n->tag || !n->text) invalid(n->at, "unexpected record or group");
        size_t k = 0;
        while (k < count && strcmp(names[k], n->text)) k++;
        if (k == count) invalid(n->at, "unknown field '%s'", n->text);
        if (values[k]) invalid(n->at, "duplicate '%s'", n->text);
        if (!n->next || n->next->tag) invalid(n->at, "missing value for '%s'", n->text);
        values[k] = n->next;
        n = n->next->next;
    }
}

static Node *need(Node *n, Node *record, const char *key)
{
    if (!n) invalid(record->at, "missing '%s'", key);
    return n;
}

static const char *word(Node *n)
{
    if (!n->text || !*n->text || n->tag) invalid(n->at, "expected nonempty text");
    return n->text;
}

static long long integer(Node *n, long long lo, long long hi)
{
    const char *s = word(n);
    char *end;
    errno = 0;
    long long value = strtoll(s, &end, 10);
    if (errno || end == s || *end || value < lo || value > hi)
        invalid(n->at, "expected integer in [%lld, %lld], got '%s'", lo, hi, s);
    return value;
}

static void tuple(Node *n, int *out, int count, int lo, int hi)
{
    Node *item = n->child;
    for (int i = 0; i < count; i++) {
        if (!item) invalid(n->at, "expected a group of %d integers", count);
        out[i] = (int)integer(item, lo, hi);
        item = item->next;
    }
    if (item) invalid(item->at, "too many tuple elements");
}

typedef struct {
    const char *image;
    int anchor[2], rect[4];
} Art;
typedef struct {
    const char *id;
    int turn, width, height;
    const char *legacy_id;
} Variant;
enum HarborRole { NO_HARBOR, CRANE, WAREHOUSE, BOAT, PIER_BASE, PIER_END };
enum Habitat { CITY, CLEARING, FOREST, LAKE };
typedef struct {
    int variant, x, y, socket[DIRS];
    enum Habitat habitat;
    enum HarborRole harbor;
    double weight, wlogw;
} State;
typedef struct {
    int width, height, boundary, socket_count;
    int road_socket, lot_socket, block_size[2];
    int corridor_socket[2], side_street_percent;
    bool waterfront, map_amounts;
    unsigned harbor_roles;
    int water_amount, forest_amount;
    int water_socket, forest_percent, lake_percent, wooded_pond_percent;
    uint32_t seed;
    State *states;
    int state_count;
    Variant *variants;
    int variant_count;
} Rules;
typedef struct {
    Rules rules;
    const char *assets;
    int diamond[2], ground_variant;
    Art *art;                       /* Parallel to variants, used only by the viewer */
    const char **labels;
    int *label_ids;
    int label_count;
    size_t label_cap, state_cap, variant_cap;
} Catalog;

static int socket_id(Catalog *c, const char *name)
{
    for (int i = 0; i < c->label_count; i++)
        if (!strcmp(c->labels[i], name)) return c->label_ids[i];
    size_t old = c->label_cap;
    c->labels = grow(c->labels, &c->label_cap, c->label_count + 1, sizeof *c->labels);
    if (c->label_cap != old) c->label_ids = resize(c->label_ids, c->label_cap, sizeof *c->label_ids);
    int id = ++c->rules.socket_count;
    c->label_ids[c->label_count] = id;
    c->labels[c->label_count++] = name;
    return id;
}

/* Each internal seam has a private socket. It forces the adjacent local cell
 * of this same placement. Perimeter sockets use the user-supplied names.
 * Negative IDs distinguish internal seams when clipping the map boundary. */
static void add_view(Catalog *c, Node *view, const char *id, int w, int h,
                     int *edge[DIRS], double mass, unsigned *turns)
{
    const char *keys[] = {"turn", "image", "anchor", "rect", "legacy-id"};
    Node *v[5] = {0};
    fields(view, keys, v, 5, 0);
    for (int i = 0; i < 3; i++) need(v[i], view, keys[i]);
    int angle = (int)integer(v[0], 0, 270), q = angle / 90;
    if (angle % 90 || (*turns & (1u << q))) invalid(v[0]->at, "invalid or repeated facing");
    *turns |= 1u << q;
    Art art = {.image = word(v[1])};
    tuple(v[2], art.anchor, 2, -1000000, 1000000);
    if (v[3]) {
        tuple(v[3], art.rect, 4, 0, INT_MAX);
        if (!art.rect[2] || !art.rect[3]) invalid(v[3]->at, "empty sprite rectangle");
    }
    Rules *r = &c->rules;
    int vi = r->variant_count++;
    size_t prev = c->variant_cap;
    r->variants = grow(r->variants, &c->variant_cap, vi + 1, sizeof *r->variants);
    if (prev != c->variant_cap) c->art = resize(c->art, c->variant_cap, sizeof *c->art);
    Variant var = {id, angle, q % 2 ? h : w, q % 2 ? w : h, v[4] ? word(v[4]) : NULL};
    r->variants[vi] = var;
    c->art[vi] = art;
    int area = w * h, start = r->state_count;
    if (area > MAX_STATES - start) invalid(view->at, "expanded tile catalog exceeds state limit");
    r->state_count += area;
    r->states = grow(r->states, &c->state_cap, r->state_count, sizeof *r->states);
    double weight = mass / area;
    for (int y = 0; y < var.height; y++) {
        for (int x = 0; x < var.width; x++) {
            State *s = &r->states[start + y * var.width + x];
            *s = (State){.variant = vi, .x = x, .y = y, .weight = weight, .wlogw = weight * log(weight)};
            int offset[] = {x, y, var.width - 1 - x, var.height - 1 - y};
            bool outside[] = {y == 0, x == var.width - 1, y == var.height - 1, x == 0};
            for (int d = 0; d < DIRS; d++) {
                if (outside[d]) s->socket[d] = edge[(d - q + 4) % 4][offset[d]];
                else if (d == NORTH) s->socket[d] = (s - var.width)->socket[SOUTH];
                else if (d == WEST) s->socket[d] = (s - 1)->socket[EAST];
                else s->socket[d] = -(++r->socket_count);
            }
        }
    }
}

static void load_tile(Catalog *c, Node *tile)
{
    const char *keys[] = {"id", "footprint", "weight", "edges", "habitat", "harbor"};
    Node *v[6] = {0};
    fields(tile, keys, v, 6, 'v');
    for (int i = 0; i < 4; i++) need(v[i], tile, keys[i]);
    const char *id = word(v[0]);
    for (int i = 0; i < c->rules.variant_count; i++)
        if (!strcmp(c->rules.variants[i].id, id)) invalid(v[0]->at, "duplicate tile id '%s'", id);
    int wh[2];
    tuple(v[1], wh, 2, 1, MAX_STATES);
    if ((int64_t)wh[0] * wh[1] > MAX_STATES) invalid(v[1]->at, "footprint too large");
    const char *s = word(v[2]);
    char *end;
    double mass = strtod(s, &end);
    if (*end || !(mass >= 1e-12 && mass <= 1e12)) invalid(v[2]->at, "weight must be in [1e-12, 1e12]");
    int *edge[DIRS];
    Node *side = v[3]->child;
    for (int d = 0; d < DIRS; d++) {
        if (!side || side->tag) invalid(v[3]->at, "expected four untagged edges (N E S W)");
        int length = wh[d % 2];
        edge[d] = resize(NULL, length, sizeof(int));
        Node *seg = side->text ? side : side->child;
        for (int j = 0; j < length; j++) {
            if (!seg) invalid(side->at, "edge %d requires %d sockets", d + 1, length);
            edge[d][j] = socket_id(c, word(seg));
            if (!side->text) seg = seg->next;
        }
        if (!side->text && seg) invalid(side->at, "edge %d has extra sockets", d + 1);
        side = side->next;
    }
    if (side) invalid(side->at, "expected exactly four edges");
    int views = 0;
    for (Node *n = tile->child; n; n = n->next) if (n->tag == 'v') views++;
    if (!views) invalid(tile->at, "tile '%s' needs at least one view", id);
    enum Habitat habitat = CITY;
    if (v[4]) {
        const char *role = word(v[4]);
        if (!strcmp(role, "forest")) habitat = FOREST;
        else if (!strcmp(role, "lake")) habitat = LAKE;
        else if (!strcmp(role, "clearing")) habitat = CLEARING;
        else invalid(v[4]->at, "unknown habitat '%s'", role);
        if (wh[0] != 1 || wh[1] != 1) invalid(v[4]->at, "park tiles must occupy a single cell");
    }
    enum HarborRole harbor = NO_HARBOR;
    if (v[5]) {
        const char *names[] = {"", "crane", "warehouse", "boat", "pier_base", "pier_end"};
        for (int j = CRANE; j <= PIER_END; j++)
            if (!strcmp(word(v[5]), names[j])) harbor = (enum HarborRole)j;
        if (!harbor || wh[0] != 1 || wh[1] != 1 ||
            habitat != (harbor >= BOAT ? LAKE : CITY))
            invalid(v[5]->at, "invalid harbor role, footprint or habitat");
        c->rules.harbor_roles |= 1u << harbor;
    }
    int start = c->rules.state_count;
    unsigned turns = 0;
    for (Node *n = tile->child; n; n = n->next)
        if (n->tag == 'v') add_view(c, n, id, wh[0], wh[1], edge, mass / views, &turns);
    for (int k = start; k < c->rules.state_count; k++) {
        c->rules.states[k].habitat = habitat;
        c->rules.states[k].harbor = harbor;
    }
    for (int d = 0; d < DIRS; d++) free(edge[d]);
}

static Catalog catalog(Node *root)
{
    if (root->tag != 'm' || root->text) invalid(root->at, "expected m(...)");
    Catalog c = {.ground_variant = -1};
    const char *keys[] = {"version", "assets", "diamond-px", "map-size", "seed", "boundary", "streets", "ground", "parks"};
    Node *v[9] = {0};
    fields(root, keys, v, 9, 't');
    for (int i = 0; i < 5; i++) need(v[i], root, keys[i]);
    integer(v[0], 1, 1);
    c.assets = word(v[1]);
    tuple(v[2], c.diamond, 2, 1, 65536);
    int wh[2];
    tuple(v[3], wh, 2, 1, MAX_CELLS);
    if ((int64_t)wh[0] * wh[1] > MAX_CELLS) invalid(v[3]->at, "map exceeds one million cells");
    c.rules.width = wh[0];
    c.rules.height = wh[1];
    c.rules.seed = (uint32_t)integer(v[4], 0, UINT32_MAX);
    if (v[5]) c.rules.boundary = socket_id(&c, word(v[5]));
    for (Node *n = root->child; n; n = n->next) if (n->tag == 't') load_tile(&c, n);
    if (!c.rules.variant_count) invalid(root->at, "manifest needs at least one tile");
    if (v[6]) {
        const char *street_keys[] = {"socket", "block-size", "lot-socket", "corridors", "side-street-percent"};
        Node *options[5] = {0};
        fields(v[6], street_keys, options, 5, 0);
        const char *label = word(need(options[0], v[6], "socket"));
        for (int i = 0; i < c.label_count; i++)
            if (!strcmp(c.labels[i], label)) c.rules.road_socket = c.label_ids[i];
        if (!c.rules.road_socket) invalid(options[0]->at, "no tile has socket '%s'", label);
        if (options[2]) {
            const char *lot = word(options[2]);
            for (int i = 0; i < c.label_count; i++)
                if (!strcmp(c.labels[i], lot)) c.rules.lot_socket = c.label_ids[i];
            if (!c.rules.lot_socket || c.rules.lot_socket == c.rules.road_socket)
                invalid(options[2]->at, "expected a lot socket distinct from the street socket");
        }
        if (options[3]) {
            Node *n = options[3]->child;
            if (!n || !n->next || n->next->next) invalid(options[3]->at, "expected two corridor sockets");
            for (int j = 0; j < 2; j++, n = n->next) {
                const char *name = word(n);
                for (int i = 0; i < c.label_count; i++)
                    if (!strcmp(c.labels[i], name)) c.rules.corridor_socket[j] = c.label_ids[i];
                int id = c.rules.corridor_socket[j];
                if (!id || id == c.rules.road_socket || id == c.rules.lot_socket ||
                    (j && id == c.rules.corridor_socket[0])) invalid(n->at, "expected a distinct network socket");
            }
        }
        if (options[4]) c.rules.side_street_percent = (int)integer(options[4], 0, 100);
        int *size = c.rules.block_size;
        tuple(need(options[1], v[6], "block-size"), size, 2, 1, MAX_CELLS);
        if (size[1] < 2 * size[0])
            invalid(options[1]->at, "maximum block size must be at least twice the minimum");
    }
    if (v[7]) {
        const char *id = word(v[7]);
        for (int i = 0; i < c.rules.variant_count; i++) {
            const Variant *tile = &c.rules.variants[i];
            if (!strcmp(tile->id, id) && tile->turn == 0 && tile->width == 1 && tile->height == 1)
                c.ground_variant = i;
        }
        if (c.ground_variant < 0) invalid(v[7]->at, "ground '%s' needs a 1x1 tile with a turn 0 view", id);
    }
    if (v[8]) {
        const char *park_keys[] = {"forest-percent", "lake-percent", "water-socket", "wooded-pond-percent", "waterfront",
                                   "water-amount", "forest-amount"};
        Node *options[7] = {0};
        fields(v[8], park_keys, options, 7, 0);
        need(options[2], v[8], park_keys[2]);
        Rules *r = &c.rules;
        if (!r->road_socket) invalid(v[8]->at, "parks require street blocks");
        r->map_amounts = options[5] || options[6];
        if (r->map_amounts) {
            if (options[0] || options[1] || options[3] || options[4])
                invalid(v[8]->at, "map-wide amounts replace the legacy block and waterfront settings");
            r->water_amount = (int)integer(need(options[5], v[8], park_keys[5]), 0, 100);
            r->forest_amount = (int)integer(need(options[6], v[8], park_keys[6]), 0, 100);
            if (r->water_amount + r->forest_amount > 100)
                invalid(v[8]->at, "water-amount and forest-amount together exceed 100");
        } else {
            r->forest_percent = (int)integer(need(options[0], v[8], park_keys[0]), 0, 100);
            r->lake_percent = (int)integer(need(options[1], v[8], park_keys[1]), 0, 100);
            if (options[4]) r->waterfront = integer(options[4], 0, 1) != 0;
            if (options[3]) r->wooded_pond_percent = (int)integer(options[3], 0, 100);
            if (r->forest_percent + r->lake_percent > 100)
                invalid(v[8]->at, "park percentages exceed 100");
        }
        const char *water = word(options[2]);
        for (int i = 0; i < c.label_count; i++)
            if (!strcmp(c.labels[i], water)) r->water_socket = c.label_ids[i];
        if (!r->water_socket || r->water_socket == r->road_socket)
            invalid(options[2]->at, "expected a water socket distinct from the street socket");
        bool present[LAKE + 1] = {0};
        for (int i = 0; i < r->state_count; i++) present[r->states[i].habitat] = true;
        if (((r->forest_percent || r->lake_percent) && !present[CLEARING]) ||
            ((r->forest_amount || r->forest_percent || (r->lake_percent && r->wooded_pond_percent)) && !present[FOREST]) || ((r->water_amount || r->lake_percent || r->waterfront) && !present[LAKE]))
            invalid(v[8]->at, "missing habitat tiles for the requested parks");
    }
    return c;
}

/* The public world consists of logical placements in row-major origin order.
 * IDs borrow immutable strings from the catalog. No solver or GPU handles. */
typedef struct { const char *tile_id; int x, y, turn; } Placement;
typedef struct { int width, height, count; uint32_t seed; Placement *items; } World;

typedef struct {
    int options, heap_pos;
    double entropy, mass;
    uint32_t tie;
    bool queued;
} Cell;
typedef struct { int cell, chosen; size_t mark; } Decision;
typedef struct {
    const Rules *rules;
    int cells, states, pending, heap_size;
    Cell *cell;
    unsigned char *allowed;
    int *queue, *heap;
    uint32_t *seen, epoch, rng;
    uint32_t *trail;
    size_t trail_len, trail_cap;
    Decision *stack;
    int depth;
} Solver;

static uint32_t random32(uint32_t *seed)
{
    uint32_t z = (*seed += UINT32_C(0x9e3779b9));
    z = (z ^ (z >> 16)) * UINT32_C(0x21f0aaad);
    z = (z ^ (z >> 15)) * UINT32_C(0x735a2d97);
    return z ^ (z >> 15);
}

/* Plan connected street segments on the logical grid before allocating WFC
 * domains. Each byte describes the exact N/E/S/W road connections of one
 * cell. The planner uses no tiles, art, or solver state. */
static void street_segment(unsigned char *plan, int start, int end, int stride, int dir)
{
    for (int i = start; i < end; i += stride) {
        plan[i] |= 1u << dir;
        plan[i + stride] |= 1u << ((dir + 2) % DIRS);
    }
}

enum { STREET_MASK = 15, BLOCK_LOT = 16 };
typedef struct { int x, y, w, h; } Block;
typedef struct { unsigned char habitat, water, harbor, facing; } ParkCell;
typedef struct {
    unsigned char *streets;
    Block *blocks;
    size_t count, capacity;
    ParkCell *parks;
    unsigned char *corridors; /* low four bits are connections, bit 4 selects the network */
} Plan;

/* Coordinates are the four enclosing streets, inclusive. Splitting along the
 * longer interior dimension gives each new block access to the existing road
 * network at both ends. The middle third bounds recursion depth on long maps. */
static void divide_blocks(const Rules *r, Plan *plan, uint32_t *rng,
                          int left, int top, int right, int bottom)
{
    int w = right - left - 1, h = bottom - top - 1;
    int length = w > h ? w : h;
    if (length <= r->block_size[1]) {
        if (r->lot_socket) {
            /* Linear networks can follow two street frontages. The remaining
             * rectangle admits parcels whose entire perimeter meets land. */
            for (int y = top + 1 + (h > 1); y < bottom; y++)
                for (int x = left + 1 + (w > 1); x < right; x++)
                    plan->streets[y * r->width + x] |= BLOCK_LOT;
        }
        if ((r->water_socket || r->side_street_percent) && w >= 5 && h >= 5) {
            plan->blocks = grow(plan->blocks, &plan->capacity, plan->count + 1, sizeof *plan->blocks);
            plan->blocks[plan->count++] = (Block){left + 1, top + 1, w, h};
        }
        return;
    }
    bool vertical = w > h || (w == h && (random32(rng) & 1));
    int low = length / 3;
    if (low < r->block_size[0]) low = r->block_size[0];
    int count = length - 2 * low;
    int offset = 1 + low + (int)(random32(rng) % (uint32_t)count);
    if (vertical) {
        int x = left + offset;
        street_segment(plan->streets, top * r->width + x, bottom * r->width + x, r->width, SOUTH);
        divide_blocks(r, plan, rng, left, top, x, bottom);
        divide_blocks(r, plan, rng, x, top, right, bottom);
    } else {
        int y = top + offset;
        street_segment(plan->streets, y * r->width + left, y * r->width + right, 1, EAST);
        divide_blocks(r, plan, rng, left, top, right, y);
        divide_blocks(r, plan, rng, left, y, right, bottom);
    }
}

static int street_swing(const Rules *r)
{
    if (!r->side_street_percent || r->width < 32 || r->height < 24) return 0;
    int space = (r->width - r->block_size[0] - 4) / 2;
    return space > 0 ? (int)fmin(5, space) : 0;
}

static void plan_streets(const Rules *r, Plan *plan)
{
    if (!r->road_socket) return;
    plan->streets = zero((size_t)r->width * r->height, 1);
    int min = r->block_size[0];
    if (r->width < min + 2 || r->height < min + 2) return;
    int left = r->width >= min + 4, top = r->height >= min + 4;
    left += street_swing(r);
    int right = r->width - 1 - left, bottom = r->height - 1 - top;
    int nw = top * r->width + left, se = bottom * r->width + right;
    street_segment(plan->streets, nw, top * r->width + right, 1, EAST);
    street_segment(plan->streets, bottom * r->width + left, se, 1, EAST);
    street_segment(plan->streets, nw, bottom * r->width + left, r->width, SOUTH);
    street_segment(plan->streets, top * r->width + right, se, r->width, SOUTH);
    uint32_t rng = r->seed;
    divide_blocks(r, plan, &rng, left, top, right, bottom);
}

/* Shape a patch inside an eligible street block. A stand has a continuous
 * wooded core and thinner edges. A pond keeps a dry bank one cell wide;
 * the cell mask later selects a shore sprite wherever water meets the bank. */
static void plant_park(const Rules *r, Plan *plan, Block b, bool pond, bool wooded, uint32_t *rng)
{
    double rx = (b.w - 2) * 0.5, ry = (b.h - 2) * 0.5;
    int cx = (b.w - 1) / 2, cy = (b.h - 1) / 2;
    double skew = ((int)(random32(rng) % 41) - 20) / 100.0;
    for (int y = 0; y < b.h; y++) {
        for (int x = 0; x < b.w; x++) {
            double v = (y - cy) / ry, u = (x - cx) / rx - skew * v;
            double radius2 = u * u + v * v;
            bool bank = x == 0 || y == 0 || x + 1 == b.w || y + 1 == b.h;
            enum Habitat cover = CLEARING;
            if (pond) {
                if (!bank && radius2 <= (wooded ? 0.62 : 1.0)) cover = LAKE;
                else if (wooded && (radius2 < 1.3 || random32(rng) % 100 < 55)) cover = FOREST;
            } else if (radius2 < 0.64 || (radius2 < 1.45 && random32(rng) % 100 < 67)) {
                cover = FOREST;
            }
            plan->parks[(b.y + y) * r->width + b.x + x].habitat = cover;
        }
    }
}

static void plan_parks(const Rules *r, Plan *plan)
{
    if (!r->water_socket || r->map_amounts) return;
    plan->parks = zero((size_t)r->width * r->height, sizeof *plan->parks);
    uint32_t rng = r->seed ^ UINT32_C(0xa6c82d91);
    size_t lakes = (plan->count * r->lake_percent + 50) / 100;
    size_t total = (plan->count * (r->lake_percent + r->forest_percent) + 50) / 100;
    for (size_t i = 0; i < total; i++) {
        size_t pick = i + random32(&rng) % (plan->count - i);
        Block selected = plan->blocks[pick];
        plan->blocks[pick] = plan->blocks[i];
        plan->blocks[i] = selected;
        size_t wooded = (lakes * r->wooded_pond_percent + 50) / 100;
        plant_park(r, plan, selected, i < lakes, i < wooded, &rng);
    }

}

/* Join adjacent sides of some blocks with a dogleg. Both endpoints join
 * existing streets and the land around the bend forms an L-shaped block. */
static void plan_side_streets(const Rules *r, Plan *plan)
{
    if (!r->side_street_percent) return;
    uint32_t rng = r->seed ^ UINT32_C(0xef22db39);
    for (size_t i = 0; i < plan->count; i++) {
        Block b = plan->blocks[i];
        if ((plan->parks && plan->parks[b.y*r->width+b.x].habitat != CITY) ||
            random32(&rng) % 100 >= (unsigned)r->side_street_percent) continue;
        if (b.w >= 8 && b.h >= 8 && random32(&rng) % 3 == 0) {
            /* A loop with a single approach and clipped corners. */
            int l = b.x + 1, right = b.x + b.w - 2;
            int top = b.y + 1, bottom = b.y + b.h - 2, mid = (l + right) / 2;
            int stride = r->width;
            street_segment(plan->streets, (b.y-1)*stride+mid, top*stride+mid, stride, SOUTH);
            for (int j = 0; j < 2; j++) {
                int y = j ? bottom : top, inner = j ? y-1 : y+1;
                street_segment(plan->streets, y*stride+l+1, y*stride+right-1, 1, EAST);
                street_segment(plan->streets, inner*stride+l, inner*stride+l+1, 1, EAST);
                street_segment(plan->streets, inner*stride+right-1, inner*stride+right, 1, EAST);
                for (int k = 0; k < 2; k++) {
                    int x = k ? right-1 : l+1;
                    street_segment(plan->streets, (j ? inner : y)*stride+x,
                                   (j ? y : inner)*stride+x, stride, SOUTH);
                }
            }
            street_segment(plan->streets, (top+1)*stride+l, (bottom-1)*stride+l, stride, SOUTH);
            street_segment(plan->streets, (top+1)*stride+right, (bottom-1)*stride+right, stride, SOUTH);
            continue;
        }
        int x = b.x + 2 + (int)(random32(&rng) % (b.w - 4));
        int y = b.y + 2 + (int)(random32(&rng) % (b.h - 4));
        int end_x = (random32(&rng) & 1) ? b.x-1 : b.x+b.w;
        int end_y = (random32(&rng) & 1) ? b.y-1 : b.y+b.h;
        int a = y*r->width + x, h = y*r->width + end_x, v = end_y*r->width + x;
        street_segment(plan->streets, a < h ? a : h, a < h ? h : a, 1, EAST);
        street_segment(plan->streets, a < v ? a : v, a < v ? v : a, r->width, SOUTH);
    }
}

/* Shift successive rows together so parallel streets sweep through neighborhoods.
 * At each change of alignment a horizontal step joins the two vertical runs. */
static void warp_streets(const Rules *r, Plan *plan)
{
    int swing = street_swing(r);
    if (!swing || !plan->streets) return;
    int w = r->width, h = r->height;
    unsigned char *streets = zero((size_t)w*h, 1);
    ParkCell *parks = plan->parks ? zero((size_t)w*h, sizeof *parks) : NULL;
    uint32_t rng = r->seed ^ UINT32_C(0xed2d7b19);
    int shift = 0, target = 0, remaining = 0;
    for (int y = 0; y < h; y++) {
        if (remaining-- <= 0) {
            target = (int)(random32(&rng) % (2*swing+1)) - swing;
            remaining = 4 + (int)(random32(&rng) % 15);
        }
        int next = shift + (target > shift) - (target < shift);
        for (int x = swing; x < w-swing; x++) {
            int from = y*w+x, to = from+shift;
            unsigned char cell = plan->streets[from];
            streets[to] |= cell & BLOCK_LOT;
            if (parks) parks[to] = plan->parks[from];
            if (cell & (1 << EAST)) street_segment(streets, to, to+1, 1, EAST);
            if (cell & (1 << SOUTH)) {
                int turn = to + next-shift;
                street_segment(streets, turn < to ? turn : to, turn < to ? to : turn, 1, EAST);
                street_segment(streets, turn, turn+w, w, SOUTH);
            }
        }
        shift = next;
    }
    free(plan->streets); plan->streets = streets;
    if (parks) {
        for (int i = 0; i < w*h; i++)
            if (streets[i] & STREET_MASK) parks[i].habitat = CITY;
        free(plan->parks); plan->parks = parks;
    }
}

/* Preserve the original estuary for catalogs using block percentages. */
static void plan_waterfront(const Rules *r, Plan *plan)
{
    int w = r->width, h = r->height;
    if (!r->waterfront || w < 12 || h < 12) return;
    uint32_t rng = r->seed ^ UINT32_C(0x390851e7);
    double phase = (random32(&rng) % 628) / 100.0;
    double bend = (random32(&rng) % 628) / 100.0;
    bool mirror = random32(&rng) & 1;
    int source = w/6;
    for (int x = 0; x < w; x++) {
        double t = (double)(x-source)/w;
        double center = h*0.49 + fmin(h*0.18,w*0.07)*sin(9*t+bend)
                               + fmin(h*0.06,w*0.022)*sin(21*t+phase);
        double radius = fmax(1.0, fmin(h,w)*(0.008 + 0.045*t));
        for (int y = 0; y < h; y++) {
            double v = (double)y/h;
            double coast = w*(0.84 + 0.055*sin(7*v+phase) + 0.025*sin(17*v+bend));
            if (x < coast && (x < source || fabs(y-center) > radius)) continue;
            int i = y*w+(mirror ? w-1-x : x);
            plan->parks[i].habitat = LAKE;
        }
    }
}

typedef struct { double score; int cell; } TerrainCandidate;

static int compare_terrain(const void *a, const void *b)
{
    const TerrainCandidate *x = a, *y = b;
    if (x->score != y->score) return x->score < y->score ? -1 : 1;
    return x->cell - y->cell;
}

/* Rank the union of the coast, inland channel and pond basins once. Overlap
 * consumes one water cell. Rank only the remaining dry cells for woodland. */
static void plan_terrain_amounts(const Rules *r, Plan *plan)
{
    int w = r->width, h = r->height, cells = w*h;
    int water = (cells*r->water_amount + 50)/100;
    int forest = (cells*r->forest_amount + 50)/100;
    if (forest > cells-water) forest = cells-water;
    plan->parks = zero(cells, sizeof *plan->parks);
    if (!water && !forest) return;
    uint32_t rng = r->seed ^ UINT32_C(0x390851e7);
    double phase = (random32(&rng) % 628) / 100.0;
    double bend = (random32(&rng) % 628) / 100.0;
    bool mirror = random32(&rng) & 1;
    TerrainCandidate *rank = resize(NULL, cells, sizeof *rank);
    for (int y = 0; y < h; y++) {
        double v = (y+0.5)/h;
        double coast_width = 0.65 + 0.16*sin(7*v+phase) + 0.09*sin(17*v+bend);
        double channel = 0.36 + 0.11*sin(8*v+bend) + 0.035*sin(19*v+phase);
        for (int x = 0; x < w; x++) {
            double u = (mirror ? w-x-0.5 : x+0.5)/w;
            double coast = (1-u)/coast_width;
            /* Taper the upstream end inland so roads can pass around it. */
            double river = hypot((u-channel)*8, fmax(0.0, 0.18-v)*3);
            /* Offset each pond basin within its own patch of terrain. */
            uint32_t patch = r->seed ^ ((uint32_t)(x/36)*73856093u) ^ ((uint32_t)(y/32)*19349663u);
            double dx = (x%36 - (9 + (int)(random32(&patch)%18)))/13.0;
            double dy = (y%32 - (8 + (int)(random32(&patch)%16)))/10.0;
            double pond = dx*dx + dy*dy + (random32(&patch)%60)/100.0;
            int i = y*w+x;
            rank[i] = (TerrainCandidate){fmin(coast, fmin(river, pond)), i};
        }
    }
    qsort(rank, cells, sizeof *rank, compare_terrain);
    for (int i = 0; i < water; i++) plan->parks[rank[i].cell].habitat = LAKE;
    if (forest) {
        for (int i = water; i < cells; i++) {
            int at = rank[i].cell, x = at%w, y = at/w;
            double woods = sin(x*0.14 + sin(y*0.09) + phase) + cos(y*0.17+bend)
                         + 0.55*sin(x*0.25 + y*0.19 + bend) + 0.25*cos(x*0.52-y*0.33+phase);
            if (plan->streets[at] & STREET_MASK) woods += 8;
            rank[i].score = woods;
        }
        qsort(rank+water, cells-water, sizeof *rank, compare_terrain);
        for (int i = water; i < water+forest; i++) plan->parks[rank[i].cell].habitat = FOREST;
    }
    free(rank);
}

static void trim_terrain_streets(const Rules *r, Plan *plan)
{
    int w = r->width, h = r->height, delta[] = {-w, 1, w, -1};
    for (int i = 0; i < w*h; i++) {
        int habitat = plan->parks[i].habitat;
        if (habitat != LAKE && habitat != FOREST) continue;
        for (int d = 0; d < DIRS; d++)
            if (plan->streets[i] & (1 << d))
                plan->streets[i+delta[d]] &= ~(1 << ((d+2)%4));
        plan->streets[i] = 0;
    }
    for (int i = 0; i < w*h; i++) {
        int at = i, mask;
        while ((mask = plan->streets[at] & STREET_MASK) && !(mask & (mask-1))) {
            int d = 0;
            while (!(mask & (1 << d))) d++;
            plan->streets[at] &= ~STREET_MASK;
            at += delta[d];
            plan->streets[at] &= ~(1 << ((d+2)%4));
        }
    }
}

static void mark_water_edges(const Rules *r, Plan *plan)
{
    if (!plan->parks) return;
    int w = r->width, h = r->height, delta[] = {-w, 1, w, -1};
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int i = y*w+x;
        if (plan->parks[i].habitat != LAKE) continue;
        bool rim[] = {y == 0, x == w-1, y == h-1, x == 0};
        for (int d = 0; d < DIRS; d++) {
            bool wet = rim[d] ? (!r->boundary || r->boundary == r->water_socket)
                              : plan->parks[i+delta[d]].habitat == LAKE;
            if (wet) plan->parks[i].water |= 1 << d;
        }
    }
}

/* A quay occupies seven cells of frontage. Each finger follows the existing
 * bank independently. The access road loops behind the warehouses and joins
 * an existing street, leaving every water and woodland cell in place. */
typedef struct {
    int center, along, outward, facing, shore[3], access_length;
} HarborSite;

static bool harbor_site(const Plan *plan, HarborSite *site)
{
    int a = site->along, n = site->outward, c = site->center;
    bool connected = false;
    for (int j = -3; j <= 3; j++) {
        for (int k = -2; k <= 0; k++) {
            int at = c+j*a+k*n;
            if (plan->parks[at].habitat != CITY) return false;
            bool road = plan->streets[at] & STREET_MASK;
            if (k == -1 && abs(j) < 3 && road) return false;
            connected |= road;
        }
    }
    for (int f = 0; f < 3; f++) {
        int at = c+(2*f-2)*a, depth = 1;
        while (depth <= 5 && plan->parks[at+depth*n].habitat == CITY &&
               !(plan->streets[at+depth*n] & STREET_MASK)) depth++;
        if (depth < 2 || depth > 5) return false;
        int shore = at + depth*n;
        int shore_mask = STREET_MASK ^ (1 << ((site->facing+2)%4));
        if (plan->parks[shore].water != shore_mask ||
            plan->parks[shore+n].water != STREET_MASK ||
            plan->parks[shore+2*n].water != STREET_MASK) return false;
        site->shore[f] = shore;
    }
    site->access_length = 0;
    for (int depth = 3; !connected && depth <= 9; depth++) {
        int at = c-depth*n;
        if (plan->parks[at].habitat != CITY) break;
        connected = (plan->streets[at] & STREET_MASK) != 0;
        site->access_length = depth-2;
    }
    return connected;
}

static void quay_segment(unsigned char *streets, int first, int last, int stride)
{
    if (first > last) { int tmp = first; first = last; last = tmp; }
    street_segment(streets, first, last, abs(stride), abs(stride) == 1 ? EAST : SOUTH);
}

/* A harbor needs a navigable water body. Label connected water once so a
 * small ornamental pond cannot outrank a sheltered river or coastal inlet. */
static unsigned char *harbor_water(const Rules *r, const Plan *plan)
{
    int w = r->width, cells = w*r->height, delta[] = {-w, 1, w, -1};
    unsigned char *basin = zero(cells, 1);
    int *queue = resize(NULL, cells, sizeof *queue);
    for (int i = 0; i < cells; i++) {
        if (basin[i] || plan->parks[i].habitat != LAKE) continue;
        int count = 1;
        basin[i] = 1;
        queue[0] = i;
        for (int j = 0; j < count; j++) {
            int at = queue[j];
            bool rim[] = {at < w, at%w == w-1, at >= cells-w, at%w == 0};
            for (int d = 0; d < DIRS; d++) {
                int next = at + delta[d];
                if (rim[d] || basin[next] || plan->parks[next].habitat != LAKE) continue;
                basin[next] = 1;
                queue[count++] = next;
            }
        }
        if (count >= 80)
            for (int j = 0; j < count; j++) basin[queue[j]] = 2;
    }
    free(queue);
    return basin;
}

static void plan_harbor(const Rules *r, Plan *plan)
{
    unsigned required = (1u << CRANE) | (1u << WAREHOUSE) | (1u << BOAT) |
                        (1u << PIER_BASE) | (1u << PIER_END);
    if (!plan->parks || !plan->streets || r->harbor_roles != required) return;
    int w = r->width, h = r->height, delta[] = {-w,1,w,-1};
    uint32_t rng = r->seed ^ UINT32_C(0xe564a3b1);
    unsigned char *basin = harbor_water(r, plan);
    HarborSite best = {0};
    int best_score = -1;
    for (int y = 9; y < h-9; y++) for (int x = 9; x < w-9; x++) {
        int c = y*w+x;
        if (plan->parks[c].habitat != CITY) continue;
        for (int d = 0; d < DIRS; d++) {
            int n = delta[d], a = d%2 ? w : 1;
            if (basin[c+5*n] != 2) continue;
            HarborSite site = {.center=c, .outward=n, .along=a, .facing=d};
            if (!harbor_site(plan, &site)) continue;
            /* Favor protected water: land flanking the approach, or a far bank. */
            int shelter = 0;
            for (int j = -8; j <= 8; j += 4)
                shelter += plan->parks[c+j*a+9*n].habitat != LAKE;
            int score = 20*shelter - site.access_length + (int)(random32(&rng)%16) + 10;
            if (score > best_score) { best = site; best_score = score; }
        }
    }
    free(basin);
    if (best_score < 0) return;
    int c = best.center, a = best.along, n = best.outward;
    quay_segment(plan->streets, c-3*a, c+3*a, a);
    quay_segment(plan->streets, c-3*a-2*n, c+3*a-2*n, a);
    for (int j = -3; j <= 3; j += 6)
        quay_segment(plan->streets, c+j*a-2*n, c+j*a, n);
    quay_segment(plan->streets, c-2*n, c-(2+best.access_length)*n, n);
    for (int j = -2; j <= 2; j++) plan->parks[c+j*a-n].harbor = WAREHOUSE;
    for (int f = 0; f < 3; f++) {
        int shore = best.shore[f];
        plan->parks[shore-n].harbor = CRANE;
        plan->parks[shore].harbor = PIER_BASE;
        plan->parks[shore+n].harbor = PIER_END;
        plan->parks[shore].facing = plan->parks[shore+n].facing = best.facing;
        if (f != 1) plan->parks[shore+2*n].harbor = BOAT;
    }
}

/* Reserve narrow connected routes. Corners need open land and each street
 * intersection needs the matching straight, perpendicular crossing sprite. */
static void plan_corridors(const Rules *r, Plan *plan)
{
    if (!r->corridor_socket[0] || r->width < 12 || r->height < 12) return;
    int cells = r->width * r->height;
    plan->corridors = zero(cells, 1);
    uint32_t rng = r->seed ^ UINT32_C(0x54f22b31);
    int target = 2 + cells / 950, placed = 0;
    for (int attempt = 0; placed < target && attempt < target * 220; attempt++) {
        int w = 5 + (int)(random32(&rng) % 12), h = 3 + (int)(random32(&rng) % 4);
        if (random32(&rng) & 1) { int tmp = w; w = h; h = tmp; }
        if (w + 3 >= r->width || h + 3 >= r->height) continue;
        int x = 1 + (int)(random32(&rng) % (r->width-w-2));
        int y = 1 + (int)(random32(&rng) % (r->height-h-2));
        int indices[48], masks[48], count = 0, crossings = 0;
        bool fits = true;
        for (int dy = 0; fits && dy <= h; dy++) {
            for (int dx = 0; dx <= w; dx++) {
                bool horizontal = dy == 0 || dy == h, vertical = dx == 0 || dx == w;
                if (!horizontal && !vertical) continue;
                int at = (y+dy)*r->width+x+dx;
                int road = plan->streets[at] & STREET_MASK;
                int mask = (horizontal && dx < w ? 1 << EAST : 0) |
                           (horizontal && dx > 0 ? 1 << WEST : 0) |
                           (vertical && dy < h ? 1 << SOUTH : 0) |
                           (vertical && dy > 0 ? 1 << NORTH : 0);
                if (plan->corridors[at] || (plan->parks && (plan->parks[at].habitat != CITY || plan->parks[at].harbor)) ||
                    (road && ((horizontal && vertical) || road != (STREET_MASK ^ mask)))) {
                    fits = false;
                    break;
                }
                indices[count] = at;
                masks[count++] = mask;
                crossings += road != 0;
            }
        }
        if (!fits || !crossings) continue;
        for (int i = 0; i < count; i++)
            plan->corridors[indices[i]] = (unsigned char)(masks[i] | ((placed & 1) << 4));
        placed++;
    }
}

static bool earlier(Solver *s, int a, int b)
{
    Cell *one = &s->cell[a], *two = &s->cell[b];
    if (one->entropy != two->entropy) return one->entropy < two->entropy;
    return one->tie < two->tie;
}

static void exchange(Solver *s, int a, int b)
{
    int tmp = s->heap[a];
    s->heap[a] = s->heap[b];
    s->heap[b] = tmp;
    s->cell[s->heap[a]].heap_pos = a;
    s->cell[tmp].heap_pos = b;
}

static void reheap(Solver *s, int i)
{
    while (i && earlier(s, s->heap[i], s->heap[(i - 1) / 2])) {
        exchange(s, i, (i - 1) / 2);
        i = (i - 1) / 2;
    }
    while (2 * i + 1 < s->heap_size) {
        int child = 2 * i + 1;
        if (child + 1 < s->heap_size && earlier(s, s->heap[child + 1], s->heap[child])) child++;
        if (!earlier(s, s->heap[child], s->heap[i])) break;
        exchange(s, i, child);
        i = child;
    }
}

static void refresh(Solver *s, int index)
{
    Cell *c = &s->cell[index];
    const unsigned char *domain = s->allowed + (size_t)index * s->states;
    double mass = 0, wlogw = 0;
    int count = 0;
    for (int k = 0; k < s->states; k++) if (domain[k]) {
        mass += s->rules->states[k].weight;
        wlogw += s->rules->states[k].wlogw;
        count++;
    }
    c->options = count;
    c->mass = mass;
    c->entropy = count > 1 ? log(mass) - wlogw / mass : 0;
    int pos = c->heap_pos;
    if (count > 1) {
        if (pos < 0) {
            c->heap_pos = pos = s->heap_size++;
            s->heap[pos] = index;
        }
        reheap(s, pos);
    } else if (pos >= 0) {
        exchange(s, pos, --s->heap_size);
        c->heap_pos = -1;
        if (pos < s->heap_size) reheap(s, pos);
    }
}

static void enqueue(Solver *s, int i)
{
    if (!s->cell[i].queued) {
        s->queue[s->pending++] = i;
        s->cell[i].queued = true;
    }
}

static void remove_state(Solver *s, int cell, int state)
{
    size_t offset = (size_t)cell * s->states + state;
    if (s->depth) {
        s->trail = grow(s->trail, &s->trail_cap, s->trail_len + 1, sizeof *s->trail);
        s->trail[s->trail_len++] = (uint32_t)offset;
    }
    s->allowed[offset] = 0;
}

static bool revise(Solver *s, int from, int to, int dir)
{
    if (++s->epoch == 0) {
        memset(s->seen, 0, ((size_t)s->rules->socket_count + 1) * sizeof *s->seen);
        s->epoch = 1;
    }
    const State *states = s->rules->states;
    unsigned char *a = s->allowed + (size_t)from * s->states;
    unsigned char *b = s->allowed + (size_t)to * s->states;
    for (int k = 0; k < s->states; k++)
        if (a[k]) s->seen[abs(states[k].socket[dir])] = s->epoch;
    bool changed = false;
    for (int k = 0; k < s->states; k++)
        if (b[k] && s->seen[abs(states[k].socket[(dir + 2) % 4])] != s->epoch) {
            remove_state(s, to, k);
            changed = true;
        }
    if (changed) {
        refresh(s, to);
        enqueue(s, to);
    }
    return s->cell[to].options != 0;
}

static bool propagate(Solver *s)
{
    int w = s->rules->width;
    while (s->pending) {
        int i = s->queue[--s->pending];
        s->cell[i].queued = false;
        if (!s->cell[i].options) return false;
        if (i >= w && !revise(s, i, i - w, NORTH)) return false;
        if (i % w + 1 < w && !revise(s, i, i + 1, EAST)) return false;
        if (i + w < s->cells && !revise(s, i, i + w, SOUTH)) return false;
        if (i % w && !revise(s, i, i - 1, WEST)) return false;
    }
    return true;
}

static bool initialize(Solver *s, const Rules *r, const Plan *plan, char *message)
{
    int cells = r->width * r->height, states = r->state_count;
    if ((uint64_t)cells * states > 100000000)
        fail("Map size times expanded tile states exceeds 100 million; reduce map or catalog");
    *s = (Solver){.rules = r, .rng = r->seed, .cells = cells, .states = states};
    s->cell = zero(cells, sizeof *s->cell);
    s->allowed = resize(NULL, (size_t)cells * states, 1);
    s->queue = resize(NULL, cells, sizeof *s->queue);
    s->heap = resize(NULL, cells, sizeof *s->heap);
    s->stack = resize(NULL, cells, sizeof *s->stack);
    s->seen = zero(r->socket_count + 1, sizeof *s->seen);
    unsigned char *road_mask = zero(states, 1), *water_mask = zero(states, 1);
    unsigned char (*network_mask)[2] = zero(states, sizeof *network_mask);
    unsigned char *non_lot = zero(r->variant_count, 1);
    for (int k = 0; k < states; k++) {
        for (int d = 0; d < DIRS; d++) {
            int socket = r->states[k].socket[d];
            for (int j = 0; j < 2; j++)
                if (socket == r->corridor_socket[j]) network_mask[k][j] |= 1u << d;
            if (socket > 0 && socket != r->lot_socket) non_lot[r->states[k].variant] = 1;
            if (socket == r->road_socket) road_mask[k] |= 1u << d;
            if (socket == r->water_socket) water_mask[k] |= 1u << d;
        }
    }
    for (int i = 0; i < cells; i++) {
        int x = i % r->width, y = i / r->width;
        bool rim[] = {y == 0, x + 1 == r->width, y + 1 == r->height, x == 0};
        s->cell[i].heap_pos = -1;
        s->cell[i].tie = random32(&s->rng);
        for (int k = 0; k < states; k++) {
            const State *p = &r->states[k];
            const Variant *v = &r->variants[p->variant];
            int ox = x - p->x, oy = y - p->y;
            bool fits = ox >= 0 && oy >= 0 && ox + v->width <= r->width && oy + v->height <= r->height;
            unsigned char corridor = plan->corridors ? plan->corridors[i] : 0;
            if (corridor && network_mask[k][corridor >> 4] != (corridor & STREET_MASK)) fits = false;
            if (plan->streets) {
                unsigned char cell = plan->streets[i];
                if (road_mask[k] != (cell & STREET_MASK)) fits = false;
                if (cell == BLOCK_LOT && !corridor && non_lot[p->variant] &&
                    (!plan->parks || plan->parks[i].habitat == CITY)) fits = false;
            }
            enum HarborRole reserved = plan->parks ? plan->parks[i].harbor : NO_HARBOR;
            if ((reserved || p->harbor >= PIER_BASE) && p->harbor != reserved) fits = false;
            if (plan->parks) {
                ParkCell cell = plan->parks[i];
                if (reserved >= PIER_BASE && v->turn != 90*cell.facing) fits = false;
                bool in_habitat = cell.habitat == CITY ? p->habitat <= CLEARING : p->habitat == cell.habitat;
                if (!in_habitat || water_mask[k] != cell.water) fits = false;
            }
            if (r->boundary)
                for (int d = 0; d < DIRS; d++)
                    if (rim[d] && p->socket[d] != r->boundary) fits = false;
            s->allowed[(size_t)i * states + k] = fits;
        }
        refresh(s, i);
        if (!s->cell[i].options) {
            snprintf(message, MESSAGE_SIZE, "No tile fits the plan at (%d,%d)", x, y);
            free(network_mask); free(non_lot); free(road_mask); free(water_mask);
            return false;
        }
        enqueue(s, i);
    }
    free(network_mask); free(non_lot); free(road_mask); free(water_mask);
    return true;
}

static int choose(Solver *s, int cell)
{
    const unsigned char *a = s->allowed + (size_t)cell * s->states;
    double pick = (random32(&s->rng) / 4294967296.0) * s->cell[cell].mass;
    int last = -1;
    for (int k = 0; k < s->states; k++) if (a[k]) {
        last = k;
        pick -= s->rules->states[k].weight;
        if (pick < 0) break;
    }
    return last;
}

/* Return to the last consistent domain set, then exclude the failed choice.
 * Refresh each restored cell once, even when many of its states came back. */
static void backtrack(Solver *s)
{
    while (s->pending) s->cell[s->queue[--s->pending]].queued = false;
    Decision d = s->stack[--s->depth];
    while (s->trail_len > d.mark) {
        uint32_t off = s->trail[--s->trail_len];
        s->allowed[off] = 1;
        enqueue(s, (int)(off / (uint32_t)s->states));
    }
    while (s->pending) {
        int i = s->queue[--s->pending];
        s->cell[i].queued = false;
        refresh(s, i);
    }
    remove_state(s, d.cell, d.chosen);
    refresh(s, d.cell);
    enqueue(s, d.cell);
}

static World generate(const Rules *r, char *message)
{
    Solver s;
    Plan plan = {0};
    plan_streets(r, &plan);
    plan_parks(r, &plan);
    plan_side_streets(r, &plan);
    warp_streets(r, &plan);
    if (r->map_amounts) plan_terrain_amounts(r, &plan);
    else plan_waterfront(r, &plan);
    if (r->map_amounts || r->waterfront) trim_terrain_streets(r, &plan);
    mark_water_edges(r, &plan);
    plan_harbor(r, &plan);
    plan_corridors(r, &plan);
    bool possible = initialize(&s, r, &plan, message);
    free(plan.streets); free(plan.blocks); free(plan.parks); free(plan.corridors);
    unsigned failures = 0;
    while (possible) {
        if (!propagate(&s)) {
            if (!s.depth || ++failures > 100000) {
                snprintf(message, MESSAGE_SIZE, "Seed %u: %s", r->seed,
                         s.depth ? "search limit reached" : "no tiling satisfies the rules");
                possible = false;
                break;
            }
            backtrack(&s);
            continue;
        }
        if (!s.heap_size) break;
        int cell = s.heap[0], k = choose(&s, cell);
        s.stack[s.depth++] = (Decision){cell, k, s.trail_len};
        unsigned char *a = s.allowed + (size_t)cell * s.states;
        for (int j = 0; j < s.states; j++) if (a[j] && j != k) remove_state(&s, cell, j);
        refresh(&s, cell);
        enqueue(&s, cell);
    }
    World world = {r->width, r->height, 0, r->seed, NULL};
    size_t cap = 0;
    for (int i = 0; possible && i < s.cells; i++) {
        int k = choose(&s, i);
        const State *state = &r->states[k];
        if (state->x || state->y) continue;
        const Variant *v = &r->variants[state->variant];
        world.items = grow(world.items, &cap, world.count + 1, sizeof *world.items);
        world.items[world.count++] = (Placement){v->id, i % r->width, i / r->width, v->turn};
    }
    free(s.cell); free(s.allowed); free(s.queue); free(s.heap);
    free(s.stack); free(s.seen); free(s.trail);
    return world;
}

/* Saves are muh-sexpr records: v(version width height seed), then one
 * p(x y turn tile-id) per placement. The active catalog supplies footprints
 * and artwork. IDs can use framed chunks when they contain syntax bytes. */
static int variant_index(const Rules *r, const char *id, int turn)
{
    for (int i = 0; i < r->variant_count; i++)
        if (r->variants[i].turn == turn && !strcmp(r->variants[i].id, id)) return i;
    return -1;
}

static bool write_world(FILE *out, const World *world)
{
    if (fprintf(out, "v(1 %d %d %u)\n", world->width, world->height, world->seed) < 0) return false;
    for (int i = 0; i < world->count; i++) {
        const Placement *p = &world->items[i];
        if (fprintf(out, "p(%d %d %d ", p->x, p->y, p->turn) < 0) return false;
        if (strpbrk(p->tile_id, " ()[]#\t\r\n\v\f") &&
            fprintf(out, "[%zuB]", strlen(p->tile_id)) < 0) return false;
        if (fputs(p->tile_id, out) == EOF || fputs(")\n", out) == EOF) return false;
    }
    return true;
}

/* Publish only completed saves. link() creates the final name exclusively,
 * including when another instance exports to the same working directory. */
static void export_world(const World *world, char *message)
{
    char temp[] = ".wfc-save-XXXXXX", name[80];
    int fd = mkstemp(temp);
    if (fd < 0) {
        snprintf(message, MESSAGE_SIZE, "Export failed: %s", strerror(errno));
        return;
    }
    FILE *out = fdopen(fd, "wb");
    int error = 0;
    if (!out) { error = errno; close(fd); }
    else {
        if (!write_world(out, world) || fflush(out)) error = errno ? errno : EIO;
        if (!error && ftell(out) > MAP_BYTES) error = EFBIG;
        if (fclose(out) && !error) error = errno;
    }
    if (!error) {
        struct timespec now;
        for (int attempt = 0; ; attempt++) {
            if (clock_gettime(CLOCK_REALTIME, &now)) { error = errno; break; }
            if (!attempt) snprintf(name, sizeof name, "map-%lld.sexpr", (long long)now.tv_sec);
            else snprintf(name, sizeof name, "map-%lld.%09ld.sexpr", (long long)now.tv_sec, now.tv_nsec);
            if (!link(temp, name)) break;
            if (errno != EEXIST || attempt >= 32) { error = errno; break; }
        }
    }
    unlink(temp);
    if (error) snprintf(message, MESSAGE_SIZE, "Export failed: %s", strerror(error));
    else snprintf(message, MESSAGE_SIZE, "Exported %s", name);
}

static bool record4(const Node *n, char tag, const char *values[4])
{
    if (!n || n->tag != tag || n->text) return false;
    n = n->child;
    for (int i = 0; i < 4; i++) {
        if (!n || !n->text || !*n->text || n->tag) return false;
        values[i] = n->text;
        n = n->next;
    }
    return !n;
}

static bool unsigned_value(const char *s, uint32_t limit, uint32_t *value)
{
    uint64_t n = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return false;
        n = 10 * n + (unsigned)(*s - '0');
        if (n > limit) return false;
    }
    *value = (uint32_t)n;
    return true;
}

static World decode_world(Reader *r, const Rules *rules, char *message)
{
    World world = {0};
    unsigned char *occupied = NULL;
    int budget = 32;
    r->node_budget = &budget;
    Node *row = element(r, 0);
    const char *v[4], *error = NULL;
    uint32_t w = 0, h = 0, seed;
    size_t cap = 0, filled = 0;
    if (!record4(row, 'v', v) || strcmp(v[0], "1") ||
        !unsigned_value(v[1], MAX_CELLS, &w) || !unsigned_value(v[2], MAX_CELLS, &h) ||
        !unsigned_value(v[3], UINT32_MAX, &seed) || !w || !h || (uint64_t)w*h > MAX_CELLS) {
        error = "invalid map header or unsupported version";
    } else {
        world = (World){(int)w, (int)h, 0, seed, NULL};
        occupied = zero((size_t)w * h, 1);
    }
    free_tree(row);
    skip(r);
    while (!error && r->pos < r->end) {
        budget = 32;
        row = element(r, 0);
        uint32_t x, y, turn;
        if (!record4(row, 'p', v) || !unsigned_value(v[0], w-1, &x) ||
            !unsigned_value(v[1], h-1, &y) || !unsigned_value(v[2], 270, &turn)) {
            error = "invalid placement";
        } else {
            int vi = variant_index(rules, v[3], (int)turn);
            if (vi < 0 && turn == 0) {
                for (int i = 0; i < rules->variant_count; i++) {
                    const char *old = rules->variants[i].legacy_id;
                    if (old && !strcmp(v[3], old)) { vi = i; break; }
                }
            }
            if (vi < 0) error = "tile ID or facing missing from this catalog";
            else {
                const Variant *tile = &rules->variants[vi];
                if (tile->width > (int)(w-x) || tile->height > (int)(h-y)) error = "tile outside map";
                for (int dy = 0; !error && dy < tile->height; dy++) {
                    unsigned char *cells = occupied + (y + dy) * w + x;
                    if (memchr(cells, 1, tile->width)) error = "overlapping placements";
                    else memset(cells, 1, tile->width);
                }
                if (!error) {
                    filled += (size_t)tile->width * tile->height;
                    world.items = grow(world.items, &cap, world.count + 1, sizeof *world.items);
                    world.items[world.count++] = (Placement){tile->id, (int)x, (int)y, tile->turn};
                }
            }
        }
        free_tree(row);
        skip(r);
    }
    if (!error && filled != (size_t)w*h) error = "incomplete map";
    r->node_budget = NULL;
    free(occupied);
    if (error) {
        snprintf(message, MESSAGE_SIZE, "Import failed at byte %zu: %s", r->pos, r->error ? r->error : error);
        free(world.items);
        return (World){0};
    }
    return world;
}

static World import_world(const char *name, const Rules *rules, char *message)
{
    int fd = open(name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > MAP_BYTES) {
        snprintf(message, MESSAGE_SIZE, "Cannot open map (expected a regular file up to 192 MiB)");
        if (fd >= 0) close(fd);
        return (World){0};
    }
    FILE *in = fdopen(fd, "rb");
    if (!in) {
        snprintf(message, MESSAGE_SIZE, "Import failed: %s", strerror(errno));
        close(fd);
        return (World){0};
    }
    size_t size = (size_t)st.st_size;
    unsigned char *data = resize(NULL, size, 1);
    World result = {0};
    if (fread(data, 1, size, in) == size && fgetc(in) == EOF && !ferror(in)) {
        Reader reader = {data, 0, size, NULL, NULL};
        result = decode_world(&reader, rules, message);
    } else snprintf(message, MESSAGE_SIZE, "Could not read the complete map");
    fclose(in);
    free(data);
    return result;
}

/* Everything below this point is presentation or application startup. */
typedef struct { const char *path; Texture2D texture; } ImageEntry;
typedef struct { Texture2D texture; Rectangle source; Vector2 anchor; } Sprite;
typedef struct {
    int column, vi, placement;
    double depth;
    Rectangle src, dst;
} Strip;
typedef struct {
    ImageEntry *images;
    int image_count;
    Sprite *sprites;
    Strip *strips;
    size_t strip_count, strip_cap;
    Rectangle bounds;
} Scene;

static char *join_path(const char *dir, const char *name)
{
    size_t n = strlen(dir), m = strlen(name);
    if (*name == '/' || !n) {
        char *p = resize(NULL, m + 1, 1);
        memcpy(p, name, m + 1);
        return p;
    }
    char *p = resize(NULL, n + m + 2, 1);
    snprintf(p, n + m + 2, "%s/%s", dir, name);
    return p;
}

static void load_sprites(Scene *scene, const Catalog *c)
{
    const char *slash = strrchr(manifest_path, '/');
    size_t len = slash ? (size_t)(slash - manifest_path + 1) : 0;
    char *dir = chunk((const unsigned char *)manifest_path, len, 0);
    char *assets = join_path(dir, c->assets);
    free(dir);
    int count = c->rules.variant_count;
    scene->sprites = zero(count, sizeof *scene->sprites);
    scene->images = zero(count, sizeof *scene->images);
    for (int i = 0; i < count; i++) {
        const Art *a = &c->art[i];
        int j = 0;
        while (j < scene->image_count && strcmp(a->image, scene->images[j].path)) j++;
        if (j == scene->image_count) {
            char *path = join_path(assets, a->image);
            Texture2D texture = LoadTexture(path);
            if (!texture.id) fail("Cannot load sprite '%s' for tile '%s'", path, c->rules.variants[i].id);
            SetTextureFilter(texture, TEXTURE_FILTER_POINT);
            scene->images[scene->image_count++] = (ImageEntry){a->image, texture};
            free(path);
        }
        Texture2D tex = scene->images[j].texture;
        int x = a->rect[0], y = a->rect[1];
        int w = a->rect[2] ? a->rect[2] : tex.width;
        int h = a->rect[3] ? a->rect[3] : tex.height;
        if (w > tex.width - x || h > tex.height - y)
            fail("Tile '%s', turn %d: rect outside %dx%d sprite '%s'",
                 c->rules.variants[i].id, c->rules.variants[i].turn, tex.width, tex.height, a->image);
        scene->sprites[i] = (Sprite){tex, {x,y,w,h}, {a->anchor[0],a->anchor[1]}};
    }
    free(assets);
}

static int strip_order(const void *pa, const void *pb)
{
    const Strip *a = pa, *b = pb;
    if (a->column != b->column) return (a->column > b->column) - (a->column < b->column);
    if (a->depth != b->depth) return a->depth > b->depth ? 1 : -1;
    return (a->placement > b->placement) - (a->placement < b->placement);
}

/* In a vertical screen strip, depth is ordered by the ground footprint at
 * that x. This lets a tall 1x1 stand in front of one flank of a large building
 * without drawing the whole large building over it. Split at half-diamond
 * intervals, where the integer-grid footprint boundaries change slope.
 * The draw list is computed once; zoom/pan only move the camera. */
static void rebuild_scene(Scene *scene, const World *world, const Catalog *c)
{
    scene->strip_count = 0;
    double half_w = c->diamond[0] * 0.5, half_h = c->diamond[1] * 0.5;
    double xmin = DBL_MAX, ymin = DBL_MAX, xmax = -DBL_MAX, ymax = -DBL_MAX;
    if (c->ground_variant >= 0) {
        Sprite base = scene->sprites[c->ground_variant];
        xmin = (1 - world->height) * half_w - base.anchor.x;
        xmax = (world->width - 1) * half_w - base.anchor.x + base.source.width;
        ymin = 2 * half_h - base.anchor.y;
        ymax = (world->width + world->height) * half_h - base.anchor.y + base.source.height;
    }
    for (int i = 0; i < world->count; i++) {
        Placement p = world->items[i];
        int vi = variant_index(&c->rules, p.tile_id, p.turn);
        if (vi < 0) fail("Unknown placement '%s' turn %d", p.tile_id, p.turn);
        if (vi == c->ground_variant) continue;
        const Variant *v = &c->rules.variants[vi];
        Sprite art = scene->sprites[vi];
        int front_x = p.x + v->width, front_y = p.y + v->height;
        double left = (front_x - front_y) * half_w - art.anchor.x;
        double top = (front_x + front_y) * half_h - art.anchor.y;
        double right = left + art.source.width;
        xmin = fmin(xmin, left); xmax = fmax(xmax, right);
        ymin = fmin(ymin, top); ymax = fmax(ymax, top + art.source.height);
        int first = (int)floor(left / half_w), end = (int)ceil(right / half_w);
        for (int col = first; col < end; col++) {
            double l = fmax(left, col * half_w), h = fmin(right, (col + 1.0) * half_w);
            double u = fmax(p.x - front_y, fmin(front_x - p.y, col + 0.5));
            double depth = fmin(2.0 * front_x - u, 2.0 * front_y + u);
            Rectangle src = art.source;
            src.x += (float)(l - left);
            src.width = (float)(h - l);
            Rectangle dst = {(float)l, (float)top, src.width, src.height};
            scene->strips = grow(scene->strips, &scene->strip_cap, scene->strip_count + 1, sizeof *scene->strips);
            scene->strips[scene->strip_count++] = (Strip){col, vi, i, depth, src, dst};
        }
    }
    scene->bounds = (Rectangle){xmin, ymin, xmax - xmin, ymax - ymin};
    if (scene->strip_count) qsort(scene->strips, scene->strip_count, sizeof *scene->strips, strip_order);
}

static float fit_zoom(Rectangle b, int w, int h)
{
    return fminf(8, 0.94f * fminf(w / b.width, h / b.height));
}

static Camera2D fit_camera(Rectangle b, int w, int h)
{
    return (Camera2D){
        .offset = {w * 0.5f, h * 0.5f},
        .target = {b.x + b.width * 0.5f, b.y + b.height * 0.5f},
        .zoom = fit_zoom(b, w, h)
    };
}

static void zoom_at(Camera2D *camera, Vector2 focus, float factor, float minimum)
{
    Vector2 before = GetScreenToWorld2D(focus, *camera);
    camera->zoom = fmaxf(minimum, fminf(16, camera->zoom * factor));
    Vector2 after = GetScreenToWorld2D(focus, *camera);
    camera->target.x += before.x - after.x;
    camera->target.y += before.y - after.y;
}

static void update_camera(Camera2D *cam, Rectangle bounds, bool drag, bool wheel_enabled)
{
    int w = GetScreenWidth(), h = GetScreenHeight();
    if (w < 1 || h < 1) return;
    cam->offset = (Vector2){w * 0.5f, h * 0.5f};
    float dt = fminf(GetFrameTime(), 0.1f);
    if (drag && IsMouseButtonDown(MOUSE_BUTTON_LEFT) && !IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        Vector2 delta = GetMouseDelta();
        cam->target.x -= delta.x / cam->zoom;
        cam->target.y -= delta.y / cam->zoom;
    }
    float min_zoom = fminf(0.1f, 0.5f * fit_zoom(bounds, w, h));
    float wheel = GetMouseWheelMove();
    if (wheel_enabled && wheel) zoom_at(cam, GetMousePosition(), powf(1.2f, wheel), min_zoom);
    int dx = (int)IsKeyDown(KEY_RIGHT) - (int)IsKeyDown(KEY_LEFT);
    int dy = (int)IsKeyDown(KEY_DOWN) - (int)IsKeyDown(KEY_UP);
    float speed = 600 * dt / cam->zoom;
    if (dx && dy) speed *= 0.70710678f;
    cam->target.x += dx * speed;
    cam->target.y += dy * speed;
    int plus = IsKeyDown(KEY_EQUAL) || IsKeyDown(KEY_KP_ADD);
    int minus = IsKeyDown(KEY_MINUS) || IsKeyDown(KEY_KP_SUBTRACT);
    if (plus != minus) zoom_at(cam, cam->offset, powf(3, (plus - minus) * dt), min_zoom);
}

/* Draw the flat layer back to front. On each screen row, x+y is constant;
 * increasing x by one cell moves the next diamond one full tile width right. */
static void draw_ground(const World *world, const Catalog *c, const Scene *scene, Rectangle visible)
{
    if (c->ground_variant < 0) return;
    Sprite tile = scene->sprites[c->ground_variant];
    double pitch = c->diamond[0], half_h = c->diamond[1] * 0.5;
    for (int row = 0; row < world->width + world->height - 1; row++) {
        double top = (row + 2) * half_h - tile.anchor.y;
        if (top + tile.source.height <= visible.y) continue;
        if (top >= visible.y + visible.height) break;
        double left = -row * (pitch * 0.5) - tile.anchor.x;
        double first = fmax(0, row - world->height + 1);
        double last = fmin(world->width - 1, row);
        first = fmax(first, ceil((visible.x - tile.source.width - left) / pitch));
        last = fmin(last, floor((visible.x + visible.width - left) / pitch));
        if (first > last) continue;
        for (int x = (int)first; x <= (int)last; x++) {
            Vector2 pos = {(float)(left + x * pitch), (float)top};
            DrawTextureRec(tile.texture, tile.source, pos, WHITE);
        }
    }
}

typedef struct { char *name; struct timespec modified; } SaveFile;
typedef struct {
    SaveFile *files;
    int count, selected, first;
    bool open;
} MapPicker;

static int newest_first(const void *pa, const void *pb)
{
    const SaveFile *a = pa, *b = pb;
    if (a->modified.tv_sec != b->modified.tv_sec) return a->modified.tv_sec > b->modified.tv_sec ? -1 : 1;
    if (a->modified.tv_nsec != b->modified.tv_nsec) return a->modified.tv_nsec > b->modified.tv_nsec ? -1 : 1;
    return strcmp(a->name, b->name);
}

static void close_picker(MapPicker *p)
{
    for (int i = 0; i < p->count; i++) free(p->files[i].name);
    free(p->files);
    *p = (MapPicker){0};
}

static void open_picker(MapPicker *p, char *message)
{
    DIR *dir = opendir(".");
    if (!dir) {
        snprintf(message, MESSAGE_SIZE, "Cannot list current directory: %s", strerror(errno));
        return;
    }
    message[0] = 0;
    p->open = true;
    size_t cap = 0;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno) snprintf(message, MESSAGE_SIZE, "Cannot list all maps: %s", strerror(errno));
            break;
        }
        const char *name = entry->d_name;
        size_t len = strlen(name);
        if (len <= 10 || strncmp(name, "map-", 4) || strcmp(name + len - 6, ".sexpr")) continue;
        struct stat st;
        if (fstatat(dirfd(dir), name, &st, AT_SYMLINK_NOFOLLOW) || !S_ISREG(st.st_mode)) continue;
        p->files = grow(p->files, &cap, p->count + 1, sizeof *p->files);
        p->files[p->count++] = (SaveFile){chunk((const unsigned char *)name, len, 0), st.st_mtim};
    }
    closedir(dir);
    if (p->count) qsort(p->files, p->count, sizeof *p->files, newest_first);
}

static const Color panel_color = {37, 45, 50, 255};
static const Color active_color = {52, 103, 96, 255};

static bool button(Rectangle rect, const char *label, bool enabled)
{
    bool hover = enabled && CheckCollisionPointRec(GetMousePosition(), rect);
    Color color = hover ? active_color : (Color){59, 70, 77, 255};
    DrawRectangleRec(rect, color);
    DrawText(label, (int)rect.x + ((int)rect.width - MeasureText(label, 18))/2,
             (int)rect.y + ((int)rect.height - 18)/2, 18, enabled ? RAYWHITE : GRAY);
    return hover && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
}

enum Action { NONE, EXPORT, IMPORT, REROLL, LOAD, CANCEL };

static enum Action picker_ui(MapPicker *p)
{
    int sw = GetScreenWidth(), sh = GetScreenHeight();
    int width = sw < 520 ? sw - 24 : 496;
    int rows = (sh - 150) / 30;
    if (rows < 1) rows = 1;
    if (rows > 10) rows = 10;
    if (rows > p->count) rows = p->count ? p->count : 1;
    int x = (sw - width)/2, y = (sh - (118 + rows*30))/2;
    DrawRectangle(0, 0, sw, sh, Fade(BLACK, 0.58f));
    DrawRectangle(x, y, width, 118 + rows*30, panel_color);
    DrawText("Import map", x+14, y+12, 22, RAYWHITE);
    DrawText("Up / Down to select, Enter to open", x+14, y+40, 16, LIGHTGRAY);
    if (IsKeyPressed(KEY_ESCAPE)) return CANCEL;
    int step = (IsKeyPressed(KEY_DOWN) || IsKeyPressedRepeat(KEY_DOWN)) -
               (IsKeyPressed(KEY_UP) || IsKeyPressedRepeat(KEY_UP));
    float wheel = GetMouseWheelMove();
    if (wheel) step += wheel > 0 ? -1 : 1;
    if (p->count) {
        p->selected += step;
        if (p->selected < 0) p->selected = 0;
        if (p->selected >= p->count) p->selected = p->count-1;
        if (p->selected < p->first) p->first = p->selected;
        if (p->selected >= p->first + rows) p->first = p->selected - rows + 1;
    } else DrawText("No map-*.sexpr files in this directory", x+14, y+68, 16, LIGHTGRAY);
    for (int i = p->first; i < p->first + rows && i < p->count; i++) {
        Rectangle row = {x+10, y+61+(i-p->first)*30, width-20, 29};
        bool hover = CheckCollisionPointRec(GetMousePosition(), row);
        if (hover && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) p->selected = i;
        if (i == p->selected) DrawRectangleRec(row, active_color);
        BeginScissorMode((int)row.x, (int)row.y, (int)row.width, (int)row.height);
        DrawText(p->files[i].name, (int)row.x+6, (int)row.y+6, 16, RAYWHITE);
        EndScissorMode();
    }
    int bottom = y+72+rows*30;
    if (button((Rectangle){x+width-180,bottom,78,32}, "Cancel", true)) return CANCEL;
    if (button((Rectangle){x+width-94,bottom,80,32}, "Open", p->count > 0) ||
        (p->count && (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)))) return LOAD;
    if (p->count) DrawText(TextFormat("%d / %d", p->selected+1, p->count), x+14, bottom+8, 16, LIGHTGRAY);
    return NONE;
}

static void display(World *world, const Catalog *c)
{
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT);
    InitWindow(1100, 760, "Isometric WFC | Drag to pan, wheel to zoom | Arrows and +/-");
    if (!IsWindowReady()) fail("raylib could not create a window");
    SetTargetFPS(60);
    SetWindowMinSize(360, 280);
    SetExitKey(KEY_NULL);
    Scene scene = {0};
    load_sprites(&scene, c);
    rebuild_scene(&scene, world, c);
    MapPicker picker = {0};
    char message[MESSAGE_SIZE] = "";
    uint32_t reroll_rng = (uint32_t)time(NULL) ^ world->seed;
    bool ui_drag = false;
    Camera2D camera = fit_camera(scene.bounds, GetScreenWidth(), GetScreenHeight());
    while (!WindowShouldClose()) {
        Rectangle toolbar = {8, 8, 272, 42};
        bool over_bar = CheckCollisionPointRec(GetMousePosition(), toolbar);
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) ui_drag = over_bar || picker.open;
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) ui_drag = false;
        if (!picker.open) {
            if (IsKeyPressed(KEY_ESCAPE)) break;
            update_camera(&camera, scene.bounds, !ui_drag, !over_bar);
        }
        Vector2 tl = GetScreenToWorld2D((Vector2){0,0}, camera);
        Vector2 br = GetScreenToWorld2D((Vector2){GetScreenWidth(),GetScreenHeight()}, camera);
        Rectangle visible = {tl.x, tl.y, br.x - tl.x, br.y - tl.y};
        BeginDrawing();
        ClearBackground((Color){33, 39, 43, 255});
        BeginMode2D(camera);
        draw_ground(world, c, &scene, visible);
        for (size_t i = 0; i < scene.strip_count; i++) {
            const Strip *p = &scene.strips[i];
            if (CheckCollisionRecs(visible, p->dst))
                DrawTexturePro(scene.sprites[p->vi].texture, p->src, p->dst, (Vector2){0,0}, 0, WHITE);
        }
        EndMode2D();
        DrawRectangleRec(toolbar, panel_color);
        enum Action action = NONE;
        if (button((Rectangle){12,12,84,34}, "Export", !picker.open)) action = EXPORT;
        if (button((Rectangle){102,12,84,34}, "Import", !picker.open)) action = IMPORT;
        if (button((Rectangle){192,12,84,34}, "Reroll [R]", !picker.open) ||
            (!picker.open && IsKeyPressed(KEY_R))) action = REROLL;
        if (picker.open) action = picker_ui(&picker);
        if (*message) {
            int y = GetScreenHeight() - 34;
            DrawRectangle(0, y, GetScreenWidth(), 34, panel_color);
            DrawText(message, 12, y+8, 16, RAYWHITE);
        }
        EndDrawing();

        World next = {0};
        if (action == EXPORT) export_world(world, message);
        if (action == IMPORT) open_picker(&picker, message);
        if (action == CANCEL) { close_picker(&picker); message[0] = 0; }
        if (action == LOAD) {
            const char *name = picker.files[picker.selected].name;
            next = import_world(name, &c->rules, message);
            if (next.count) {
                snprintf(message, sizeof message, "Imported %s", name);
                close_picker(&picker);
            }
        }
        if (action == REROLL) {
            Rules settings = c->rules;
            do { settings.seed = random32(&reroll_rng); } while (settings.seed == world->seed);
            next = generate(&settings, message);
            if (next.count) snprintf(message, sizeof message, "Generated seed %u", next.seed);
        }
        if (next.count) {
            free(world->items);
            *world = next;
            rebuild_scene(&scene, world, c);
            camera = fit_camera(scene.bounds, GetScreenWidth(), GetScreenHeight());
        }
    }
    close_picker(&picker);
    for (int i = 0; i < scene.image_count; i++) UnloadTexture(scene.images[i].texture);
    free(scene.images); free(scene.sprites); free(scene.strips);
    CloseWindow();
}

int main(int argc, char **argv)
{
    bool check = argc > 1 && !strcmp(argv[1], "--check");
    int first = check ? 2 : 1;
    if (argc > first + 1 || (argc > first && argv[first][0] == '-')) {
        fprintf(stderr, "Usage: %s [--check] [tiles.sexpr]\n", argv[0]);
        return argc == 2 && !strcmp(argv[1], "--help") ? 0 : 2;
    }
    manifest_path = argc > first ? argv[first] : "tiles.sexpr";
    size_t length;
    unsigned char *data = read_file(manifest_path, &length);
    source = data;
    Reader reader = {data, 0, length, NULL, NULL};
    Node *root = element(&reader, 0);
    if (!root) invalid(reader.pos, "%s", reader.error);
    skip(&reader);
    if (reader.pos != length) invalid(reader.pos, "expected exactly one manifest");
    Catalog c = catalog(root);
    char message[MESSAGE_SIZE];
    World world = generate(&c.rules, message);
    if (!world.count) fail("%s: %s", manifest_path, message);
    printf("%dx%d, %d placements, seed %u\n", world.width, world.height, world.count, world.seed);
    if (!check) display(&world, &c);
    free(world.items); free(c.rules.variants); free(c.rules.states);
    free(c.art); free(c.labels); free(c.label_ids);
    free_tree(root); free(data);
    return 0;
}
