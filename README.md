# 🌀 `Torus`

**Rotating wireframe toruses, rendered in your terminal — with real frame pacing, live resize handling, mouse-wheel zoom, and graceful Ctrl-C exit.**

No libraries. No files. No GPU. Just C, trigonometry, a z-buffer made of characters, the kernel's monotonic clock, and xterm's extended mouse protocol.

```
        .-==+*#%@%-:
      .*#@@@@@@@@@@#*-.
     +##%%@**++***%##+.
    :+#@*+-:.  .:-+*@#+.
    .-+@*+-:..:-+*@#+-.
     -+##%%@**++***%##+
      .*#@@@@@@@@@@#*-.
        .-==+*#%@%-:
```

---

## Why it's cool

| Feature | How |
|---|---|
| **True frame pacing** | Anchored `CLOCK_MONOTONIC` schedule + `nanosleep` — drift-corrected, no busy-spin, drops frames instead of stuttering |
| **Correct occlusion** | Per-cell depth buffer: the small ring passes *in front of* and *behind* the big one, every frame |
| **Depth shading** | Brightness ramp `" .:-=+*#%@"` maps distance to character density |
| **Live terminal resize** | `SIGWINCH` + `TIOCGWINSZ` — geometry reflows to the new window size on the next frame |
| **Mouse-wheel zoom** | xterm extended mouse mode (`?1006;1015`) — wheel up/down scales the camera distance, clamped so the projection never divides by zero |
| **Graceful Ctrl-C** | Signal flags, loop exits between frames, termios restored, cursor unhidden, screen cleared |
| **Runs forever** | Only signals stop it; `long` frame counter won't overflow for 10+ years at 20 fps |

## Build & run

```bash
gcc torus.c -lm -O2
./torus
```

- **Ctrl-C** (or Ctrl-\) → clean exit. Cursor returns, screen clears.
- **Mouse wheel / arrow keys `↑`/`↓`** → zoom in/out. Each notch moves the camera *and* shrinks/grows the rings: up zooms toward a screen-filling close-up, down toward a small dot. Camera distance spans 2–400 units, scene scale spans 0.08–6×.
- Resize the window mid-animation → scene adapts instantly.
- Works in any ANSI terminal on Linux/macOS. Needs a tty; piped output falls back to 78×24 and zoom stays inert.

## How it works

1. **Geometry** — `torus()` samples points on a torus surface via two angles (major ring, tube), rotated about X and Y axes per frame.
2. **Perspective** — pinhole projection: scale by `zdepth / (z + zdepth)`, so near geometry grows. The wheel adjusts `zdepth`; the same factor drives shading, so zoom brightens/darkens consistently.
3. **Rasterization** — each projected point writes into a character canvas; the z-buffer keeps only the nearest point per cell.
4. **Pacing** — frame deadlines are scheduled *ahead* of rendering; sleep consumes only the remaining budget, so slow frames never accumulate lag.
5. **Signals** — handlers set flags only (async-signal-safe); all cleanup runs in normal control flow after the loop.
6. **Mouse & keys** — extended mouse mode sends wheel clicks as `\x1b[<button;x;yM` (press) / `m` (release) sequences on stdin; raw mode with `VMIN=0` makes `read()` non-blocking, polled once per frame. A persistent buffer keeps partial sequences across frames so events split across reads are never lost. Buttons 64/65 are wheel up/down; coordinates are ignored since zoom is direction-only. Arrow-key sequences `ESC [ A` / `ESC [ B` map to the same zoom — GNOME Terminal converts wheel events into these, which is why scrolling works there.

## Tuning knobs

| Constant | Default | Effect |
|---|---|---|
| `FPS` | 20.0 | frame rate; raise for smoother motion, lower for cheap CPUs |
| `ZDEPTH_INIT` | 10.0 | starting camera distance — bigger = flatter perspective |
| `ZDEPTH_MIN` / `ZDEPTH_MAX` | 2.0 / 400 | camera range: min keeps the camera outside the scene (no divide-by-zero), max flattens perspective |
| `SCALE_INIT` | 1.0 | starting scene size |
| `SCALE_MIN` / `SCALE_MAX` | 0.08 / 6.0 | real zoom-out/zoom-in: rings shrink to a dot / grow past the screen edge. Camera distance alone saturates (the perspective factor plateaus), so scale is what makes each notch visibly move |
| wheel factors `0.85` / `1.18` | — | zoom step per click; lower = punchier zoom-in, higher = gentler zoom-out |
| loop bounds `60/18` | — | wireframe density: more samples = denser rings |
| `ramp` | `" .:-=+*#%@"` | swap for Braille blocks `⣿⣶⣄⡀` for smoother shading |

## Ideas to steal

- Pan with mouse drag (buttons 0/1 in the same sequences carry x;y coordinates).
- Color: map depth to ANSI 256-color gradients instead of the ramp.
- Ship it as a terminal screensaver (`torus` in your `.bashrc` exit hook).

## Design notes

- **Fixed canvas, clamped size** — `canvas[200][400]` bounds every write; pathological pseudo-terminals (CI runners with 10,000 columns) clamp safely instead of overflowing.
- **No `SA_RESTART`** — Ctrl-C interrupts `nanosleep` with `EINTR`, so exit lands within milliseconds, not a frame late.
- **Mouse mode is tty-gated and symmetric** — `?1006;1015h` is only sent when stdin is a tty (never blocks on redirected input), and `restore_terminal()` sends the matching `l` code so the terminal is left exactly as found.
- **Alternate screen is required for mouse reporting** — GNOME Terminal, kitty, Windows Terminal and others gate wheel-event reporting on the app being in the alternate screen (`?1049h`). Without it, scrolling stays a scrollback action: you scroll *history*, no events are sent, zoom does nothing. The program enters `?1049h` at startup and exits with `?1049l`, which also restores your shell history untouched on exit.
- **Startup drain for mouse mode** — enabling `?1006;1015` makes some terminals reply on stdin; raw-mode input is drained at startup (with a 20 ms window) so those replies can't be misparsed as wheel events. Ctrl-C is handled with `TCSANOW` (no flush), and signal handlers are installed *before* any termios change, so keystrokes typed during startup are never discarded.
- **Malformed sequences are consumed** — every byte through an `M`/`m` terminator is marked processed even if the sequence is malformed, so junk can't accumulate in the buffer; split sequences complete on the next frame.
- **Zoom requires terminal support** — xterm, GNOME Terminal, kitty, iTerm2, Windows Terminal, WezTerm all send wheel events; the plain Linux console, `TERM=dumb`, and most IDE output panes (stdin redirected) do not. Diagnose in 10 seconds: run `cat -v` in your terminal and scroll — if no `^[[<64;...M` appears, no program-side fix exists; switch terminals.
- **One exit path** — every stop condition funnels through `while (!stop)` → `restore_terminal()`. Single thing to test: press Ctrl-C, confirm the shell behaves.

## License

MIT — do whatever you want with it.
