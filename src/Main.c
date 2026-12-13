#include "Includes.h"
#include "Freestanding.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static void printUsage(const char* Program)
{
    printf("Usage: %s <input.wil> -o <output> [-a ARCH] [-be] [-O] [-emit-wil FILE] [-jit [-base ADDRESS] [-e SIGNATURE|NAME]]\n", Program);
    printf("  -a     X64 (default), X86, AARCH64, AARCH32, THUMB2, THUMB\n");
    printf("  -be    big-endian (ARM targets)\n");
    printf("  -O     optimise the WIL first (constant variables, variables used once, dead variables, constant folding)\n");
    printf("  -emit-wil FILE  also write the WIL that is compiled (after -O), e.g. for WILDebug\n");
    printf("  -jit   write a raw image instead of an ELF object\n");
    printf("  -base  address the JIT image will run at (needed for data and absolute addresses)\n");
    printf("  -e     JIT entry function: a signature or a symbol name (default signature 0)\n");
}

static int8_t parseArchitecture(const char* Name, uint8_t* Architecture)
{
    static const struct { const char* Name; uint8_t Architecture; } Names[] =
    {
        { "X64", ARCH_X64 }, { "x64", ARCH_X64 },
        { "X86", ARCH_X86 }, { "x86", ARCH_X86 },
        { "AARCH64", ARCH_AARCH64 }, { "aarch64", ARCH_AARCH64 },
        { "AARCH32", ARCH_AARCH32 }, { "aarch32", ARCH_AARCH32 },
        { "THUMB2", ARCH_THUMB2 }, { "thumb2", ARCH_THUMB2 },
        { "THUMB", ARCH_THUMB }, { "thumb", ARCH_THUMB }, { "THUMB1", ARCH_THUMB }, { "thumb1", ARCH_THUMB },
    };

    for (size_t x = 0; x < sizeof(Names) / sizeof(Names[0]); x++)
        if (!strcmp(Name, Names[x].Name))
        {
            *Architecture = Names[x].Architecture;
            return 0;
        }

    return 1;
}

int main(int Argc, char** Argv)
{
    char* InputLocation = 0;
    char* OutputLocation = 0;
    char* EmitWil = 0;
    uint8_t Optimise = 0;

    WendigoDescriptor Descriptor = { 0 };
    Descriptor.Architecture = ARCH_X64;

    for (int x = 1; x < Argc; x++)
    {
        if (!strcmp("--help", Argv[x]))
        {
            printUsage(Argv[0]);
            return 0;
        }

        if (!strcmp("-a", Argv[x]) && x + 1 < Argc)
        {
            if (parseArchitecture(Argv[++x], &Descriptor.Architecture))
            {
                printf("Error, not supported arch: %s\n", Argv[x]);
                return 1;
            }
            continue;
        }

        if (!strcmp("-BE", Argv[x]) || !strcmp("-be", Argv[x]))
        {
            Descriptor.Endian = FLAG_BIG_ENDIAN;
            continue;
        }

        if (!strcmp("-jit", Argv[x]))
        {
            Descriptor.CompilationType = WENDIGO_COMPILE_JIT;
            continue;
        }

        if (!strcmp("-base", Argv[x]) && x + 1 < Argc)
        {
            Descriptor.hasBaseAddress = 1;
            Descriptor.BaseAddress = strtoull(Argv[++x], 0, 0);
            continue;
        }

        if (!strcmp("-e", Argv[x]) && x + 1 < Argc)
        {
            //A number is a signature; anything else is a function's symbol name.
            char* End = 0;
            const char* Entry = Argv[++x];
            Descriptor.EntryPoint = (uint32_t)strtoul(Entry, &End, 0);
            if (End == Entry || *End) Descriptor.EntryName = Entry;
            continue;
        }

        if (!strcmp("-O", Argv[x]))
        {
            Optimise = 1;
            continue;
        }

        if (!strcmp("-emit-wil", Argv[x]) && x + 1 < Argc)
        {
            EmitWil = Argv[++x];
            continue;
        }

        if (!strcmp("-o", Argv[x]) && x + 1 < Argc)
        {
            OutputLocation = Argv[++x];
            continue;
        }

        InputLocation = Argv[x];
    }

    if (!InputLocation || !OutputLocation)
    {
        printUsage(Argv[0]);
        return 2;
    }

    FILE* Input = fopen(InputLocation, "rb");
    if (!Input)
    {
        printf("Input File does not exist.\n");
        return 2;
    }

    fseek(Input, 0, SEEK_END);
    long InputSize = ftell(Input);
    fseek(Input, 0, SEEK_SET);

    uint8_t* InputBuffer = (uint8_t*)malloc((size_t)InputSize + 1);
    if (!InputBuffer || fread(InputBuffer, 1, (size_t)InputSize, Input) != (size_t)InputSize)
    {
        printf("Could not read the input file.\n");
        fclose(Input);
        return 2;
    }
    fclose(Input);

    //Objects and images are at most a small multiple of the input.
    uint32_t OutputCapacity = (uint32_t)InputSize * 128 + 65536;
    uint8_t* OutputBuffer = (uint8_t*)calloc(OutputCapacity, 1);
    if (!OutputBuffer) return 2;

    //-O: the optimiser runs here, so its result can also be written out (-emit-wil).
    if (Optimise)
    {
        OptimiseStatistics Statistics = { 0 };
        uint8_t* Optimised = (uint8_t*)malloc((size_t)InputSize * 2 + 16);
        uint32_t OptimisedSize = 0;

        if (Optimised && !wendigoOptimise(InputBuffer, (uint32_t)InputSize, Optimised, (uint32_t)InputSize * 2, &OptimisedSize, &Statistics))
        {
            printf("Optimiser: %u constant variable(s), %u used once, %u dead, %u constant operation(s) folded; %u -> %u bytes of WIL in %u round(s).\n",
                Statistics.Constants, Statistics.Inlined, Statistics.Dead, Statistics.Folded, Statistics.InputSize, Statistics.OutputSize, Statistics.Rounds);
            free(InputBuffer);
            InputBuffer = Optimised;
            InputSize = OptimisedSize;
        }
        else
        {
            printf("Optimiser: the WIL could not be optimised; compiling it as it is.\n");
            free(Optimised);
        }
    }

    if (EmitWil)
    {
        FILE* Wil = fopen(EmitWil, "wb");
        if (!Wil || fwrite(InputBuffer, 1, (size_t)InputSize, Wil) != (size_t)InputSize) { printf("Could not write %s.\n", EmitWil); return 2; }
        fclose(Wil);
    }

    Descriptor.InputBuffer = InputBuffer;
    Descriptor.InputBufferSize = (uint32_t)InputSize;
    Descriptor.OutputBuffer = OutputBuffer;
    Descriptor.OutputBufferSize = OutputCapacity;
    Descriptor.SourceName = InputLocation;

    uint8_t Result = wendigoCompile(&Descriptor, 0);
    printf("Generation Return Value: %X \n", Result);

    //Don't write a broken output file.
    if (Result) return 1;

    FILE* Output = fopen(OutputLocation, "wb");
    if (!Output)
    {
        printf("Output File could not be created.\n");
        return 2;
    }

    fwrite(OutputBuffer, 1, Descriptor.OutputBufferSize, Output);
    fclose(Output);

    if (Descriptor.CompilationType == WENDIGO_COMPILE_JIT)
        printf("Entry point at offset 0x%X, image size %u bytes.\n", Descriptor.EntryPoint, Descriptor.ImageSize);

    free(InputBuffer);
    free(OutputBuffer);
    return 0;
}
