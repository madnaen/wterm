WANGC ?= wangc
SDL_CFLAGS := $(shell pkg-config --cflags sdl2 SDL2_ttf 2>/dev/null || echo -I/opt/homebrew/include)
SDL_LIBS   := $(shell pkg-config --libs sdl2 SDL2_ttf 2>/dev/null || echo -L/opt/homebrew/lib -lSDL2 -lSDL2_ttf)
UNAME_S    := $(shell uname -s)

ifeq ($(UNAME_S),Darwin)
  EMOJI_SRC := src/wterm_emoji_macos.m src/wterm_menu_macos.m
  MAC_FW    := -framework Cocoa -framework CoreGraphics -framework CoreText -framework CoreFoundation
else
  EMOJI_SRC :=
  MAC_FW    :=
endif

.PHONY: all build test clean

all: build

build:
	$(WANGC) emit-c src/main.wg > /tmp/wterm_main.c
	cc -O2 /tmp/wterm_main.c src/wterm_pty.c $(EMOJI_SRC) $(SDL_CFLAGS) $(SDL_LIBS) $(MAC_FW) -o wterm
	strip wterm
	rm -f /tmp/wterm_main.c

test: build
	test -x ./wterm
	@echo "PASS: wterm built successfully"

clean:
	rm -f wterm /tmp/wterm_main.c
