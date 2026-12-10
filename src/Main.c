#include "Includes.h"
#include "Translate.h"
#include <time.h>

//TODO: Expand Return byte to 4 bytes (To accomodate complex data structures)
//TODO: Fix how parameters are passed onto the stack.
//TODO: Fix Optimise Statement.

int8_t _wendigoGenerate(int8_t Architecture, uint32_t Entry, int8_t Flags, int8_t* InputBuffer, size_t InputBufferSize, int8_t* OutputBuffer, size_t OutputBufferSize)
{

    return 0;
}

int main(int Argc, char** Argv)
{
    char* InputLocation = 0;
    char* OutputLocation = 0;

    if(Argc == 1)
    {
        printf("Please use --help for help.\n");
        return 0;
    }

    if(Argc == 2 && !strcmp(Argv[1], "--help"))
    {
        printf("Provide a Wendigo file and select the Output type, you can also set it to be compiled, JIT compiled, or partially interpreted.\n");
        printf("An example would be: ./Wendigo.exe Bytecode.wend -a X64 -jit\n");
        return 0;
    }

    for (int32_t x = 1; x < Argc; x++)
    {
        if (!strcmp("-a", Argv[x]))
        {
            //Getting Chosen Architecture.
            if (!strcmp("X86", Argv[x + 1]) || !strcmp("x86", Argv[x + 1]))
            {
                _wendigoMainGlobalInputArch = ARCH_X86;
                x++;
                continue;
            }
            else if (!strcmp("X64", Argv[x + 1]) || !strcmp("x64", Argv[x + 1]))
            {
                _wendigoMainGlobalInputArch = ARCH_X64;
                x++;
                continue;
            }
            else if(!strcmp("AARCH32", Argv[x + 1]))
            {
                _wendigoMainGlobalInputArch = ARCH_AARCH32;
                x++;
                continue;
            }
            else if(!strcmp("THUMB2", Argv[x + 1]))
            {
                _wendigoMainGlobalInputArch = ARCH_THUMB2;
                x++;
                continue;
            }
            else
            {
                printf("Error, not supported arch.\n");
                return 1;
            }
        }

        if(!strcmp("-BE", Argv[x]) || !strcmp("-be", Argv[x]))
        {
            _wendigoMainGlobalEndianFlag = FLAG_BIG_ENDIAN;
            continue;
        }
        
        if (!strcmp("-jit", Argv[x]))
        {
            _wendigoMainGlobalJITFlag = 1;
            continue;
        }

        if(!strcmp("-e", Argv[x]))
        {
            _wendigoGlobalJump = atoi(Argv[++x]);
            continue;
        }

        //Getting Output File.
        if (!strcmp("-o", Argv[x]))
        {
            OutputLocation = Argv[++x];
            continue;
        }

        InputLocation = Argv[x];
        continue;
    }

    if (!InputLocation) return 2;
    FILE* Input = fopen(InputLocation, "rb");
    if (!Input)
    {
        printf("Input File does not exist.\n");
        return 2;
    }

    if (!OutputLocation) return 2;
    FILE* Output = fopen(OutputLocation, "wb");
    _wendigoMainGlobalOutputFile = Output;

    clock_t StartTime = clock();
    generateAssembly(Input, Output);
    
    fclose(Output);
    printf("Total Time: %f\n", (double)(clock() - StartTime));
    return 0;
}
