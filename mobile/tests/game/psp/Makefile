# Needs the PSP toolchain from https://github.com/pspdev/pspdev on PATH. Writes EBOOT.PBP.
TARGET = shell_beach
OBJS = main_psp.o ../game.o
CFLAGS = -O2 -Wall -std=gnu11
LIBS = -lpspgum -lpspgu -lpsppower -lm
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Shell Beach
PSP_EBOOT_ICON = ICON0.PNG
PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
