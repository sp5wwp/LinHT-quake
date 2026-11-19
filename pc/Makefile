# Builds against ioq3's bundled SDL 2.32 headers and the system libSDL2 runtime,
# so no SDL dev package is needed on the laptop.
SDL_INC ?= ../ioq3/code/thirdparty/SDL2-2.32.8/include
CFLAGS ?= -O2 -Wall -Wextra -Wno-unused-parameter

linht-view: linht-view.c ../linht/linht_input.h
	$(CC) $(CFLAGS) -I$(SDL_INC) -D_REENTRANT -o $@ linht-view.c -l:libSDL2-2.0.so.0

clean:
	rm -f linht-view
