// Modern GPU-accelerated terminal backend for wterm (Pure Wang + SDL2 + SDL2_ttf + POSIX forkpty + ANSI SGR colors)
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <signal.h>
#include <sys/ioctl.h>
#if defined(__APPLE__)
#include <util.h>
extern unsigned char *wterm_render_emoji_rgba(const char *utf8, int size);
extern void wterm_setup_macos_menu(void);
#else
#include <pty.h>
#endif

#define TERM_ROWS 64
#define TERM_COLS 220
#define SCROLLBACK_LINES 1000
#define MAX_TABS 8
#define TAB_BAR_H 28
#define PAD_X 14
#define PAD_Y 12

typedef struct {
    char utf8[5];
    SDL_Color fg;
    SDL_Color bg;
    int has_bg;
} Cell;

static SDL_Color DEFAULT_FG = { 230, 242, 236, 255 };
static SDL_Color DEFAULT_BG = { 9, 14, 12, 255 };
static SDL_Color CURSOR_FG  = { 52, 211, 153, 255 };

void wterm_set_bg(long long r, long long g, long long b) {
    DEFAULT_BG.r = (Uint8)r; DEFAULT_BG.g = (Uint8)g; DEFAULT_BG.b = (Uint8)b;
}
void wterm_set_fg(long long r, long long g, long long b) {
    DEFAULT_FG.r = (Uint8)r; DEFAULT_FG.g = (Uint8)g; DEFAULT_FG.b = (Uint8)b;
}
void wterm_set_cursor(long long r, long long g, long long b) {
    CURSOR_FG.r = (Uint8)r; CURSOR_FG.g = (Uint8)g; CURSOR_FG.b = (Uint8)b;
}
static void load_font(int size);
static void sync_pty_size(void);
void wterm_set_font_size(long long sz) { load_font((int)sz); sync_pty_size(); }

static SDL_Window *g_win = NULL;
static SDL_Renderer *g_ren = NULL;
static TTF_Font *g_font = NULL;
static int g_font_size = 15;
static int g_dpi_scale = 1;
static int g_cell_w = 16;
static int g_cell_h = 34;
static int g_master_fd = -1;
static pid_t g_child_pid = -1;

static Cell g_grid[TERM_ROWS][TERM_COLS];
static Cell g_alt_grid[TERM_ROWS][TERM_COLS];
static int g_in_alt = 0;
static int g_alt_saved_row = 0;
static int g_alt_saved_col = 0;
static Cell g_sb[SCROLLBACK_LINES][TERM_COLS];
static int g_rows = 32;
static int g_cols = 120;
static int g_sb_head = 0;
static int g_sb_count = 0;
static int g_scroll_offset = 0;
static int g_quit_req = 0;
static int g_cur_row = 0;
static int g_cur_col = 0;
static int g_cursor_visible = 1;
static int g_sel_active = 0, g_selecting = 0;
static int g_sel_r0 = 0, g_sel_c0 = 0, g_sel_r1 = 0, g_sel_c1 = 0;
static int g_dirty = 1;
static Uint32 g_last_blink = 0;
static SDL_Color g_fg;
static SDL_Color g_bg;
static int g_has_bg = 0;

static int g_esc_state = 0; // 0=normal, 1=ESC, 2=CSI, 3=OSC
static char g_csi_buf[128];
static int g_csi_len = 0;
static char g_utf8_buf[5];
static int g_utf8_need = 0;
static int g_utf8_len = 0;

typedef struct {
    int master_fd;
    pid_t child_pid;
    Cell grid[TERM_ROWS][TERM_COLS];
    Cell sb[SCROLLBACK_LINES][TERM_COLS];
    int sb_head, sb_count, scroll_offset;
    int cur_row, cur_col;
    SDL_Color fg, bg;
    int has_bg;
    int esc_state;
    char csi_buf[128];
    int csi_len;
    char utf8_buf[5];
    int utf8_need, utf8_len;
    int sel_active, selecting, sel_r0, sel_c0, sel_r1, sel_c1;
    char label[24];
} TermTab;

static TermTab *g_tabs[MAX_TABS];
static int g_tab_count = 0;
static int g_tab_active = 0;

static int tab_bar_px(void) {
    return (g_tab_count > 1) ? (TAB_BAR_H * g_dpi_scale) : 0;
}

static void tab_save(int idx) {
    if (idx < 0 || idx >= MAX_TABS || !g_tabs[idx]) return;
    TermTab *t = g_tabs[idx];
    t->master_fd = g_master_fd;
    t->child_pid = g_child_pid;
    memcpy(t->grid, g_grid, sizeof(g_grid));
    memcpy(t->sb, g_sb, sizeof(g_sb));
    t->sb_head = g_sb_head; t->sb_count = g_sb_count; t->scroll_offset = g_scroll_offset;
    t->cur_row = g_cur_row; t->cur_col = g_cur_col;
    t->fg = g_fg; t->bg = g_bg; t->has_bg = g_has_bg;
    t->esc_state = g_esc_state;
    memcpy(t->csi_buf, g_csi_buf, sizeof(g_csi_buf)); t->csi_len = g_csi_len;
    memcpy(t->utf8_buf, g_utf8_buf, sizeof(g_utf8_buf));
    t->utf8_need = g_utf8_need; t->utf8_len = g_utf8_len;
    t->sel_active = g_sel_active; t->selecting = g_selecting;
    t->sel_r0 = g_sel_r0; t->sel_c0 = g_sel_c0; t->sel_r1 = g_sel_r1; t->sel_c1 = g_sel_c1;
}

static void tab_load(int idx) {
    if (idx < 0 || idx >= MAX_TABS || !g_tabs[idx]) return;
    TermTab *t = g_tabs[idx];
    g_master_fd = t->master_fd;
    g_child_pid = t->child_pid;
    memcpy(g_grid, t->grid, sizeof(g_grid));
    memcpy(g_sb, t->sb, sizeof(g_sb));
    g_sb_head = t->sb_head; g_sb_count = t->sb_count; g_scroll_offset = t->scroll_offset;
    g_cur_row = t->cur_row; g_cur_col = t->cur_col;
    g_fg = t->fg; g_bg = t->bg; g_has_bg = t->has_bg;
    g_esc_state = t->esc_state;
    memcpy(g_csi_buf, t->csi_buf, sizeof(g_csi_buf)); g_csi_len = t->csi_len;
    memcpy(g_utf8_buf, t->utf8_buf, sizeof(g_utf8_buf));
    g_utf8_need = t->utf8_need; g_utf8_len = t->utf8_len;
    g_sel_active = t->sel_active; g_selecting = t->selecting;
    g_sel_r0 = t->sel_r0; g_sel_c0 = t->sel_c0; g_sel_r1 = t->sel_r1; g_sel_c1 = t->sel_c1;
}

static int spawn_pty_session(int *out_fd, pid_t *out_pid) {
    struct winsize ws = { (unsigned short)g_rows, (unsigned short)g_cols, 0, 0 };
    pid_t pid = forkpty(out_fd, NULL, NULL, &ws);
    if (pid == 0) {
        const char *home = getenv("HOME");
        if (home && *home) (void)chdir(home);
        const char *sh = getenv("SHELL");
        if (!sh || !*sh) sh = "/bin/sh";
        setenv("TERM", "xterm-256color", 1);
        if (!getenv("LANG") || !*getenv("LANG")) setenv("LANG", "en_US.UTF-8", 1);
        if (!getenv("LC_ALL") || !*getenv("LC_ALL")) setenv("LC_ALL", "en_US.UTF-8", 1);
        execl(sh, sh, (char *)NULL);
        _exit(127);
    }
    if (*out_fd >= 0) {
        int fl = fcntl(*out_fd, F_GETFL, 0);
        fcntl(*out_fd, F_SETFL, fl | O_NONBLOCK);
    }
    *out_pid = pid;
    return (*out_fd >= 0) ? 0 : -1;
}

static void tab_switch(int idx) {
    if (idx < 0 || idx >= g_tab_count || idx == g_tab_active) return;
    tab_save(g_tab_active);
    g_tab_active = idx;
    tab_load(g_tab_active);
    sync_pty_size();
    g_dirty = 1;
}

extern long long wg_fn_ansi256_rgb(long long n);
extern long long wg_fn_is_emoji_bytes(long long b0, long long b1, long long b2);
extern long long wg_fn_clamp_cursor(long long v, long long max_val);
extern long long wg_fn_next_tab_col(long long col, long long max_cols);
extern long long wg_fn_sgr_to_ansi_idx(long long code);

static SDL_Color ansi256(int n) {
    long long rgb = wg_fn_ansi256_rgb((long long)n);
    SDL_Color c = { (Uint8)((rgb >> 16) & 0xFF), (Uint8)((rgb >> 8) & 0xFF), (Uint8)(rgb & 0xFF), 255 };
    return c;
}

static void apply_sgr(const char *params) {
    if (!params[0]) { g_fg = DEFAULT_FG; g_bg = DEFAULT_BG; g_has_bg = 0; return; }
    int vals[32]; int nv = 0;
    const char *p = params;
    while (*p && nv < 32) {
        int v = 0;
        while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; }
        vals[nv++] = v;
        if (*p == ';') p++; else break;
    }
    for (int i = 0; i < nv; i++) {
        int v = vals[i];
        if (v == 0) { g_fg = DEFAULT_FG; g_bg = DEFAULT_BG; g_has_bg = 0; }
        else if (v == 39) g_fg = DEFAULT_FG;
        else if (v == 49) { g_bg = DEFAULT_BG; g_has_bg = 0; }
        else if (v >= 30 && v <= 37) g_fg = ansi256((int)wg_fn_sgr_to_ansi_idx(v));
        else if (v >= 90 && v <= 97) g_fg = ansi256((int)wg_fn_sgr_to_ansi_idx(v));
        else if (v >= 40 && v <= 47) { g_bg = ansi256((int)wg_fn_sgr_to_ansi_idx(v)); g_has_bg = 1; }
        else if (v >= 100 && v <= 107) { g_bg = ansi256((int)wg_fn_sgr_to_ansi_idx(v)); g_has_bg = 1; }
        else if (v == 38 && i + 2 < nv && vals[i + 1] == 5) { g_fg = ansi256(vals[i + 2]); i += 2; }
        else if (v == 48 && i + 2 < nv && vals[i + 1] == 5) { g_bg = ansi256(vals[i + 2]); g_has_bg = 1; i += 2; }
        else if (v == 38 && i + 4 < nv && vals[i + 1] == 2) {
            g_fg.r = (Uint8)vals[i + 2]; g_fg.g = (Uint8)vals[i + 3]; g_fg.b = (Uint8)vals[i + 4]; g_fg.a = 255; i += 4;
        } else if (v == 48 && i + 4 < nv && vals[i + 1] == 2) {
            g_bg.r = (Uint8)vals[i + 2]; g_bg.g = (Uint8)vals[i + 3]; g_bg.b = (Uint8)vals[i + 4]; g_bg.a = 255; g_has_bg = 1; i += 4;
        }
    }
}

#define GLYPH_CACHE_CAP 4096

typedef struct {
    char utf8[5];
    Uint32 fg_key;
    SDL_Texture *tex;
    int w;
    int h;
    int used;
} GlyphCache;

static GlyphCache g_cache[GLYPH_CACHE_CAP];

static void cache_clear(void) {
    for (int i = 0; i < GLYPH_CACHE_CAP; i++) {
        if (g_cache[i].tex) SDL_DestroyTexture(g_cache[i].tex);
        g_cache[i].tex = NULL;
        g_cache[i].used = 0;
    }
}

static GlyphCache *cache_get(const char *utf8, SDL_Color fg, int is_emoji) {
    Uint32 key = is_emoji ? 0xFFFFFFFFu : (((Uint32)fg.r << 16) | ((Uint32)fg.g << 8) | (Uint32)fg.b);
    unsigned h = 2166136261u;
    for (const char *p = utf8; *p; p++) { h ^= (unsigned char)*p; h *= 16777619u; }
    h ^= key;
    int idx = (int)(h % GLYPH_CACHE_CAP);
    for (int probe = 0; probe < 32; probe++) {
        GlyphCache *e = &g_cache[(idx + probe) % GLYPH_CACHE_CAP];
        if (!e->used) {
            SDL_Texture *tex = NULL;
            int w = 0, ht = 0;
#if defined(__APPLE__)
            if (is_emoji) {
                int esz = g_cell_h;
                unsigned char *rgba = wterm_render_emoji_rgba(utf8, esz);
                if (rgba) {
                    SDL_Surface *es = SDL_CreateRGBSurfaceFrom(rgba, esz, esz, 32, esz * 4,
                                                               0x000000FF, 0x0000FF00, 0x00FF0000, 0xFF000000);
                    if (es) { tex = SDL_CreateTextureFromSurface(g_ren, es); w = esz; ht = esz; SDL_FreeSurface(es); }
                    free(rgba);
                }
            }
#endif
            if (!tex && g_font) {
                SDL_Surface *surf = TTF_RenderUTF8_Blended(g_font, utf8, fg);
                if (surf) { tex = SDL_CreateTextureFromSurface(g_ren, surf); w = surf->w; ht = surf->h; SDL_FreeSurface(surf); }
            }
            if (!tex) return NULL;
            strncpy(e->utf8, utf8, 4); e->utf8[4] = '\0';
            e->fg_key = key; e->tex = tex; e->w = w; e->h = ht; e->used = 1;
            return e;
        }
        if (e->fg_key == key && strcmp(e->utf8, utf8) == 0) return e;
    }
    return NULL;
}

static void load_font(int size) {
    cache_clear();
    if (size < 10) size = 10;
    if (size > 28) size = 28;
    g_font_size = size;
    if (g_font) TTF_CloseFont(g_font);
    int win_w = 1, out_w = 1;
    if (g_win && g_ren) {
        SDL_GetWindowSize(g_win, &win_w, NULL);
        SDL_GetRendererOutputSize(g_ren, &out_w, NULL);
    }
    g_dpi_scale = (win_w > 0 && out_w > win_w) ? (out_w / win_w) : 1;
    if (g_dpi_scale < 1) g_dpi_scale = 1;
    int px_size = g_font_size * g_dpi_scale;

    char nerd_path[512];
    const char *home = getenv("HOME");
    snprintf(nerd_path, sizeof(nerd_path), "%s/Library/Fonts/HackNerdFontMono-Regular.ttf", home ? home : "");
    const char *candidates[] = {
        nerd_path,
        "/System/Library/Fonts/Menlo.ttc",
        "/System/Library/Fonts/SFNSMono.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        NULL
    };
    g_font = NULL;
    for (int i = 0; candidates[i]; i++) {
        g_font = TTF_OpenFont(candidates[i], px_size);
        if (g_font) break;
    }
    if (g_font) {
        int adv = 0;
        TTF_GlyphMetrics(g_font, 'M', NULL, NULL, NULL, NULL, &adv);
        g_cell_w = adv > 0 ? adv : (px_size * 6) / 10;
        g_cell_h = TTF_FontLineSkip(g_font);
        if (g_cell_h < px_size + 2) g_cell_h = px_size + 4;
    }
}

static void term_clear(void) {
    memset(g_grid, 0, sizeof(g_grid));
    g_cur_row = 0;
    g_cur_col = 0;
    g_scroll_offset = 0;
    g_fg = DEFAULT_FG;
    g_bg = DEFAULT_BG;
    g_has_bg = 0;
    g_dirty = 1;
}

static void term_scroll(void) {
    memcpy(g_sb[g_sb_head], g_grid[0], sizeof(g_grid[0]));
    g_sb_head = (g_sb_head + 1) % SCROLLBACK_LINES;
    if (g_sb_count < SCROLLBACK_LINES) g_sb_count++;
    for (int r = 1; r < g_rows; r++) memcpy(g_grid[r - 1], g_grid[r], sizeof(g_grid[0]));
    memset(g_grid[g_rows - 1], 0, sizeof(g_grid[0]));
    g_cur_row = g_rows - 1;
}

static int is_emoji_utf8(const char *u) {
    return (int)wg_fn_is_emoji_bytes((unsigned char)u[0], (unsigned char)u[1], (unsigned char)u[2]);
}

static void put_utf8_cell(const char *u) {
    int wide = is_emoji_utf8(u);
    if (g_cur_col + (wide ? 2 : 1) > TERM_COLS) {
        g_cur_col = 0;
        if (++g_cur_row >= TERM_ROWS) term_scroll();
    }
    Cell *cell = &g_grid[g_cur_row][g_cur_col++];
    strncpy(cell->utf8, u, 4);
    cell->utf8[4] = '\0';
    cell->fg = g_fg;
    cell->bg = g_bg;
    cell->has_bg = g_has_bg;
    if (wide && g_cur_col < TERM_COLS) {
        Cell *sp = &g_grid[g_cur_row][g_cur_col++];
        sp->utf8[0] = '\0';
        sp->fg = g_fg;
        sp->bg = g_bg;
        sp->has_bg = g_has_bg;
    }
}

static void term_putc(unsigned char c) {
    if (g_esc_state == 1) {
        if (c == '[') { g_esc_state = 2; g_csi_len = 0; g_csi_buf[0] = '\0'; return; }
        if (c == ']') { g_esc_state = 3; return; }
        g_esc_state = 0;
        return;
    }
    if (g_esc_state == 2) {
        if (c >= 0x40 && c <= 0x7E) {
            g_csi_buf[g_csi_len] = '\0';
            if (c == 'm') apply_sgr(g_csi_buf);
            else if (c == 'J') {
                int mode = atoi(g_csi_buf);
                if (mode == 2 || mode == 3) {
                    term_clear();
                } else if (mode == 0) {
                    for (int cc = g_cur_col; cc < TERM_COLS; cc++) g_grid[g_cur_row][cc].utf8[0] = '\0';
                    for (int rr = g_cur_row + 1; rr < TERM_ROWS; rr++) memset(g_grid[rr], 0, sizeof(g_grid[0]));
                }
            }
            else if (c == 'A') {
                int n = atoi(g_csi_buf); if (n < 1) n = 1;
                g_cur_row = (int)wg_fn_clamp_cursor(g_cur_row - n, TERM_ROWS);
            } else if (c == 'B') {
                int n = atoi(g_csi_buf); if (n < 1) n = 1;
                g_cur_row = (int)wg_fn_clamp_cursor(g_cur_row + n, TERM_ROWS);
            } else if (c == 'K') {
                int mode = atoi(g_csi_buf);
                if (mode == 2) {
                    memset(g_grid[g_cur_row], 0, sizeof(g_grid[0]));
                } else if (mode == 1) {
                    for (int cc = 0; cc <= g_cur_col && cc < TERM_COLS; cc++) g_grid[g_cur_row][cc].utf8[0] = '\0';
                } else {
                    for (int cc = g_cur_col; cc < TERM_COLS; cc++) g_grid[g_cur_row][cc].utf8[0] = '\0';
                }
            } else if (c == 'C') {
                int n = atoi(g_csi_buf); if (n < 1) n = 1;
                g_cur_col = (int)wg_fn_clamp_cursor(g_cur_col + n, TERM_COLS);
            } else if (c == 'D') {
                int n = atoi(g_csi_buf); if (n < 1) n = 1;
                g_cur_col = (int)wg_fn_clamp_cursor(g_cur_col - n, TERM_COLS);
            } else if (c == 'G') {
                int col = atoi(g_csi_buf);
                g_cur_col = (int)wg_fn_clamp_cursor(col - 1, TERM_COLS);
            } else if (c == 'P') {
                int n = atoi(g_csi_buf); if (n < 1) n = 1;
                for (int cc = g_cur_col; cc < TERM_COLS; cc++) {
                    if (cc + n < TERM_COLS) g_grid[g_cur_row][cc] = g_grid[g_cur_row][cc + n];
                    else memset(&g_grid[g_cur_row][cc], 0, sizeof(Cell));
                }
            } else if (c == '@') {
                int n = atoi(g_csi_buf); if (n < 1) n = 1;
                for (int cc = TERM_COLS - 1; cc >= g_cur_col; cc--) {
                    if (cc - n >= g_cur_col) g_grid[g_cur_row][cc] = g_grid[g_cur_row][cc - n];
                    else memset(&g_grid[g_cur_row][cc], 0, sizeof(Cell));
                }
            } else if (c == 'X') {
                int n = atoi(g_csi_buf); if (n < 1) n = 1;
                for (int cc = g_cur_col; cc < g_cur_col + n && cc < TERM_COLS; cc++) {
                    memset(&g_grid[g_cur_row][cc], 0, sizeof(Cell));
                }
            } else if (c == 'H' || c == 'f') {
                int row = 1, col = 1;
                sscanf(g_csi_buf, "%d;%d", &row, &col);
                g_cur_row = (int)wg_fn_clamp_cursor(row - 1, TERM_ROWS);
                g_cur_col = (int)wg_fn_clamp_cursor(col - 1, TERM_COLS);
            } else if (c == 'l' && strcmp(g_csi_buf, "?25") == 0) {
                g_cursor_visible = 0;
            } else if (c == 'h' && strcmp(g_csi_buf, "?25") == 0) {
                g_cursor_visible = 1;
            } else if (c == 'h' && strcmp(g_csi_buf, "?1049") == 0) {
                if (!g_in_alt) {
                    memcpy(g_alt_grid, g_grid, sizeof(g_grid));
                    g_alt_saved_row = g_cur_row;
                    g_alt_saved_col = g_cur_col;
                    memset(g_grid, 0, sizeof(g_grid));
                    g_cur_row = 0;
                    g_cur_col = 0;
                    g_in_alt = 1;
                    g_scroll_offset = 0;
                }
            } else if (c == 'l' && strcmp(g_csi_buf, "?1049") == 0) {
                if (g_in_alt) {
                    memcpy(g_grid, g_alt_grid, sizeof(g_grid));
                    g_cur_row = g_alt_saved_row;
                    g_cur_col = g_alt_saved_col;
                    g_in_alt = 0;
                }
            }
            g_esc_state = 0;
        } else if (g_csi_len < 126) {
            g_csi_buf[g_csi_len++] = (char)c;
        }
        return;
    }
    if (g_esc_state == 3) {
        if (c == 0x07 || c == '\\') g_esc_state = 0;
        return;
    }
    if (c == 0x1B) { g_esc_state = 1; return; }
    if (c == '\r') { g_cur_col = 0; return; }
    if (c == '\n') {
        g_cur_col = 0;
        if (++g_cur_row >= TERM_ROWS) term_scroll();
        return;
    }
    if (c == '\b' || c == 127) {
        if (g_cur_col > 0) g_grid[g_cur_row][--g_cur_col].utf8[0] = '\0';
        return;
    }
    if (c == '\t') {
        int next = (int)wg_fn_next_tab_col(g_cur_col, TERM_COLS);
        while (g_cur_col < next && g_cur_col < TERM_COLS) put_utf8_cell(" ");
        return;
    }
    if (c < 32) return;
    if (c < 0x80) {
        char u[2] = { (char)c, '\0' };
        put_utf8_cell(u);
        return;
    }
    if (g_utf8_need == 0) {
        if ((c & 0xE0) == 0xC0) g_utf8_need = 2;
        else if ((c & 0xF0) == 0xE0) g_utf8_need = 3;
        else if ((c & 0xF8) == 0xF0) g_utf8_need = 4;
        else return;
        g_utf8_buf[0] = (char)c;
        g_utf8_len = 1;
    } else if ((c & 0xC0) == 0x80 && g_utf8_len < 4) {
        g_utf8_buf[g_utf8_len++] = (char)c;
        if (g_utf8_len >= g_utf8_need) {
            g_utf8_buf[g_utf8_len] = '\0';
            put_utf8_cell(g_utf8_buf);
            g_utf8_need = 0; g_utf8_len = 0;
        }
    } else {
        g_utf8_need = 0; g_utf8_len = 0;
    }
}

static void sync_pty_size(void);
void wterm_render(void);

static int resize_watch(void *userdata, SDL_Event *ev) {
    (void)userdata;
    if (ev->type == SDL_WINDOWEVENT &&
        (ev->window.event == SDL_WINDOWEVENT_RESIZED || ev->window.event == SDL_WINDOWEVENT_SIZE_CHANGED)) {
        sync_pty_size();
    }
    return 0;
}

long long wterm_init(const char *title, long long w, long long h) {
    term_clear();
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return 1;
    if (TTF_Init() != 0) return 2;
    g_win = SDL_CreateWindow(title ? title : "wterm",
                             SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                             (int)w, (int)h, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!g_win) return 3;
    g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!g_ren) g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_SOFTWARE);
    load_font(15);
    SDL_StartTextInput();

    if (spawn_pty_session(&g_master_fd, &g_child_pid) == 0) {
        g_tabs[0] = (TermTab *)calloc(1, sizeof(TermTab));
        if (g_tabs[0]) {
            snprintf(g_tabs[0]->label, sizeof(g_tabs[0]->label), "Tab 1");
            g_tab_count = 1;
            g_tab_active = 0;
            tab_save(0);
        }
        sync_pty_size();
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    return 0;
}

static void sync_pty_size(void) {
    if (!g_win || !g_ren || g_master_fd < 0 || g_cell_w <= 0 || g_cell_h <= 0) return;
    int out_w = 0, out_h = 0;
    SDL_GetRendererOutputSize(g_ren, &out_w, &out_h);
    int cols = (out_w - 2 * PAD_X * g_dpi_scale) / g_cell_w;
    int rows = (out_h - tab_bar_px() - 2 * PAD_Y * g_dpi_scale) / g_cell_h;
    if (cols < 20) cols = 20;
    if (cols > TERM_COLS) cols = TERM_COLS;
    if (rows < 5) rows = 5;
    if (rows > TERM_ROWS) rows = TERM_ROWS;
    g_cols = cols;
    g_rows = rows;
    struct winsize ws = { (unsigned short)g_rows, (unsigned short)g_cols, 0, 0 };
    ioctl(g_master_fd, TIOCSWINSZ, &ws);
}

static void send_bytes(const char *s, size_t n) {
    if (g_master_fd >= 0 && n > 0) (void)write(g_master_fd, s, n);
}

void wterm_action_new_window(void) {
    if (fork() == 0) {
#if defined(__APPLE__)
        execlp("open", "open", "-n", "/Applications/wterm.app", (char *)NULL);
#endif
        const char *home = getenv("HOME");
        if (home) {
            char bin[512];
            snprintf(bin, sizeof(bin), "%s/.local/bin/wterm", home);
            execl(bin, "wterm", (char *)NULL);
        }
        execlp("wterm", "wterm", (char *)NULL);
        _exit(127);
    }
}

void wterm_action_new_tab(void) {
    if (g_tab_count >= MAX_TABS) return;
    tab_save(g_tab_active);
    TermTab *t = (TermTab *)calloc(1, sizeof(TermTab));
    if (!t) return;
    int fd = -1;
    pid_t pid = -1;
    if (spawn_pty_session(&fd, &pid) != 0) { free(t); return; }
    t->master_fd = fd;
    t->child_pid = pid;
    t->fg = DEFAULT_FG;
    t->bg = DEFAULT_BG;
    snprintf(t->label, sizeof(t->label), "Tab %d", g_tab_count + 1);
    g_tabs[g_tab_count] = t;
    g_tab_active = g_tab_count;
    g_tab_count++;
    tab_load(g_tab_active);
    sync_pty_size();
    g_dirty = 1;
}

void wterm_action_close_tab(void) {
    if (g_tab_count <= 1) { g_quit_req = 1; return; }
    tab_save(g_tab_active);
    TermTab *cur = g_tabs[g_tab_active];
    if (cur) {
        if (cur->child_pid > 0) kill(cur->child_pid, SIGTERM);
        if (cur->master_fd >= 0) close(cur->master_fd);
        free(cur);
    }
    for (int i = g_tab_active; i < g_tab_count - 1; i++) g_tabs[i] = g_tabs[i + 1];
    g_tabs[g_tab_count - 1] = NULL;
    g_tab_count--;
    if (g_tab_active >= g_tab_count) g_tab_active = g_tab_count - 1;
    tab_load(g_tab_active);
    sync_pty_size();
    g_dirty = 1;
}

void wterm_action_prev_tab(void) {
    if (g_tab_count > 1) tab_switch((g_tab_active - 1 + g_tab_count) % g_tab_count);
}

void wterm_action_next_tab(void) {
    if (g_tab_count > 1) tab_switch((g_tab_active + 1) % g_tab_count);
}

void wterm_action_settings(void) {
    const char *home = getenv("HOME");
    if (home) {
        char cmd[640];
        snprintf(cmd, sizeof(cmd),
                 "mkdir -p '%s/.config/wterm' && ([ -f '%s/.config/wterm/wterm.conf' ] || printf 'font_size=14\\nwidth=1080\\nheight=640\\n' > '%s/.config/wterm/wterm.conf') && open -e '%s/.config/wterm/wterm.conf'",
                 home, home, home, home);
        (void)system(cmd);
    }
}

void wterm_action_copy(void) {
    if (!g_sel_active) return;
    int r0 = g_sel_r0, c0 = g_sel_c0, r1 = g_sel_r1, c1 = g_sel_c1;
    if (r0 > r1 || (r0 == r1 && c0 > c1)) { int t = r0; r0 = r1; r1 = t; t = c0; c0 = c1; c1 = t; }
    char out[TERM_ROWS * TERM_COLS * 4 + 64];
    int len = 0;
    for (int r = r0; r <= r1 && len < (int)sizeof(out) - 8; r++) {
        int start = (r == r0) ? c0 : 0;
        int end = (r == r1) ? c1 : TERM_COLS - 1;
        int last_nonempty = start - 1;
        for (int c = start; c <= end; c++) if (g_grid[r][c].utf8[0]) last_nonempty = c;
        for (int c = start; c <= last_nonempty && len < (int)sizeof(out) - 8; c++) {
            const char *u = g_grid[r][c].utf8[0] ? g_grid[r][c].utf8 : " ";
            size_t un = strlen(u);
            memcpy(out + len, u, un); len += (int)un;
        }
        if (r < r1) out[len++] = '\n';
    }
    out[len] = '\0';
    SDL_SetClipboardText(out);
    g_sel_active = 0;
    g_dirty = 1;
}

void wterm_action_paste(void) {
    char *cb = SDL_GetClipboardText();
    if (cb) { send_bytes(cb, strlen(cb)); SDL_free(cb); }
}

void wterm_action_clear(void) { term_clear(); }
void wterm_action_zoom_in(void) { load_font(g_font_size + 1); sync_pty_size(); g_dirty = 1; }
void wterm_action_zoom_out(void) { load_font(g_font_size - 1); sync_pty_size(); g_dirty = 1; }
void wterm_action_quit(void) { g_quit_req = 1; }

long long wterm_poll(void) {
    if (g_quit_req) return 1;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) return 1;
        if (ev.type == SDL_MOUSEWHEEL) {
            int dy = ev.wheel.y;
            if (dy == 0 && ev.wheel.preciseY != 0.0f) {
                dy = (ev.wheel.preciseY > 0.0f) ? 1 : -1;
            }
            if (dy != 0) {
                g_scroll_offset += dy * 3;
                if (g_scroll_offset < 0) g_scroll_offset = 0;
                if (g_scroll_offset > g_sb_count) g_scroll_offset = g_sb_count;
                g_dirty = 1;
            }
        }
        if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
            sync_pty_size();
        }
        if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
            int tb_h = tab_bar_px();
            int mx = ev.button.x * g_dpi_scale;
            int my = ev.button.y * g_dpi_scale;
            if (tb_h > 0 && my < tb_h && g_win && g_ren) {
                int out_w = 0;
                SDL_GetRendererOutputSize(g_ren, &out_w, NULL);
                int tw = out_w / g_tab_count;
                if (tw > 0) tab_switch(mx / tw);
                continue;
            }
            int col = (mx - PAD_X * g_dpi_scale) / g_cell_w;
            int row = (my - tb_h - PAD_Y * g_dpi_scale) / g_cell_h;
            if (col < 0) col = 0; if (col >= TERM_COLS) col = TERM_COLS - 1;
            if (row < 0) row = 0; if (row >= TERM_ROWS) row = TERM_ROWS - 1;
            g_sel_r0 = g_sel_r1 = row; g_sel_c0 = g_sel_c1 = col;
            g_selecting = 1; g_sel_active = 0; g_dirty = 1;
        }
        if (ev.type == SDL_MOUSEMOTION && g_selecting) {
            int col = (ev.motion.x * g_dpi_scale - PAD_X * g_dpi_scale) / g_cell_w;
            int row = (ev.motion.y * g_dpi_scale - tab_bar_px() - PAD_Y * g_dpi_scale) / g_cell_h;
            if (col < 0) col = 0; if (col >= TERM_COLS) col = TERM_COLS - 1;
            if (row < 0) row = 0; if (row >= TERM_ROWS) row = TERM_ROWS - 1;
            g_sel_r1 = row; g_sel_c1 = col;
            g_sel_active = (g_sel_r0 != g_sel_r1 || g_sel_c0 != g_sel_c1);
            g_dirty = 1;
        }
        if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) {
            g_selecting = 0;
        }
        if (ev.type == SDL_TEXTINPUT) { g_scroll_offset = 0; send_bytes(ev.text.text, strlen(ev.text.text)); }
        if (ev.type == SDL_KEYDOWN) {
            SDL_Keycode k = ev.key.keysym.sym;
            SDL_Keymod m = ev.key.keysym.mod;
            if ((m & KMOD_GUI) && k == SDLK_c) wterm_action_copy();
            else if ((m & KMOD_GUI) && k == SDLK_v) wterm_action_paste();
            else if ((m & KMOD_GUI) && (k == SDLK_EQUALS || k == SDLK_PLUS)) wterm_action_zoom_in();
            else if ((m & KMOD_GUI) && k == SDLK_MINUS) wterm_action_zoom_out();
            else if ((m & KMOD_GUI) && k == SDLK_k) wterm_action_clear();
            else if ((m & KMOD_GUI) && k == SDLK_q) return 1;
            else if ((m & KMOD_GUI) && k == SDLK_n) wterm_action_new_window();
            else if ((m & KMOD_GUI) && k == SDLK_t) wterm_action_new_tab();
            else if ((m & KMOD_GUI) && k == SDLK_w) wterm_action_close_tab();
            else if ((m & KMOD_GUI) && (m & KMOD_SHIFT) && k == SDLK_LEFTBRACKET) wterm_action_prev_tab();
            else if ((m & KMOD_GUI) && (m & KMOD_SHIFT) && k == SDLK_RIGHTBRACKET) wterm_action_next_tab();
            else if ((m & KMOD_GUI) && k >= SDLK_1 && k <= SDLK_8) tab_switch((int)(k - SDLK_1));
            else if ((m & KMOD_GUI) && k == SDLK_COMMA) wterm_action_settings();
            else if (m & KMOD_CTRL) {
                g_scroll_offset = 0;
                if (k == SDLK_c) send_bytes("\x03", 1);
                else if (k == SDLK_d) send_bytes("\x04", 1);
                else if (k == SDLK_l) { term_clear(); send_bytes("\x0c", 1); }
            } else if (k == SDLK_RETURN || k == SDLK_KP_ENTER) { g_scroll_offset = 0; send_bytes("\r", 1); }
            else if (k == SDLK_BACKSPACE) { g_scroll_offset = 0; send_bytes("\x7f", 1); }
            else if (k == SDLK_TAB) { g_scroll_offset = 0; send_bytes("\t", 1); }
            else if (k == SDLK_UP) { g_scroll_offset = 0; send_bytes("\x1b[A", 3); }
            else if (k == SDLK_DOWN) { g_scroll_offset = 0; send_bytes("\x1b[B", 3); }
            else if (k == SDLK_RIGHT) { g_scroll_offset = 0; send_bytes("\x1b[C", 3); }
            else if (k == SDLK_LEFT) { g_scroll_offset = 0; send_bytes("\x1b[D", 3); }
            else if (k == SDLK_PAGEUP) {
                g_scroll_offset += 10;
                if (g_scroll_offset > g_sb_count) g_scroll_offset = g_sb_count;
                g_dirty = 1;
            } else if (k == SDLK_PAGEDOWN) {
                g_scroll_offset -= 10;
                if (g_scroll_offset < 0) g_scroll_offset = 0;
                g_dirty = 1;
            }
        }
    }
#if defined(__APPLE__)
    static int g_menu_ready = 0;
    if (!g_menu_ready) { g_menu_ready = 1; wterm_setup_macos_menu(); }
#endif
    if (g_master_fd >= 0) {
        unsigned char buf[16384];
        ssize_t n;
        while ((n = read(g_master_fd, buf, sizeof(buf))) > 0) {
            for (ssize_t i = 0; i < n; i++) term_putc(buf[i]);
            g_dirty = 1;
        }
    }
    return 0;
}

void wterm_render(void) {
    if (!g_ren) return;
    Uint32 now = SDL_GetTicks();
    if (!g_dirty && (now - g_last_blink) < 500) return;
    g_dirty = 0;
    g_last_blink = now;
    SDL_SetRenderDrawColor(g_ren, DEFAULT_BG.r, DEFAULT_BG.g, DEFAULT_BG.b, 255);
    SDL_RenderClear(g_ren);

    if (g_font) {
        int tb_h = tab_bar_px();
        if (tb_h > 0) {
            int out_w = 0;
            SDL_GetRendererOutputSize(g_ren, &out_w, NULL);
            SDL_SetRenderDrawColor(g_ren, 15, 23, 20, 255);
            SDL_Rect bar = { 0, 0, out_w, tb_h };
            SDL_RenderFillRect(g_ren, &bar);
            int tw = out_w / g_tab_count;
            for (int i = 0; i < g_tab_count; i++) {
                int tx = i * tw;
                if (i == g_tab_active) {
                    SDL_SetRenderDrawColor(g_ren, 22, 34, 29, 255);
                    SDL_Rect tr = { tx, 0, tw, tb_h };
                    SDL_RenderFillRect(g_ren, &tr);
                    SDL_SetRenderDrawColor(g_ren, 52, 211, 153, 255);
                    SDL_Rect ul = { tx, tb_h - 2 * g_dpi_scale, tw, 2 * g_dpi_scale };
                    SDL_RenderFillRect(g_ren, &ul);
                }
                if (g_tabs[i] && g_tabs[i]->label[0]) {
                    SDL_Color tcol = (i == g_tab_active) ? DEFAULT_FG : (SDL_Color){ 148, 163, 184, 255 };
                    SDL_Surface *ts = TTF_RenderUTF8_Blended(g_font, g_tabs[i]->label, tcol);
                    if (ts) {
                        SDL_Texture *tt = SDL_CreateTextureFromSurface(g_ren, ts);
                        if (tt) {
                            SDL_Rect dst = { tx + (tw - ts->w) / 2, (tb_h - ts->h) / 2, ts->w, ts->h };
                            SDL_RenderCopy(g_ren, tt, NULL, &dst);
                            SDL_DestroyTexture(tt);
                        }
                        SDL_FreeSurface(ts);
                    }
                }
            }
        }
        int px = PAD_X * g_dpi_scale;
        int py = tb_h + PAD_Y * g_dpi_scale;
        int sr0 = g_sel_r0, sc0 = g_sel_c0, sr1 = g_sel_r1, sc1 = g_sel_c1;
        if (sr0 > sr1 || (sr0 == sr1 && sc0 > sc1)) { int t = sr0; sr0 = sr1; sr1 = t; t = sc0; sc0 = sc1; sc1 = t; }
        SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);
        for (int r = 0; r < TERM_ROWS; r++) {
            const Cell *row_cells = g_grid[r];
            if (g_scroll_offset > 0) {
                if (r < g_scroll_offset) {
                    int sb_idx = (g_sb_head - g_scroll_offset + r + SCROLLBACK_LINES * 2) % SCROLLBACK_LINES;
                    row_cells = g_sb[sb_idx];
                } else {
                    row_cells = g_grid[r - g_scroll_offset];
                }
            }
            for (int c = 0; c < TERM_COLS; c++) {
                int x = px + c * g_cell_w;
                int y = py + r * g_cell_h;
                if (g_sel_active && ((r > sr0 && r < sr1) || (r == sr0 && r == sr1 && c >= sc0 && c <= sc1) || (r == sr0 && r != sr1 && c >= sc0) || (r == sr1 && r != sr0 && c <= sc1))) {
                    SDL_SetRenderDrawColor(g_ren, 52, 211, 153, 80);
                    SDL_Rect s_rc = { x, y, g_cell_w + 1, g_cell_h };
                    SDL_RenderFillRect(g_ren, &s_rc);
                }
                const Cell *cell = &row_cells[c];
                if (!cell->utf8[0]) continue;
                if (cell->has_bg) {
                    SDL_SetRenderDrawColor(g_ren, cell->bg.r, cell->bg.g, cell->bg.b, 255);
                    SDL_Rect bg_rc = { x, y, g_cell_w + 1, g_cell_h };
                    SDL_RenderFillRect(g_ren, &bg_rc);
                }
                if (cell->utf8[0] == ' ' && cell->utf8[1] == '\0') continue;
                if ((unsigned char)cell->utf8[0] == 0xE2 && (unsigned char)cell->utf8[1] == 0x96) {
                    unsigned char b2 = (unsigned char)cell->utf8[2];
                    int half = g_cell_h / 2;
                    if (b2 == 0x80 || b2 == 0x84 || b2 == 0x88) {
                        SDL_SetRenderDrawColor(g_ren, cell->fg.r, cell->fg.g, cell->fg.b, 255);
                        SDL_Rect br = { x, y, g_cell_w + 1, g_cell_h };
                        if (b2 == 0x80) { br.h = half; }
                        else if (b2 == 0x84) { br.y = y + half; br.h = g_cell_h - half; }
                        SDL_RenderFillRect(g_ren, &br);
                        continue;
                    }
                }
                int is_emoji = is_emoji_utf8(cell->utf8);
                GlyphCache *gc = cache_get(cell->utf8, cell->fg, is_emoji);
                if (gc && gc->tex) {
                    SDL_Rect dst = is_emoji
                        ? (SDL_Rect){ x, y, gc->w, gc->h }
                        : (SDL_Rect){ x, y + (g_cell_h - gc->h) / 2, gc->w, gc->h };
                    SDL_RenderCopy(g_ren, gc->tex, NULL, &dst);
                }
            }
        }
    }

    if (g_scroll_offset > 0 && g_sb_count > 0) {
        int out_w = 0, out_h = 0;
        SDL_GetRendererOutputSize(g_ren, &out_w, &out_h);
        int tb_h = tab_bar_px();
        int track_h = out_h - tb_h;
        int thumb_h = (track_h * TERM_ROWS) / (g_sb_count + TERM_ROWS);
        if (thumb_h < 24 * g_dpi_scale) thumb_h = 24 * g_dpi_scale;
        int thumb_y = tb_h + (track_h - thumb_h) * (g_sb_count - g_scroll_offset) / g_sb_count;
        SDL_SetRenderDrawColor(g_ren, 52, 211, 153, 160);
        SDL_Rect sb_rc = { out_w - 6 * g_dpi_scale, thumb_y, 4 * g_dpi_scale, thumb_h };
        SDL_RenderFillRect(g_ren, &sb_rc);
    }
    if (g_cursor_visible && g_scroll_offset == 0 && ((SDL_GetTicks() / 500) % 2) == 0) {
        SDL_SetRenderDrawColor(g_ren, CURSOR_FG.r, CURSOR_FG.g, CURSOR_FG.b, 255);
        SDL_Rect cur = { PAD_X * g_dpi_scale + g_cur_col * g_cell_w, tab_bar_px() + PAD_Y * g_dpi_scale + g_cur_row * g_cell_h, g_cell_w, g_cell_h };
        SDL_RenderFillRect(g_ren, &cur);
    }
    SDL_RenderPresent(g_ren);
}

void wterm_sleep(long long ms) { SDL_Delay((Uint32)ms); }

void wterm_close(void) {
    cache_clear();
    if (g_child_pid > 0) kill(g_child_pid, SIGTERM);
    if (g_master_fd >= 0) close(g_master_fd);
    if (g_font) TTF_CloseFont(g_font);
    if (g_ren) SDL_DestroyRenderer(g_ren);
    if (g_win) SDL_DestroyWindow(g_win);
    TTF_Quit();
    SDL_Quit();
}
