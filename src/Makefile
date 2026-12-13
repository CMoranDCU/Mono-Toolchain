CC = gcc
Flags = -Wall -O3

LIBRARY_SOURCES = AOT.c Arith.c ArithHelper.c Assembler.c AssemblyAARCH32.c AssemblyAARCH64.c AssemblyThumb1.c \
	AssemblyThumb2.c Assemblyx64.c ELF.c JIT.c Optimise.c Translate.c Wendigo.c
HEADERS = $(wildcard *.h)

#Command-line compiler (hosted).
Wendigo: $(LIBRARY_SOURCES) Main.c $(HEADERS)
	$(CC) $(Flags) $(LDFLAGS) $(LIBRARY_SOURCES) Main.c -o $@

#Freestanding static library: no C library and no allocation; the embedder supplies every
#buffer through a FreestandingDescriptor (see Freestanding.h). Use FREESTANDING_CC to
#cross-compile it, e.g. make libwendigo.a FREESTANDING_CC=arm-none-eabi-gcc.
FREESTANDING_CC ?= $(CC)
FREESTANDING_FLAGS = -DWENDIGO_FREESTANDING -ffreestanding -fno-builtin -fno-stack-protector -Wall -O2
FREESTANDING_OBJECTS = $(addprefix build/freestanding/, $(LIBRARY_SOURCES:.c=.o))

libwendigo.a: $(FREESTANDING_OBJECTS)
	$(AR) rcs $@ $^

build/freestanding/%.o: %.c $(HEADERS)
	@mkdir -p build/freestanding
	$(FREESTANDING_CC) $(FREESTANDING_FLAGS) -c $< -o $@

clean:
	rm -rf Wendigo libwendigo.a build

.PHONY: clean
