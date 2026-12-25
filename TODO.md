# wterm Roadmap & Known Issues

## Measured Benchmarks (Apple Silicon macOS)

| Benchmark | `wterm` (`54 KB`) | Terminal.app (`2.36 MB`) | Ghostty (`43.07 MB`) |
| :--- | :--- | :--- | :--- |
| `seq 1 100000` (plain text) | **`0.130 s`** | `0.159 s` | `0.207 s` |
| `yes ... \| head -n 50000` | **`0.107 s`** | `0.146 s` | **`0.100 s`** |
| 50k lines ANSI 256-color | **`0.162 s` avg** (`0.100 s` peak) | `0.191 s` | **`0.106 s`** |
| 25k color emoji stress | `0.160 s` | `0.073 s` | **`0.038 s`** |
| Binary size | **`54 KB`** | `2.36 MB` | `43.07 MB` |
| Live RAM (RSS) | **`76.7 MB`** | **`18.4 MB`** | `99.3 MB` |

## Known Issues / Next TODO
- [x] **Emoji stress bug:** cached `CTFontRef` in CoreText, bumped glyph cache to `4096` slots (`32` probes), and added 3-byte emoji fallback (`U+2600..U+27BF`, `U+2300..U+23FF`, `U+2B00..U+2BFF` for `✅`, `⚡`, etc.).
- [x] **Native macOS menu bar (`NSMenu`):** added `src/wterm_menu_macos.m` with `wterm` (`Settings… Cmd+,`, `Quit Cmd+Q`), `Shell` (`New Window Cmd+N`, `New Tab Cmd+T`), `Edit` (`Copy Cmd+C`, `Paste Cmd+V`, `Clear Cmd+K`), `View` (`Zoom In/Out`).
- [x] **Scrollback buffer + mouse wheel / trackpad scroll:** added `1000`-line ring buffer with `SDL_MOUSEWHEEL` support and auto-snap to live bottom on input/output.
- [x] **Move core ANSI/grid logic into Wang (`.wg`):** moved `ansi256_rgb()` (256-color palette) and `is_emoji_bytes()` (UTF-8 3-byte/4-byte emoji detection) into `src/main.wg` and call them directly from `wterm_pty.c`.
