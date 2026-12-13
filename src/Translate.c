#include "Translate.h"
#include "Arith.h"
#include "AOT.h"

#ifndef WENDIGO_FREESTANDING
    #include <stdio.h>
#endif

uint8_t _wendigoMainGlobalInputArch = 0;
uint32_t _wendigoGlobalJump = 0;

uint8_t _wendigoGlobalExperimentalFlag = 0;
uint8_t _wendigoMainGlobalJITFlag = 0;
uint8_t _wendigoMainGlobalEndianFlag = 0;
uint8_t _wendigoKeepStackAligned = 0;

void arithReset(void);

static uint8_t writeStatements(StatementDescriptor* Statement)
{
    switch (Statement->Opcode)
    {
        //Functions.
        case STATEMENT_CREATEFUNCTION:      return arithCreateFunction(Statement);
        case STATEMENT_ENDFUNCTION:         return arithEndFunction(Statement);
        case STATEMENT_FUNCRETURN:          return arithReturnFunction(Statement);
        case STATEMENT_FUNCCALL:            return arithCallFunction(Statement);
        case STATEMENT_DECLAREFUNCTION:     return arithDeclareFunction(Statement);
        case STATEMENT_NAMEFUNCTION:        return arithNameFunction(Statement);

        //Variables.
        case STATEMENT_CREATEVARIABLE:      return arithCreateVariable(Statement);
        case STATEMENT_CHANGEVARIABLE:      return arithChangeVariable(Statement);
        case STATEMENT_DEREFERENCEVAR:      return arithDereferenceVariable(Statement);

        //Data.
        case STATEMENT_DECLARESTRUCT:       return arithDeclareStruct(Statement);
        case STATEMENT_DECLAREUNION:        return arithDeclareUnion(Statement);
        case STATEMENT_DECLARESTRING:       return arithDeclareString(Statement);
        case STATEMENT_CREATEGLOBAL:        return arithCreateGlobal(Statement);
        case STATEMENT_CHANGEGLOBAL:        return arithChangeGlobal(Statement);

        //Control flow.
        case STATEMENT_CONDITIONALIF:       return arithConditionalIF(Statement);
        case STATEMENT_CONDITIONALELSE:     return arithConditionalELSE(Statement);
        case STATEMENT_CONDITIONALWHILE:    return arithConditionalWHILE(Statement);
        case STATEMENT_CONDITIONALFOR:      return arithConditionalFOR(Statement);
        case STATEMENT_FORSTEP:             return arithForStep(Statement);
        case STATEMENT_BREAK:               return arithBreak(Statement);
        case STATEMENT_CONTINUE:            return arithContinue(Statement);

        //Blocks.
        case STATEMENT_CREATEBLOCK:         return arithCreateBlock(Statement);
        case STATEMENT_DELETEBLOCK:         return arithEndBlock(Statement);

        //Host extensions.
        case STATEMENT_YIELD:               return arithYield(Statement);

        default:
        break;
    }

    return 1;
}

//Which fields follow each opcode, in order: signature (u32), type (u32), then a u16
//length and that many payload bytes.
enum StatementFields
{
    FIELD_SIGNATURE = 0x01,
    FIELD_TYPE      = 0x02,
    FIELD_PAYLOAD   = 0x04,
    FIELD_INVALID   = 0x80,
};

static uint8_t statementFields(uint8_t Opcode)
{
    switch (Opcode)
    {
        case STATEMENT_CREATEFUNCTION:
        case STATEMENT_DECLAREFUNCTION:
        case STATEMENT_CREATEVARIABLE:
        case STATEMENT_CREATEGLOBAL:
            return FIELD_SIGNATURE | FIELD_TYPE | FIELD_PAYLOAD;

        case STATEMENT_CHANGEVARIABLE:
        case STATEMENT_DEREFERENCEVAR:
        case STATEMENT_NAMEFUNCTION:
        case STATEMENT_DECLARESTRUCT:
        case STATEMENT_DECLAREUNION:
        case STATEMENT_DECLARESTRING:
        case STATEMENT_CHANGEGLOBAL:
            return FIELD_SIGNATURE | FIELD_PAYLOAD;

        case STATEMENT_YIELD:
            return FIELD_SIGNATURE | FIELD_PAYLOAD;

        case STATEMENT_FUNCRETURN:
        case STATEMENT_FUNCCALL:
        case STATEMENT_CONDITIONALIF:
        case STATEMENT_CONDITIONALWHILE:
        case STATEMENT_CONDITIONALFOR:
            return FIELD_PAYLOAD;

        case STATEMENT_ENDFUNCTION:
            return FIELD_SIGNATURE;

        case STATEMENT_CREATEBLOCK:
        case STATEMENT_DELETEBLOCK:
        case STATEMENT_CONDITIONALELSE:
        case STATEMENT_BREAK:
        case STATEMENT_CONTINUE:
        case STATEMENT_FORSTEP:
            return 0;
    }

    return FIELD_INVALID;
}

static uint32_t readWord(int8_t* Bytes)
{
    uint8_t* Data = (uint8_t*)Bytes;
    return (uint32_t)Data[0] | ((uint32_t)Data[1] << 8) | ((uint32_t)Data[2] << 16) | ((uint32_t)Data[3] << 24);
}

//Whether the program has a YIELD (it then gets the switching routines, before any function).
static uint8_t containsYield(int8_t* Input, uint32_t Size)
{
    for (uint32_t x = 3; x < Size;)
    {
        uint8_t Opcode = (uint8_t)Input[x++];
        if (Opcode == STATEMENT_YIELD) return 1;

        uint8_t Fields = statementFields(Opcode);
        if (Fields == FIELD_INVALID) return 0;
        if (Fields & FIELD_SIGNATURE) x += 4;
        if (Fields & FIELD_TYPE) x += 4;
        if (Fields & FIELD_PAYLOAD)
        {
            if (x + 2 > Size) return 0;
            x += 2 + (uint32_t)((uint8_t)Input[x] | ((uint8_t)Input[x + 1] << 8));
        }
    }

    return 0;
}

//Statements that open a block themselves: a CREATEBLOCK straight after them is skipped.
static uint8_t opensOwnBlock(uint8_t Opcode)
{
    return Opcode == STATEMENT_CONDITIONALIF || Opcode == STATEMENT_CONDITIONALWHILE || Opcode == STATEMENT_CONDITIONALFOR
        || Opcode == STATEMENT_CONDITIONALELSE || Opcode == STATEMENT_CREATEFUNCTION;
}

/*
    Return values:
        0   success             5   malformed statement
        1   empty buffers       6   no backend for the selected architecture
        2   input too short     7   object file did not fit the output buffer
        3   not a WIL file      8   function left open, or a call to an undefined function
        4   no allocator        0x69 a statement failed to compile
*/
uint8_t _wendigoGenerateAssembly(WILDescriptor* WILDetails, AllocatorDescriptor* AllocationDetails)
{
    //Making sure the Size of every Buffer is non-zero
    if (!WILDetails->WILInputBufferSize || !(*WILDetails->WILTEXTOutputBufferSize))
        return 1;

    if (WILDetails->WILInputBufferSize < 4) return 2;

    //Ensuring Buffer passed has the WIL Signature
    //Prior to iteration of statements.
    const char* WILSignature = "WIL";
    for (uint8_t x = 0; x < 3; x++)
        if (WILSignature[x] != WILDetails->WILInputBuffer[x]) return 3;

    if (!AllocationDetails) return 4;

    arithReset();

    //No backend for the selected architecture.
    if (initArith(WILDetails, AllocationDetails)) return 6;

    //Object files are built as statements are compiled (symbols), JIT images afterwards.
    if (!_wendigoMainGlobalJITFlag) _wendigoInitAOTEnvironment(WILDetails);

    int8_t* Input = WILDetails->WILInputBuffer;
    uint32_t Size = WILDetails->WILInputBufferSize;
    uint8_t PreviousOpcode = 0;

    if (containsYield(Input, Size) && arithYieldRuntime())
    {
        endArith(WILDetails);
        return 0x69;
    }

    for (uint32_t x = 3; x < Size;)
    {
        //Gathering Statement Information.
        StatementDescriptor Statement = { 0 };
        uint32_t StatementStart = x;
        (void)StatementStart;
        Statement.Opcode = (uint8_t)Input[x++];

        uint8_t Fields = statementFields(Statement.Opcode);
        if (Fields == FIELD_INVALID) return 5;

        if (Fields & FIELD_SIGNATURE)
        {
            if (x + 4 > Size) return 5;
            Statement.Signature = readWord(Input + x);
            x += 4;
        }

        if (Fields & FIELD_TYPE)
        {
            if (x + 4 > Size) return 5;
            Statement.Type = readWord(Input + x);
            x += 4;
        }

        if (Fields & FIELD_PAYLOAD)
        {
            if (x + 2 > Size) return 5;
            Statement.ArithmeticLength = (uint16_t)((uint8_t)Input[x] | ((uint8_t)Input[x + 1] << 8));
            Statement.Arithmetic = (char*)(Input + x + 2);

            if (x + 2 + Statement.ArithmeticLength > Size) return 5;
            x += 2 + Statement.ArithmeticLength;
        }

        //Conditionals, loops, else and functions create their own block, so a CREATEBLOCK
        //straight after them belongs to them. (Written either way by different front ends)
        if (opensOwnBlock(PreviousOpcode) && Statement.Opcode == STATEMENT_CREATEBLOCK)
        {
            PreviousOpcode = Statement.Opcode;
            continue;
        }

        arithBeginStatement(Statement.Opcode);

        if (writeStatements(&Statement))
        {
#ifndef WENDIGO_FREESTANDING
            printf("Statement 0x%02X (signature %u) at offset %u failed to compile.\n", Statement.Opcode, Statement.Signature, StatementStart);
#endif
            endArith(WILDetails);
            return 0x69;
        }

        PreviousOpcode = Statement.Opcode;
    }

    //A function left open, or a call to something never defined/declared.
    if (arithIsInFunction() || arithResolveCalls())
    {
        endArith(WILDetails);
        return 8;
    }

    endArith(WILDetails);

    //Object file: write the ELF into the AOT buffer.
    if (!_wendigoMainGlobalJITFlag)
        if (_wendigoProduceAOTEnvironment(WILDetails)) return 7;

    return 0;
}
