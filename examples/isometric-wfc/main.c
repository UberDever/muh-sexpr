/*
 * Isometric tiled Wave Function Collapse viewer, C11 / raylib 5.5+.
 * cc -std=c11 -O2 -Wall -Wextra main.c -o wfc $(pkg-config --cflags --libs raylib) -lm
 * ./wfc [tiles.sexpr]       ./wfc --check [tiles.sexpr]   (no display or art needed)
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
#include <raylib.h>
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

static Node *element(Reader *r, int depth)
{
    skip(r);
    size_t start = r->pos;
    if (depth > 64 || start == r->end) invalid(start, "expected element or nesting too deep");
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
            tail = &(*tail)->next;
            skip(r);
        }
        if (r->pos == r->end) invalid(start, "unclosed group");
        r->pos++;
    } else if (c == '[') {
        size_t header = ++r->pos;
        while (r->pos < r->end && data[r->pos] != ']') {
            if (white(data[r->pos])) invalid(start, "whitespace in header");
            r->pos++;
        }
        size_t len = r->pos - header;
        if (!len || r->pos == r->end) invalid(start, "invalid chunk header");
        r->pos++;
        unsigned char kind = data[header + len - 1];
        bool sized = len > 1 && (kind == 'B' || kind == 'E');
        for (size_t j = 0; sized && j < len - 1; j++)
            sized = data[header + j] >= '0' && data[header + j] <= '9';
        if (sized) {
            size_t n = 0;
            for (size_t j = 0; j < len - 1; j++) {
                unsigned digit = data[header + j] - '0';
                if (n > (SIZE_MAX - digit) / 10) invalid(start, "chunk length overflow");
                n = n * 10 + digit;
            }
            if (n > r->end - r->pos) invalid(start, "chunk exceeds enclosing span");
            if (kind == 'E') {
                Reader sub = {data, r->pos, r->pos + n};
                free(node);
                node = element(&sub, depth + 1);
                skip(&sub);
                if (sub.pos != sub.end) invalid(start, "expected one sized element");
            } else node->text = chunk(data + r->pos, n, start);
            r->pos += n;
        } else {
            size_t payload = r->pos;
            while (len <= r->end - r->pos && memcmp(data + r->pos, data + header, len)) r->pos++;
            if (len > r->end - r->pos) invalid(start, "missing closing sentinel");
            node->text = chunk(data + payload, r->pos - payload, start);
            r->pos += len;
        }
    } else {
        while (r->pos < r->end && !white(data[r->pos]) && !strchr("()[]#", data[r->pos]))
            r->pos++;
        if (r->pos == start) invalid(start, "unexpected byte");
        node->text = chunk(data + start, r->pos - start, start);
    }
    if (tag && node->tag) invalid(start, "multiple sigils");
    if (tag) node->tag = tag;
    return node;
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
} Variant;
enum Habitat { CITY, CLEARING, FOREST, LAKE };
typedef struct {
    int variant, x, y, socket[DIRS];
    enum Habitat habitat;
    double weight, wlogw;
} State;
typedef struct {
    int width, height, boundary, socket_count;
    int road_socket, block_size[2];
    int water_socket, forest_percent, lake_percent;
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
    const char *keys[] = {"turn", "image", "anchor", "rect"};
    Node *v[4] = {0};
    fields(view, keys, v, 4, 0);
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
    Variant var = {id, angle, q % 2 ? h : w, q % 2 ? w : h};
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
    const char *keys[] = {"id", "footprint", "weight", "edges", "habitat"};
    Node *v[5] = {0};
    fields(tile, keys, v, 5, 'v');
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
    int start = c->rules.state_count;
    unsigned turns = 0;
    for (Node *n = tile->child; n; n = n->next)
        if (n->tag == 'v') add_view(c, n, id, wh[0], wh[1], edge, mass / views, &turns);
    for (int k = start; k < c->rules.state_count; k++) c->rules.states[k].habitat = habitat;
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
        const char *street_keys[] = {"socket", "block-size"};
        Node *options[2] = {0};
        fields(v[6], street_keys, options, 2, 0);
        const char *label = word(need(options[0], v[6], "socket"));
        for (int i = 0; i < c.label_count; i++)
            if (!strcmp(c.labels[i], label)) c.rules.road_socket = c.label_ids[i];
        if (!c.rules.road_socket) invalid(options[0]->at, "no tile has socket '%s'", label);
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
        const char *park_keys[] = {"forest-percent", "lake-percent", "water-socket"};
        Node *options[3] = {0};
        fields(v[8], park_keys, options, 3, 0);
        for (int i = 0; i < 3; i++) need(options[i], v[8], park_keys[i]);
        Rules *r = &c.rules;
        if (!r->road_socket) invalid(v[8]->at, "parks require street blocks");
        r->forest_percent = (int)integer(options[0], 0, 100);
        r->lake_percent = (int)integer(options[1], 0, 100);
        if (r->forest_percent + r->lake_percent > 100)
            invalid(v[8]->at, "park percentages exceed 100");
        const char *water = word(options[2]);
        for (int i = 0; i < c.label_count; i++)
            if (!strcmp(c.labels[i], water)) r->water_socket = c.label_ids[i];
        if (!r->water_socket || r->water_socket == r->road_socket)
            invalid(options[2]->at, "expected a water socket distinct from the street socket");
        bool present[LAKE + 1] = {0};
        for (int i = 0; i < r->state_count; i++) present[r->states[i].habitat] = true;
        if (((r->forest_percent || r->lake_percent) && !present[CLEARING]) ||
            (r->forest_percent && !present[FOREST]) || (r->lake_percent && !present[LAKE]))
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

typedef struct { int x, y, w, h; } Block;
typedef struct { unsigned char habitat, water; } ParkCell;
typedef struct {
    unsigned char *streets;
    Block *blocks;
    size_t count, capacity;
    ParkCell *parks;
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
        if (r->water_socket && w >= 5 && h >= 5) {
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

static void plan_streets(const Rules *r, Plan *plan)
{
    if (!r->road_socket) return;
    plan->streets = zero((size_t)r->width * r->height, 1);
    int min = r->block_size[0];
    if (r->width < min + 2 || r->height < min + 2) return;
    int left = r->width >= min + 4, top = r->height >= min + 4;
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
static void plant_park(const Rules *r, Plan *plan, Block b, bool pond, uint32_t *rng)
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
                if (!bank && radius2 <= 1) cover = LAKE;
            } else if (radius2 < 0.64 || (radius2 < 1.45 && random32(rng) % 100 < 67)) {
                cover = FOREST;
            }
            plan->parks[(b.y + y) * r->width + b.x + x].habitat = cover;
        }
    }
}

static void plan_parks(const Rules *r, Plan *plan)
{
    if (!r->water_socket) return;
    plan->parks = zero((size_t)r->width * r->height, sizeof *plan->parks);
    uint32_t rng = r->seed ^ UINT32_C(0xa6c82d91);
    size_t lakes = (plan->count * r->lake_percent + 50) / 100;
    size_t total = (plan->count * (r->lake_percent + r->forest_percent) + 50) / 100;
    for (size_t i = 0; i < total; i++) {
        size_t pick = i + random32(&rng) % (plan->count - i);
        Block selected = plan->blocks[pick];
        plan->blocks[pick] = plan->blocks[i];
        plant_park(r, plan, selected, i < lakes, &rng);
    }
    int offset[] = {-r->width, 1, r->width, -1};
    for (int i = 0; i < r->width * r->height; i++) {
        if (plan->parks[i].habitat != LAKE) continue;
        /* Water always has an enclosing bank, so all four neighbors exist. */
        for (int d = 0; d < DIRS; d++)
            if (plan->parks[i + offset[d]].habitat == LAKE) plan->parks[i].water |= 1u << d;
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

static void initialize(Solver *s, const Rules *r, const Plan *plan)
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
    for (int k = 0; k < states; k++) {
        for (int d = 0; d < DIRS; d++) {
            int socket = r->states[k].socket[d];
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
            if (plan->streets && road_mask[k] != plan->streets[i]) fits = false;
            if (plan->parks) {
                ParkCell cell = plan->parks[i];
                bool in_habitat = cell.habitat == CITY ? p->habitat <= CLEARING : p->habitat == cell.habitat;
                if (!in_habitat || water_mask[k] != cell.water) fits = false;
            }
            if (r->boundary)
                for (int d = 0; d < DIRS; d++)
                    if (rim[d] && p->socket[d] != r->boundary) fits = false;
            s->allowed[(size_t)i * states + k] = fits;
        }
        refresh(s, i);
        if (!s->cell[i].options && plan->streets)
            fail("%s: no tile fits the plan at (%d,%d), road mask %u, water mask %u",
                 manifest_path, x, y, (unsigned)plan->streets[i],
                 plan->parks ? (unsigned)plan->parks[i].water : 0u);
        enqueue(s, i);
    }
    free(road_mask); free(water_mask);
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

static World generate(const Rules *r)
{
    Solver s;
    Plan plan = {0};
    plan_streets(r, &plan);
    plan_parks(r, &plan);
    initialize(&s, r, &plan);
    free(plan.streets); free(plan.blocks); free(plan.parks);
    unsigned failures = 0;
    for (;;) {
        if (!propagate(&s)) {
            if (!s.depth) fail("%s: no tiling satisfies the map dimensions and edge rules", manifest_path);
            if (++failures > 100000) fail("%s: search limit reached after 100000 backtracks (seed %u)",
                                          manifest_path, r->seed);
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
    for (int i = 0; i < s.cells; i++) {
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
static Scene make_scene(const World *world, const Catalog *c)
{
    Scene scene = {0};
    load_sprites(&scene, c);
    double half_w = c->diamond[0] * 0.5, half_h = c->diamond[1] * 0.5;
    double xmin = DBL_MAX, ymin = DBL_MAX, xmax = -DBL_MAX, ymax = -DBL_MAX;
    if (c->ground_variant >= 0) {
        Sprite base = scene.sprites[c->ground_variant];
        xmin = (1 - world->height) * half_w - base.anchor.x;
        xmax = (world->width - 1) * half_w - base.anchor.x + base.source.width;
        ymin = 2 * half_h - base.anchor.y;
        ymax = (world->width + world->height) * half_h - base.anchor.y + base.source.height;
    }
    for (int i = 0; i < world->count; i++) {
        Placement p = world->items[i];
        int vi = 0;
        for (; vi < c->rules.variant_count; vi++) {
            const Variant *v = &c->rules.variants[vi];
            if (v->turn == p.turn && !strcmp(v->id, p.tile_id)) break;
        }
        if (vi == c->ground_variant) continue;  /* Already drawn in the ground pass. */
        if (vi == c->rules.variant_count) fail("Unknown placement '%s' turn %d", p.tile_id, p.turn);
        const Variant *v = &c->rules.variants[vi];
        Sprite art = scene.sprites[vi];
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
            scene.strips = grow(scene.strips, &scene.strip_cap, scene.strip_count + 1, sizeof *scene.strips);
            scene.strips[scene.strip_count++] = (Strip){col, vi, i, depth, src, dst};
        }
    }
    scene.bounds = (Rectangle){xmin, ymin, xmax - xmin, ymax - ymin};
    if (scene.strip_count) qsort(scene.strips, scene.strip_count, sizeof *scene.strips, strip_order);
    return scene;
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

static void update_camera(Camera2D *cam, Rectangle bounds)
{
    int w = GetScreenWidth(), h = GetScreenHeight();
    if (w < 1 || h < 1) return;
    cam->offset = (Vector2){w * 0.5f, h * 0.5f};
    float dt = fminf(GetFrameTime(), 0.1f);
    if (IsMouseButtonDown(MOUSE_BUTTON_LEFT) && !IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        Vector2 delta = GetMouseDelta();
        cam->target.x -= delta.x / cam->zoom;
        cam->target.y -= delta.y / cam->zoom;
    }
    float min_zoom = fminf(0.1f, 0.5f * fit_zoom(bounds, w, h));
    float wheel = GetMouseWheelMove();
    if (wheel) zoom_at(cam, GetMousePosition(), powf(1.2f, wheel), min_zoom);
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

static void display(const World *world, const Catalog *c)
{
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT);
    InitWindow(1100, 760, "Isometric WFC | Drag to pan, wheel to zoom | Arrows and +/-");
    if (!IsWindowReady()) fail("raylib could not create a window");
    SetTargetFPS(60);
    Scene scene = make_scene(world, c);
    Camera2D camera = fit_camera(scene.bounds, GetScreenWidth(), GetScreenHeight());
    while (!WindowShouldClose()) {
        update_camera(&camera, scene.bounds);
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
        EndDrawing();
    }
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
    Reader reader = {data, 0, length};
    Node *root = element(&reader, 0);
    skip(&reader);
    if (reader.pos != length) invalid(reader.pos, "expected exactly one manifest");
    Catalog c = catalog(root);
    World world = generate(&c.rules);
    printf("%dx%d, %d placements, seed %u\n", world.width, world.height, world.count, world.seed);
    if (!check) display(&world, &c);
    free(world.items); free(c.rules.variants); free(c.rules.states);
    free(c.art); free(c.labels); free(c.label_ids);
    free_tree(root); free(data);
    return 0;
}
