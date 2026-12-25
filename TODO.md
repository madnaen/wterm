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
- [ ] **Emoji stress bug:** emojis fail to appear on heavy single-line stress output (`print('🔥 🚀 ✅ ⚡ 🌿 ' * 5000)`), and 3-byte emojis (`✅`, `⚡`) need CoreText fallback too.
- [ ] **Native macOS menu bar (`NSMenu`):** currently only shows SDL's default `Window` menu — add `wterm` (`Settings… Cmd+,`, `Quit Cmd+Q`), `Shell` (`New Window Cmd+N`, `New Tab Cmd+T`), `Edit` (`Copy Cmd+C`, `Paste Cmd+V`, `Clear Cmd+K`), `View` (`Zoom In/Out`).
- [ ] **Scrollback buffer + mouse wheel / trackpad scroll:** currently fixed to the visible `32×120` grid with no scrollback history.
- [ ] **Move core ANSI/grid logic into Wang (`.wg`)** to raise Wang share above `11.1%`.
