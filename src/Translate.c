#include "Translate.h"
#include "Arith.h"

uint8_t _wendigoMainGlobalInputArch = 0;
FILE* _wendigoMainGlobalOutputFile = 0;
uint32_t _wendigoGlobalJump = 0;

uint8_t _wendigoGlobalExperimentalFlag = 0;
uint8_t _wendigoMainGlobalJITFlag = 0;
uint8_t _wendigoMainGlobalEndianFlag = 0;
uint8_t _wendigoKeepStackAligned = 0;

static uint8_t writeStatements(StatementDescriptor* Statement)
{
    switch (Statement->Opcode)
    {
        //Functions.
        case STATEMENT_CREATEFUNCTION:
            return arithCreateFunction(Statement);

        case STATEMENT_ENDFUNCTION:
            return arithEndFunction(Statement);

        case STATEMENT_FUNCRETURN:
            return arithReturnFunction(Statement);

        //Variables.
        case STATEMENT_CREATEVARIABLE:
            return arithCreateVariable(Statement);

        case STATEMENT_CHANGEVARIABLE:
            return arithChangeVariable(Statement);

        //Data Structures.
        case STATEMENT_DECLARESTRUCT:
            return arithDeclareStruct(Statement);

        //Conditionals.
        case STATEMENT_CONDITIONALIF:
            return arithConditionalIF(Statement);

        case STATEMENT_CONDITIONALWHILE:
            return arithConditionalWHILE(Statement);

        case STATEMENT_CONDITIONALFOR:
            return arithConditionalFOR(Statement);

        //Blocks.
        case STATEMENT_CREATEBLOCK:
            return arithCreateBlock(Statement);

        case STATEMENT_DELETEBLOCK:
            return arithEndBlock(Statement);
    }

    return 1;
}

uint8_t generateAssembly(FILE* InputFile, FILE* OutputFile)
{
    char FileSignature[4] = { 0 };

    fread(FileSignature, 1, 3, InputFile);
    if (strcmp(FileSignature, "WIL"))
    {
        WENDIGO_INCORRECT_FILETYPE;
    }

    //Allocating Memory.
    initArith();

    //Getting Total Size.
    fseek(InputFile, 0, SEEK_END);
    uint32_t InputFileSize = (uint32_t)ftell(InputFile);
    fseek(InputFile, 3, SEEK_SET);
    
    char* InputFileBuffer = malloc(InputFileSize);
    if (!InputFileBuffer) return 1;

    //Reading Bytecode.
    fread(InputFileBuffer, 1, InputFileSize - 3, InputFile);
    InputFileBuffer[InputFileSize - 3] = '\0';

    uint8_t PreviousOpcode = 0;

    for (uint32_t x = 0; x < InputFileSize - 3; x++)
    {
        //Gathering Statement Information.
        StatementDescriptor Statement = { 0 };
        Statement.Opcode = InputFileBuffer[x];

        if (!Statement.Opcode)
        {
            WENDIGO_INVALID_OPCODE;
        }

        if(Statement.Opcode != STATEMENT_CREATEBLOCK && Statement.Opcode != STATEMENT_DELETEBLOCK) x++;

        if (Statement.Opcode == STATEMENT_CREATEFUNCTION || Statement.Opcode == STATEMENT_CREATEVARIABLE
            || Statement.Opcode == STATEMENT_CHANGEVARIABLE || Statement.Opcode == STATEMENT_ENDFUNCTION 
            || Statement.Opcode == STATEMENT_CREATEFUNCTION || Statement.Opcode == STATEMENT_DECLARESTRUCT)
        {
            Statement.Signature = *((uint32_t*)(InputFileBuffer + x));

            if (Statement.Opcode == STATEMENT_ENDFUNCTION)
            {
                x += 3;
            }
            else x += 4;
        }

        if (Statement.Opcode == STATEMENT_CREATEFUNCTION || Statement.Opcode == STATEMENT_CREATEVARIABLE)
        {
            Statement.Type = *((uint32_t*)(InputFileBuffer + x));
            x += 4;
        }

        if (Statement.Opcode == STATEMENT_CREATEFUNCTION || Statement.Opcode == STATEMENT_CREATEVARIABLE
            || Statement.Opcode == STATEMENT_CHANGEVARIABLE || Statement.Opcode == STATEMENT_CONDITIONALIF 
            || Statement.Opcode == STATEMENT_CONDITIONALWHILE || Statement.Opcode == STATEMENT_CONDITIONALFOR 
            || Statement.Opcode == STATEMENT_FUNCRETURN || Statement.Opcode == STATEMENT_DECLARESTRUCT)
        {
            Statement.ArithmeticLength = *((uint16_t*)(InputFileBuffer + x));
            Statement.Arithmetic = InputFileBuffer + x + 2;
            x += 1 + Statement.ArithmeticLength;
        }

        //Conditionals create their own block, no need to Write the Statement.
        //Mainly Implemented so people who don't read spec don't get rolled.
        if ((PreviousOpcode == STATEMENT_CONDITIONALIF || PreviousOpcode == STATEMENT_CONDITIONALWHILE || PreviousOpcode == STATEMENT_CONDITIONALFOR) && Statement.Opcode == STATEMENT_CREATEBLOCK)
        {
            PreviousOpcode = Statement.Opcode;
            continue;
        }

        if (writeStatements(&Statement)) 
        {
            endArith();
            return 1;
        }

        PreviousOpcode = Statement.Opcode;
        continue;
    }

    //Clearing up Memory.
    endArith();
    return 0;
}
