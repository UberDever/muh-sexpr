# Isometric city generator

A street planner lays out blocks and reserves space for forests and lakes. Wave Function Collapse fills the map by matching tile edges and fitting building footprints. Edit `tiles.sexpr` to change the rules. Export and Import use muh-sexpr to save and restore the resulting placements.

With raylib installed, run these commands from this directory:

```sh
cc -std=c11 -O2 main.c -o wfc $(pkg-config --cflags --libs raylib) -lm
./wfc
```

Drag to pan, scroll to zoom, or click **Reroll** for another city. The SimCity 2000 sprites are in `tiles/`.
