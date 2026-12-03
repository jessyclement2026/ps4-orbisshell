SDK ?= $(CURDIR)/ps4-payload-sdk
CC := $(SDK)/bin/orbis-clang
LINKER := $(SDK)/ldscripts/elf_x86_64.x
CFLAGS := -O2 -Wall -fPIC -ffreestanding -fno-builtin -I. -I$(SDK)/target/include
LDFLAGS := -T $(LINKER) -L$(SDK)/target/lib -lSceNet -lSceNetCtl -lSceAppInstUtil -lSceLibcInternal -lkernel

SRCS := main.c ps4_sys.c fs_cmd.c

all: ps4-orbisshell.elf

web_ui.h: web/index.html
	xxd -i web/index.html > web_ui.h

ps4-orbisshell.elf: web_ui.h $(SRCS)
	$(CC) $(CFLAGS) $(SRCS) -o $@ $(LDFLAGS)

clean:
	rm -f ps4-orbisshell.elf web_ui.h

.PHONY: all clean
