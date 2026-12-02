PS5_PAYLOAD_SDK ?= $(HOME)/.local/opt/ps5-payload-sdk
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

ELF := ps5repl.elf
SRCS := main.c resp.c target.c kmem.c debug.c cmd_mem.c cmd_scan.c cmd_write.c cmd_watch.c cmd_notif.c cmd_gta.c
CFLAGS := -Wall -Wextra -Werror -O2

all: $(ELF)

$(ELF): $(SRCS) repl.h
	$(CC) $(CFLAGS) -o $@ $(SRCS) -lkernel_sys

clean:
	rm -f $(ELF)
