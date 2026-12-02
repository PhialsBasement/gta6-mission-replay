#!/bin/sh
# Builds the two stubs from source.
#
#   ./build.sh           rebuild src/bin/ (the committed binaries the installer writes)
#   ./build.sh --check   build into src/build/check/ and compare with src/bin/: exits 1 on a difference
#
# Each stub gives NAME.code.bin (for the free code gap), NAME.data.bin (its mailbox and data, for the
# RW slack) and NAME.nm (its symbols). Needs clang, nasm, ld.lld and llvm-objcopy/-nm/-readelf.
set -eu
cd "$(dirname "$0")"

# Freestanding, position independent, every reference RIP-relative (hidden visibility: no GOT).
CFLAGS="--target=x86_64-unknown-none-elf -std=c11 -Wall -Wextra -Werror \
	-ffreestanding -nostdlib -fno-stack-protector -fno-builtin -fno-jump-tables \
	-mno-red-zone -Os -fPIE -fvisibility=hidden -fno-asynchronous-unwind-tables \
	-fno-unwind-tables -fno-exceptions -mno-sse3"

# build_stub NAME OUTDIR: src/NAME/NAME.c + src/hook.asm, linked with src/NAME/game.ld
build_stub() {
	name=$1
	out=$2
	obj=build/obj/$name
	mkdir -p "$obj" "$out"
	# shellcheck disable=SC2086
	clang $CFLAGS -c "$name/$name.c" -o "$obj/$name.o"
	nasm -f elf64 hook.asm -o "$obj/hook.o"
	# Only PC-relative relocations: an absolute one would hold a static address at run time.
	if llvm-readelf -r "$obj/$name.o" "$obj/hook.o" | grep -E 'R_X86_64_(64|32|32S)\b'; then
		echo "$name: absolute relocation found" >&2
		exit 1
	fi
	ld.lld -T "$name/game.ld" -static --no-dynamic-linker --build-id=none -z norelro -z noexecstack \
		"$obj/hook.o" "$obj/$name.o" -o "$obj/$name.elf"
	llvm-objcopy -O binary -j .text "$obj/$name.elf" "$out/$name.code.bin"
	llvm-objcopy -O binary -j .data "$obj/$name.elf" "$out/$name.data.bin"
	llvm-nm -n "$obj/$name.elf" > "$out/$name.nm"
	echo "$name: code $(wc -c < "$out/$name.code.bin") bytes, data $(wc -c < "$out/$name.data.bin") bytes"
}

if [ "${1:-}" = "--check" ]; then
	rm -rf build/check
	for name in loader runtime; do
		build_stub "$name" build/check
	done
	for file in loader.code.bin loader.data.bin loader.nm runtime.code.bin runtime.data.bin runtime.nm; do
		if ! cmp -s "build/check/$file" "bin/$file"; then
			echo "DIFFERS: bin/$file is not what the source builds" >&2
			exit 1
		fi
	done
	echo "ok: the committed binaries in src/bin/ match the source build"
	exit 0
fi

for name in loader runtime; do
	build_stub "$name" bin
done
