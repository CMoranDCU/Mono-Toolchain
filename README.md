# Mono Toolchain

A multiplatform compilation toolchain written in C that brings ahead-of-time (AOT) and just-in-time (JIT) compilation together in one pipeline.

Programs are written in **Mono** and transpiled to **WIL**, a compact intermediate language. The toolchain's back end, **Wendigo**, compiles WIL straight to native machine code for six CPU targets, with no external assembler. It writes either a linkable ELF object file or a ready-to-run in-memory image.

```
                                              ┌──►  ELF relocatable object (.o)   [AOT]
Mono source ──► WIL bytecode ──► Wendigo ─────┤
                                              └──►  Relocated raw image           [JIT]

Targets: x86-64 · x86 · AArch64 · AArch32 · Thumb-2 · Thumb-1
```

## Features

- **Six native back ends**, each with its own instruction encoder:

  | Target | `-a` name | File | Notes |
  | --- | --- | --- | --- |
  | x86-64 | `X64` | `Assemblyx64.c` | System V or Windows x64 ABI, chosen by the build platform |
  | x86 (32-bit) | `X86` | `Assemblyx64.c` | Same encoder, cdecl (all arguments on the stack) |
  | AArch64 | `AARCH64` | `AssemblyAARCH64.c` | AAPCS64 |
  | AArch32 (ARM state) | `AARCH32` | `AssemblyAARCH32.c` | ARMv7-A with hardware divide, AAPCS |
  | Thumb-2 | `THUMB2` | `AssemblyThumb2.c` | ARMv7-M / ARMv7-A Thumb state |
  | Thumb-1 | `THUMB` | `AssemblyThumb1.c` | ARMv6-M (Cortex-M0/M0+/M1) |

- **Two output modes**
  - **AOT:** a standard ELF relocatable object (`.o`) with `.text`, `.rodata`, `.data`, `.bss`, symbols and relocations, ready to link with `ld`, GCC or Clang. Built by Wendigo's own ELF writer (`ELF.c`).
  - **JIT:** one image containing code and data, with relocations already applied for the address it will run at. External functions are resolved through a host callback.
- **Floating point** (`float` and `double`): SSE2 on x86-64 and x86, the FP/SIMD unit on AArch64, VFP on AArch32 and Thumb-2, and soft-float through the `__aeabi_*` helpers on Thumb-1.
- **Signed and unsigned integers** of 8, 16, 32 and 64 bits, plus pointers, arrays, structs and unions (C layout, natural alignment).
- **Global variables and read-only strings**, placed in `.data`, `.bss` and `.rodata`.
- **Full structured control flow:** `if`/`else`, `while`, `for`, `break` and `continue`.
- **External functions:** declare a function and give it a symbol name, and Wendigo calls it through a relocation (AOT) or the resolver callback (JIT).
- **Cooperative context switching with `YIELD`:** a JIT program can pause, hand a request back to the host, and resume where it left off, on its own stack.
- **Big- or little-endian output** for ARM targets.
- **Freestanding build** (`libwendigo.a`) that never allocates and never calls the C standard library, so Wendigo can be embedded anywhere, including an operating system kernel or a microcontroller.
- About 13,500 lines of C.

## Building

Requirements: GCC or Clang, and `make`.

```bash
cd src
make Wendigo          # command-line compiler
make libwendigo.a     # freestanding static library
make clean
```

To cross-compile the freestanding library, set `FREESTANDING_CC`:

```bash
make libwendigo.a FREESTANDING_CC=arm-none-eabi-gcc
```

## Usage

```bash
./Wendigo <input.wil> -o <output> [-a ARCH] [-be] [-jit [-base ADDRESS] [-e SIGNATURE|NAME]]
```

| Option | Meaning |
| --- | --- |
| `-a ARCH` | `X64` (default), `X86`, `AARCH64`, `AARCH32`, `THUMB2` or `THUMB` (lowercase also accepted) |
| `-o <file>` | Output file |
| `-be` | Big-endian output (ARM targets) |
| `-jit` | Write a raw JIT image instead of an ELF object |
| `-base <address>` | Address the JIT image will run at. Needed when the program uses data or absolute addresses |
| `-e <signature \| name>` | JIT entry function, by signature number or by symbol name (default: signature `0`) |
| `--help` | Show help |

Examples:

```bash
# AOT: compile to an object file and link it with a C program
./Wendigo Program.wil -a X64 -o Program.o
gcc main.c Program.o -o program

# JIT: build an image for a Cortex-M0, entering at the function named "main"
./Wendigo Program.wil -a THUMB -jit -base 0x20000000 -e main -o Program.bin
```

In JIT mode the tool prints the entry point's offset and the image size. On Thumb targets, add 1 to the entry address when calling it.

## The WIL intermediate language

A WIL file starts with the 3-byte signature `WIL`, followed by a stream of statements. Each statement is a 1-byte opcode followed by, depending on the opcode, a 4-byte **signature**, a 4-byte **type** and a length-prefixed payload (all little-endian). Functions, variables, structs and strings have no names, only a unique signature. A function can optionally be given a symbol name with `NAMEFUNCTION`.

### Statements

| Opcode | Statement | Purpose |
| --- | --- | --- |
| `0x01` | `CREATEFUNCTION` | Start a function with a signature, return type and parameter types |
| `0x02` | `ENDFUNCTION` | End the current function |
| `0x03` | `FUNCRETURN` | Return, evaluating an expression if one is given |
| `0x04` | `FUNCCALL` | Call a function and discard the result |
| `0x05` | `DECLAREFUNCTION` | Declare an external function (signature, type, parameter types; no body) |
| `0x06` | `NAMEFUNCTION` | Give a function a symbol name, used for linking and as a JIT entry point |
| `0x11` | `CREATEVARIABLE` | Create a typed local variable, optionally initialised |
| `0x12` | `CHANGEVARIABLE` | Assign to a variable (or a struct member) |
| `0x13` | `DEREFERENCEVAR` | Assign through a pointer: `*Variable = expression` |
| `0x14` | `DECLARESTRUCT` | Declare a struct from its member types |
| `0x15` | `DECLAREUNION` | Declare a union from its member types |
| `0x16` | `DECLARESTRING` | Read-only data, copied into `.rodata` |
| `0x17` | `CREATEGLOBAL` | Create a global variable, optionally with a constant initialiser |
| `0x18` | `CHANGEGLOBAL` | Assign to a global (or a member of a global struct) |
| `0x21` | `CONDITIONALIF` | `if` |
| `0x22` | `CONDITIONALWHILE` | `while` |
| `0x23` | `CONDITIONALFOR` | `for` |
| `0x24` | `CONDITIONALELSE` | `else`, directly after the `DELETEBLOCK` of an `if` |
| `0x25` | `BREAK` | Leave the innermost loop |
| `0x26` | `CONTINUE` | Jump to the next iteration |
| `0x27` | `FORSTEP` | Marks where a `for` body's step statements start |
| `0x31` / `0x32` | `CREATEBLOCK` / `DELETEBLOCK` | Open and close a block |
| `0x61` | `YIELD` | Pause the program and pass a request to the host (JIT) |

Opcodes `0x41`–`0x43` (AES) and `0x51` (system call) are reserved for architecture-specific extensions and are not implemented yet.

### Expressions

Expressions are written in infix order as a sequence of tokens. Each operand is a 1-byte prefix followed by its value:

| Prefix | Operand |
| --- | --- |
| `#` | 32-bit integer constant |
| `:` / `.` | `float` (4 bytes) / `double` (8 bytes) literal |
| `$` | Local variable (struct member index in the upper 16 bits) |
| `` ` `` | Global variable |
| `"` | Address of a `DECLARESTRING` constant |
| `@` | Function call, followed by its arguments |
| `_` | Size in bytes of a struct (`s`) or union (`u`) |

Supported operators are `*` `/` `%` `+` `-` `^` `&` `|` `~` and shifts (`[` left, `]` right), with unary `&` for address-of. Constant subexpressions are folded at compile time.

### Types

Types are 32-bit values. The low byte holds the basic type: size (8, 16, 32 or 64 bits) in the low nibble and the `SIGNED`, `POINTER`, `FLOAT` and `ARRAY` flags in the high nibble. The upper bits mark structs, unions and classes and carry their signature. See `src/Includes.h` for the exact encoding.

## Library API

Wendigo is a library first. The command-line tool is a thin wrapper around a single call:

```c
#include "Freestanding.h"

uint8_t wendigoCompile(WendigoDescriptor* Descriptor, FreestandingDescriptor* Memory);
```

`WendigoDescriptor` selects the architecture, endianness and output mode (`WENDIGO_COMPILE_OBJECT` or `WENDIGO_COMPILE_JIT`) and holds the input and output buffers. For JIT builds it also takes:

- `BaseAddress`: where the image will run
- `ResolveSymbol`: a callback that returns the address of an external function or runtime helper
- `EntryPoint` or `EntryName`: the entry function
- `SectionAlignment`: set this to the page size to keep code and data on separate pages (W^X)

On return it reports the entry offset, the layout of `.text`, `.rodata`, `.data` and `.bss` in the image, and the image size.

In a hosted build, pass `Memory = 0` and Wendigo allocates its own working buffers. In the freestanding build, the embedder supplies every buffer through a `FreestandingDescriptor`. The library keeps compilation state in statics, so it is not re-entrant, but it can be called any number of times in sequence. A return value of `0` means success; the error codes are listed in `src/Freestanding.h` and `src/Translate.c`.

### Running a program that YIELDs

When a program contains `YIELD`, Wendigo generates the switching code into the image itself. The host only calls the resume routine in a loop:

```c
WendigoContext Context = { 0 };
Context.StackTop = (uintptr_t)(Stack + StackSize);              // the program's own stack
Context.Entry    = (uintptr_t)(Image + Descriptor.EntryPoint);
WendigoResume Resume = (WendigoResume)(Image + Descriptor.ResumePoint);

while (Resume(&Context))
{
    uintptr_t* Block = (uintptr_t*)Context.Block;   // { function, count, values... }
    // handle the request, then loop to continue the program
}
// Context.Result holds the entry function's return value
```

A yield's block stays on the program's stack until the program resumes, so the host can write results back through pointers in it. In AOT objects the resume routine is exported as the symbol `wendigoResume`.

### Runtime helpers

Thumb-1 has no divide instruction or FPU, so it calls the standard EABI helpers (`__aeabi_idiv`, `__aeabi_uidivmod`, `__aeabi_fadd`, `__aeabi_dcmplt` and so on) from libgcc or compiler-rt. In JIT mode, `ResolveSymbol` must supply their addresses.

## Project structure

```
src/Main.c                  Command-line driver
src/Wendigo.c               Library entry point (wendigoCompile) and JIT image builder
src/Translate.c             Reads WIL and dispatches each statement
src/Arith.c, ArithHelper.c  Expressions, functions, variables, control flow, stack layout, YIELD
src/Assembler.c/.h          Architecture-independent assembler interface, relocations, helpers
src/JIT.c                   Selects the back end for the chosen architecture
src/Assembly*.c             Instruction encoders for each target
src/VFP.h                   VFP floating-point encodings shared by AArch32 and Thumb-2
src/AOT.c, ELF.c            Symbol table and ELF object writer
src/Freestanding.h          Public API, descriptors and definitions for builds without libc
src/Includes.h              Opcodes, type encoding and internal structures
src/Makefile                Builds the command-line tool and libwendigo.a
```

## Roadmap

- [x] x86-64, AArch32 and Thumb-2 back ends
- [x] AArch64, x86 and Thumb-1 back ends
- [x] ELF object output (AOT)
- [x] Floating-point support
- [x] JIT context switching with `YIELD`
- [ ] Publish the Mono language front end (Mono → WIL transpiler)
- [ ] AES and system-call extension statements
- [ ] Wider return values for larger data structures

## Author

Chloe Moran, [github.com/CMoranDCU](https://github.com/CMoranDCU)
