# Mission Replay payload.
#
#   make        build/mission-replay.elf (needs the ps5-payload-sdk, https://github.com/ps5-payload-dev/sdk,
#               and python3 for the generated data)
#   make test   the unit tests, built with the system compiler against fake memory, and run
#   make clean
PS5_PAYLOAD_SDK ?= $(HOME)/.local/opt/ps5-payload-sdk
HOST_CC ?= $(shell command -v clang 2>/dev/null || echo cc)
PYTHON ?= python3
-include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

ELF := build/mission-replay.elf
GEN := build/gen
INCLUDES := -Icore -I../src
WARNINGS := -Wall -Wextra -Werror
CORE := core/text.c core/missions.c core/engine.c core/conditions.c core/contacts.c core/mailbox_io.c \
        core/natives.c core/replay.c core/runs.c core/menu.c core/pages.c core/driver.c core/install.c
PS5 := ps5/main.c ps5/system.c ps5/instance.c ps5/target.c ps5/kmem.c ps5/livecode.c
HEADERS := $(wildcard core/*.h ps5/*.h tests/*.h) ../src/loader/mailbox.h ../src/runtime/mailbox.h
GENERATED := $(GEN)/missions_data.c $(GEN)/stubs_data.c $(GEN)/missions_live.c
GEN_INPUTS := ../tools/gen_payload_data.py ../data/missions.tsv ../data/viper-menu/menu.gfx $(wildcard ../src/bin/*)

HOST_FLAGS := -std=gnu11 $(WARNINGS) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Itests
TEST_COMMON := tests/fake_memory.c tests/fake_platform.c tests/fake_world.c core/text.c core/missions.c $(GEN)/missions_data.c
TEST_ENGINE := tests/test_engine.c core/engine.c core/conditions.c core/contacts.c core/replay.c core/natives.c \
               core/mailbox_io.c $(GEN)/missions_live.c
TEST_DRIVER := tests/test_driver.c tests/fake_engine.c core/replay.c core/runs.c core/natives.c \
               core/mailbox_io.c core/engine.c core/conditions.c core/contacts.c core/menu.c core/pages.c core/driver.c
TEST_INSTALL := tests/test_install.c core/install.c core/engine.c core/mailbox_io.c $(GEN)/stubs_data.c
TESTS := build/test_engine build/test_driver build/test_install

all: $(ELF)

$(GENERATED) &: $(GEN_INPUTS)
	$(PYTHON) -I ../tools/gen_payload_data.py $(GEN)

$(ELF): $(CORE) $(PS5) $(HEADERS) $(GENERATED)
	@test -f $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk || (echo "no ps5-payload-sdk at $(PS5_PAYLOAD_SDK)" >&2; exit 1)
	$(CC) $(WARNINGS) -O2 $(INCLUDES) -Ips5 -o $@ $(CORE) $(PS5) $(GEN)/missions_data.c $(GEN)/stubs_data.c \
		-lkernel_sys

build/test_engine: $(TEST_ENGINE) $(TEST_COMMON) $(HEADERS) $(GENERATED)
	$(HOST_CC) $(HOST_FLAGS) $(INCLUDES) -o $@ $(TEST_ENGINE) $(TEST_COMMON)

build/test_driver: $(TEST_DRIVER) $(TEST_COMMON) $(HEADERS) $(GENERATED)
	$(HOST_CC) $(HOST_FLAGS) $(INCLUDES) -o $@ $(TEST_DRIVER) $(TEST_COMMON)

build/test_install: $(TEST_INSTALL) $(TEST_COMMON) $(HEADERS) $(GENERATED)
	$(HOST_CC) $(HOST_FLAGS) $(INCLUDES) -o $@ $(TEST_INSTALL) $(TEST_COMMON)

test: $(TESTS)
	@for t in $(TESTS); do echo "== $$t"; ./$$t || exit 1; done

clean:
	rm -rf build

.PHONY: all test clean
