# Mono Toolchain

A multiplatform compilation toolchain written in C that brings ahead-of-time (AOT) and just-in-time (JIT) compilation together in one pipeline.

Programs are written in **Mono** and transpiled to **WIL**, a compact intermediate language. The toolchain's back end, **Wendigo**, then compiles WIL straight to native machine code for several CPU architectures, with no external assembler or linker.

```
Mono source  ──►  WIL bytecode (.wend)  ──►  Wendigo  ──►  x86-64 / ARM (AArch32) / Thumb-2 machine code
                                                     └──►  JIT mode
```

## Features

- **Native code generation** for three instruction sets, each with its own encoder:
  - x86-64 (`src/Assemblyx64.c`)
  - ARM AArch32 (`src/AssemblyAARCH32.c`)
  - Thumb-2 (`src/AssemblyThumb2.c`)
- **AOT or JIT** compilation, chosen with a command-line flag
- **Windows and Linux calling conventions**: argument registers follow the Windows x64 ABI or the System V ABI, depending on the build platform
- **Big- or little-endian output** for ARM targets
- **Freestanding build** (`WENDIGO_FREESTANDING`) with no C standard library, so Wendigo can be embedded in other software, including an operating system kernel
- **Extensible instruction set**: opcode handlers can be replaced, and interpreted statements added, through the library API
- About 4,600 lines of C

## The WIL intermediate language

A WIL file starts with the 3-byte signature `WIL`, followed by a stream of statements. Functions and variables have no names, only a unique 32- or 64-bit **signature**.

| Opcode | Statement | Purpose |
| --- | --- | --- |
| `0x01` | `CREATEFUNCTION` | Start a function with a given signature and return type |
| `0x02` | `ENDFUNCTION` | End the current function |
| `0x03` | `FUNCRETURN` | Return, evaluating any arithmetic passed |
| `0x05` | `DECLAREFUNCTION` | Declare a function before its body (work in progress) |
| `0x11` | `CREATEVARIABLE` | Create a typed variable |
| `0x12` | `CHANGEVARIABLE` | Assign to a variable |
| `0x13` | `DEREFERENCEVAR` | Dereference a variable |
| `0x14` | `DECLARESTRUCT` | Declare a struct |
| `0x15` | `DECLAREUNION` | Declare a union |
| `0x21` | `CONDITIONALIF` | `if` |
| `0x22` | `CONDITIONALWHILE` | `while` |
| `0x23` | `CONDITIONALFOR` | `for` |
| `0x31` / `0x32` | `CREATEBLOCK` / `DELETEBLOCK` | Open and close a block |

Opcodes with other high nibbles are reserved for architecture-specific extensions, such as AES encryption (`0x41`–`0x43`) and system calls (`0x51`).

See [`Documentation.txt`](Documentation.txt) for the full statement reference and library API.

## Building

Requirements: a C compiler (GCC, Clang or MSVC).

```bash
gcc -O2 -o wendigo src/*.c
```

## Usage

```bash
./wendigo <input.wend> -a <ARCH> -o <output> [-jit] [-be] [-e <entry>]
```

| Option | Meaning |
| --- | --- |
| `-a X64` / `AARCH32` / `THUMB2` | Target architecture |
| `-o <file>` | Output file for the generated machine code |
| `-jit` | Compile in JIT mode |
| `-be` | Emit big-endian code (ARM targets) |
| `-e <n>` | Entry-point offset |
| `--help` | Show help |

Example:

```bash
./wendigo Program.wend -a X64 -jit -o Program.bin
```

## Library API

Wendigo can also be used as a library:

| Function | Purpose |
| --- | --- |
| `__initWendigo(TargetArch, StartFunction)` | Initialise the compiler for a target |
| `__wendigoChangeOpcode(Opcode, Function)` | Replace how a statement is compiled |
| `__wendigoAddInterpretation(Opcode, Function)` | Add an interpreted statement |
| `__wendigoCompile(FileBuffer, FileBufferSize)` | Compile a WIL buffer |
| `__runWendigo(InterpreterFunction, Buffer)` | Run the compiled output |

In the freestanding build, the host must allocate the buffers that `__initWendigo` uses and provide its own execution environment.

## Project structure

```
src/Main.c                Command-line driver
src/Translate.c           Reads WIL and dispatches each statement
src/Arith.c, ArithHelper.c  Expressions, functions, variables, control flow and stack layout
src/Assembler.c           Architecture-independent assembler interface and output buffer
src/Assembly*.c           Instruction encoders for each target
src/JIT.c                 Connects the assembler to the chosen architecture
src/Freestanding.h        Definitions for builds without a C standard library
```

## Roadmap

- [ ] Publish the Mono language front end (Mono → WIL transpiler)
- [ ] Run JIT output directly from executable memory pages on Windows and Linux
- [ ] AArch64 and 32-bit x86 back ends
- [ ] Fix parameter passing on the stack, and widen return values for larger data structures

## Author

Chloe Moran, [github.com/CMoranDCU](https://github.com/CMoranDCU)
