# MinGW-w64, x86-64. From MSYS2: make CC=gcc WINDRES=windres
CC = x86_64-w64-mingw32-gcc
WINDRES = x86_64-w64-mingw32-windres
CFLAGS = -std=c11 -Wall -Wextra -O3 -ffast-math -fno-strict-aliasing
LDFLAGS = -mwindows -municode -static -s -Wl,--no-insert-timestamp,--nxcompat,--dynamicbase,--high-entropy-va
LIBS = -ld2d1 -lwindowscodecs -lwinmm -lole32 -lgdi32 -luser32 -luuid -lm

Kamin.exe: kamin.c fire.h audio.h resource.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ kamin.c resource.o $(LIBS)

resource.o: kamin.rc kamin.manifest hearth.png Kamin.ico
	$(WINDRES) --preprocessor="$(CC)" --preprocessor-arg=-E --preprocessor-arg=-xc --preprocessor-arg=-DRC_INVOKED -i kamin.rc -O coff -o $@
