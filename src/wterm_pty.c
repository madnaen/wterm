// Modern GPU-accelerated terminal backend for wterm (Pure Wang + SDL2 + SDL2_ttf + POSIX forkpty)
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/ioctl.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif

#define TERM_ROWS 32
#define TERM_COLS 120
#define PAD_X 14
#define PAD_Y 12

static SDL_Window *g_win = NULL;
static SDL_Renderer *g_ren = NULL;
static TTF_Font *g_font = NULL;
static int g_font_size = 15;
static int g_dpi_scale = 1;
static int g_cell_w = 16;
static int g_cell_h = 34;
static int g_master_fd = -1;
static pid_t g_child_pid = -1;

static char g_lines[TERM_ROWS][TERM_COLS + 1];
static int g_cur_row = 0;
static int g_cur_col = 0;
static int g_esc_state = 0; // 0=normal, 1=ESC, 2=CSI, 3=OSC

static void load_font(int size) {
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
    memset(g_lines, 0, sizeof(g_lines));
    g_cur_row = 0;
    g_cur_col = 0;
}

static void term_scroll(void) {
    for (int r = 1; r < TERM_ROWS; r++) memcpy(g_lines[r - 1], g_lines[r], TERM_COLS + 1);
    memset(g_lines[TERM_ROWS - 1], 0, TERM_COLS + 1);
    g_cur_row = TERM_ROWS - 1;
}

static void term_putc(unsigned char c) {
    if (g_esc_state == 1) {
        if (c == '[') { g_esc_state = 2; return; }
        if (c == ']') { g_esc_state = 3; return; }
        g_esc_state = 0;
        return;
    }
    if (g_esc_state == 2) {
        if (c >= 0x40 && c <= 0x7E) {
            if (c == 'J') term_clear();
            g_esc_state = 0;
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
        if (g_cur_col > 0) g_lines[g_cur_row][--g_cur_col] = '\0';
        return;
    }
    if (c == '\t') {
        int next = (g_cur_col + 4) & ~3;
        while (g_cur_col < next && g_cur_col < TERM_COLS) {
            g_lines[g_cur_row][g_cur_col++] = ' ';
        }
        g_lines[g_cur_row][g_cur_col] = '\0';
        return;
    }
    if (c < 32) return;
    if (g_cur_col >= TERM_COLS) {
        g_cur_col = 0;
        if (++g_cur_row >= TERM_ROWS) term_scroll();
    }
    g_lines[g_cur_row][g_cur_col++] = (char)c;
    g_lines[g_cur_row][g_cur_col] = '\0';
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

    struct winsize ws = { TERM_ROWS, TERM_COLS, 0, 0 };
    g_child_pid = forkpty(&g_master_fd, NULL, NULL, &ws);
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

static void send_bytes(const char *s, size_t n) {
    if (g_master_fd >= 0 && n > 0) (void)write(g_master_fd, s, n);
}

long long wterm_poll(void) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) return 1;
        if (ev.type == SDL_TEXTINPUT) {
            send_bytes(ev.text.text, strlen(ev.text.text));
        }
        if (ev.type == SDL_KEYDOWN) {
            SDL_Keycode k = ev.key.keysym.sym;
            SDL_Keymod m = ev.key.keysym.mod;
            if ((m & KMOD_GUI) && k == SDLK_v) {
                char *cb = SDL_GetClipboardText();
                if (cb) { send_bytes(cb, strlen(cb)); SDL_free(cb); }
            } else if ((m & KMOD_GUI) && (k == SDLK_EQUALS || k == SDLK_PLUS)) {
                load_font(g_font_size + 1);
            } else if ((m & KMOD_GUI) && k == SDLK_MINUS) {
                load_font(g_font_size - 1);
            } else if ((m & KMOD_GUI) && k == SDLK_k) {
                term_clear();
            } else if (m & KMOD_CTRL) {
                if (k == SDLK_c) send_bytes("\x03", 1);
                else if (k == SDLK_d) send_bytes("\x04", 1);
                else if (k == SDLK_l) { term_clear(); send_bytes("\x0c", 1); }
            } else if (k == SDLK_RETURN || k == SDLK_KP_ENTER) send_bytes("\r", 1);
            else if (k == SDLK_BACKSPACE) send_bytes("\x7f", 1);
            else if (k == SDLK_TAB) send_bytes("\t", 1);
            else if (k == SDLK_UP) send_bytes("\x1b[A", 3);
            else if (k == SDLK_DOWN) send_bytes("\x1b[B", 3);
            else if (k == SDLK_RIGHT) send_bytes("\x1b[C", 3);
            else if (k == SDLK_LEFT) send_bytes("\x1b[D", 3);
        }
    }
    if (g_master_fd >= 0) {
        unsigned char buf[2048];
        ssize_t n;
        while ((n = read(g_master_fd, buf, sizeof(buf))) > 0) {
            for (ssize_t i = 0; i < n; i++) term_putc(buf[i]);
        }
    }
    return 0;
}

void wterm_render(void) {
    if (!g_ren) return;
    // Clean KarawangDev obsidian background (#090E0C)
    SDL_SetRenderDrawColor(g_ren, 9, 14, 12, 255);
    SDL_RenderClear(g_ren);

    if (g_font) {
        SDL_Color fg = { 230, 242, 236, 255 };
        for (int r = 0; r < TERM_ROWS; r++) {
            if (!g_lines[r][0]) continue;
            SDL_Surface *surf = TTF_RenderUTF8_Blended(g_font, g_lines[r], fg);
            if (!surf) continue;
            SDL_Texture *tex = SDL_CreateTextureFromSurface(g_ren, surf);
            if (tex) {
                SDL_Rect dst = { PAD_X * g_dpi_scale, PAD_Y * g_dpi_scale + r * g_cell_h, surf->w, surf->h };
                SDL_RenderCopy(g_ren, tex, NULL, &dst);
                SDL_DestroyTexture(tex);
            }
            SDL_FreeSurface(surf);
        }
    }

    // Blinking emerald cursor (#34D399)
    if (((SDL_GetTicks() / 500) % 2) == 0) {
        SDL_SetRenderDrawColor(g_ren, 52, 211, 153, 255);
        SDL_Rect cur = { PAD_X * g_dpi_scale + g_cur_col * g_cell_w, PAD_Y * g_dpi_scale + g_cur_row * g_cell_h, g_cell_w, g_cell_h };
        SDL_RenderFillRect(g_ren, &cur);
    }

    SDL_RenderPresent(g_ren);
}

void wterm_sleep(long long ms) { SDL_Delay((Uint32)ms); }

void wterm_close(void) {
    if (g_child_pid > 0) kill(g_child_pid, SIGTERM);
    if (g_master_fd >= 0) close(g_master_fd);
    if (g_font) TTF_CloseFont(g_font);
    if (g_ren) SDL_DestroyRenderer(g_ren);
    if (g_win) SDL_DestroyWindow(g_win);
    TTF_Quit();
    SDL_Quit();
}
