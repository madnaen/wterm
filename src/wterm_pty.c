// Minimal POSIX PTY + SDL2 GPU terminal backend for wterm (Wang)
#include <SDL2/SDL.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif
#include "/Users/mac/Developer/wgpu/src/wgpu_font.h"

#define TERM_ROWS 24
#define TERM_COLS 90

static SDL_Window *g_win = NULL;
static SDL_Renderer *g_ren = NULL;
static int g_master_fd = -1;
static pid_t g_child_pid = -1;
static char g_lines[TERM_ROWS][TERM_COLS + 1];
static int g_cur_row = 0;
static int g_cur_col = 0;
static int g_esc_state = 0; // 0=normal, 1=got ESC, 2=in CSI '['

static void term_scroll(void) {
    for (int r = 1; r < TERM_ROWS; r++) memcpy(g_lines[r - 1], g_lines[r], TERM_COLS + 1);
    memset(g_lines[TERM_ROWS - 1], 0, TERM_COLS + 1);
    g_cur_row = TERM_ROWS - 1;
}

static void term_putc(char c) {
    if (g_esc_state == 1) {
        if (c == '[') { g_esc_state = 2; return; }
        g_esc_state = 0;
        return;
    }
    if (g_esc_state == 2) {
        if (c >= 0x40 && c <= 0x7E) g_esc_state = 0;
        return;
    }
    if ((unsigned char)c == 0x1B) { g_esc_state = 1; return; }
    if (c == '\r') { g_cur_col = 0; return; }
    if (c == '\n') {
        g_cur_col = 0;
        if (++g_cur_row >= TERM_ROWS) term_scroll();
        return;
    }
    if (c == '\b' || c == 127) {
        if (g_cur_col > 0) g_lines[g_cur_row][--g_cur_col] = '\0';
        return;
    }
    if (c < 32 || c > 126) return;
    if (g_cur_col >= TERM_COLS) {
        g_cur_col = 0;
        if (++g_cur_row >= TERM_ROWS) term_scroll();
    }
    g_lines[g_cur_row][g_cur_col++] = c;
    g_lines[g_cur_row][g_cur_col] = '\0';
}

long long wterm_init(const char *title, long long w, long long h) {
    memset(g_lines, 0, sizeof(g_lines));
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return 1;
    g_win = SDL_CreateWindow(title ? title : "wterm",
                             SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                             (int)w, (int)h, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!g_win) return 2;
    g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!g_ren) g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_SOFTWARE);
    SDL_StartTextInput();

    g_child_pid = forkpty(&g_master_fd, NULL, NULL, NULL);
    if (g_child_pid == 0) {
        const char *sh = getenv("SHELL");
        if (!sh || !*sh) sh = "/bin/sh";
        setenv("TERM", "xterm-256color", 1);
        execl(sh, sh, (char *)NULL);
        _exit(127);
    }
    if (g_master_fd >= 0) {
        int fl = fcntl(g_master_fd, F_GETFL, 0);
        fcntl(g_master_fd, F_SETFL, fl | O_NONBLOCK);
    }
    return 0;
}

long long wterm_poll(void) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) return 1;
        if (ev.type == SDL_TEXTINPUT && g_master_fd >= 0) {
            write(g_master_fd, ev.text.text, strlen(ev.text.text));
        }
        if (ev.type == SDL_KEYDOWN && g_master_fd >= 0) {
            SDL_Keycode k = ev.key.keysym.sym;
            if (k == SDLK_RETURN) { char c = '\n'; write(g_master_fd, &c, 1); }
            else if (k == SDLK_BACKSPACE) { char c = 127; write(g_master_fd, &c, 1); }
            else if (k == SDLK_TAB) { char c = '\t'; write(g_master_fd, &c, 1); }
            else if (k == SDLK_ESCAPE) return 1;
        }
    }
    if (g_master_fd >= 0) {
        char buf[1024];
        ssize_t n;
        while ((n = read(g_master_fd, buf, sizeof(buf))) > 0) {
            for (ssize_t i = 0; i < n; i++) term_putc(buf[i]);
        }
    }
    return 0;
}

static void draw_str(int x, int y, const char *s, int scale) {
    int cx = x;
    for (const char *p = s; *p; p++) {
        const uint8_t *col = WGPU_FONT_5X7[wgpu_glyph_idx(*p)];
        for (int i = 0; i < 5; i++) {
            uint8_t bits = col[i];
            for (int j = 0; j < 7; j++) {
                if (bits & (1 << j)) {
                    SDL_Rect px = { cx + i * scale, y + j * scale, scale, scale };
                    SDL_RenderFillRect(g_ren, &px);
                }
            }
        }
        cx += 6 * scale;
    }
}

void wterm_render(void) {
    if (!g_ren) return;
    // KarawangDev obsidian background (#090E0C)
    SDL_SetRenderDrawColor(g_ren, 9, 14, 12, 255);
    SDL_RenderClear(g_ren);
    // Header bar
    SDL_SetRenderDrawColor(g_ren, 14, 23, 19, 255);
    SDL_Rect hdr = { 0, 0, 1200, 32 };
    SDL_RenderFillRect(g_ren, &hdr);
    SDL_SetRenderDrawColor(g_ren, 52, 211, 153, 255);
    SDL_Rect line = { 0, 30, 1200, 2 };
    SDL_RenderFillRect(g_ren, &line);
    draw_str(12, 9, "WTERM - PURE WANG GPU TERMINAL", 2);
    // Terminal text buffer
    SDL_SetRenderDrawColor(g_ren, 230, 242, 236, 255);
    for (int r = 0; r < TERM_ROWS; r++) {
        if (g_lines[r][0]) draw_str(12, 44 + r * 20, g_lines[r], 2);
    }
    SDL_RenderPresent(g_ren);
}

void wterm_sleep(long long ms) { SDL_Delay((Uint32)ms); }

void wterm_close(void) {
    if (g_child_pid > 0) kill(g_child_pid, SIGTERM);
    if (g_master_fd >= 0) close(g_master_fd);
    if (g_ren) SDL_DestroyRenderer(g_ren);
    if (g_win) SDL_DestroyWindow(g_win);
    SDL_Quit();
}
