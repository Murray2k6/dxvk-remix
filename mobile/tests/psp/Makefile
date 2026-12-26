# Needs the PSP toolchain from https://github.com/pspdev/pspdev on PATH. Writes EBOOT.PBP.
TARGET = remix_beach
OBJS = main.o
CFLAGS = -O2 -Wall -std=gnu11
LIBS = -lpspgum -lpspgu -lm
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Remix Beach
PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
