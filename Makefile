CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=c11

SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
SDL_LIBS := $(shell pkg-config --libs sdl2 2>/dev/null)

CFLAGS += $(SDL_CFLAGS)
LDLIBS ?= $(SDL_LIBS)

SRC := src/main.c src/game.c src/render.c src/audio.c
OBJ := $(SRC:.c=.o)
HDR := src/game.h src/render.h src/audio.h src/defs.h src/data.h src/tia_palette.h
BIN := lilly-adventure

all: $(BIN)

$(BIN): $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(LDLIBS)

src/%.o: src/%.c $(HDR)
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJ) $(BIN)

.PHONY: all clean
