#pragma once 
#include <stdint.h>

//ERROR CODES.
#define WENDIGO_ERRORCODE_INCOMPATIBLE_FILETYPE     0x01
#define WENDIGO_ERRORCODE_INVALID_OPCODE            0x02

#define WENDIGO_ERRORCODE_CREATEFUNCTION_UNENDED    0x11
#define WENDIGO_ERRORCODE_ENDFUNCTION_SIGERROR     0x12

//FLAGS.
#define FLAG_LITTLE_ENDIAN           0x00
#define FLAG_BIG_ENDIAN              0x01

//OPCODES.

enum Opcodes
{
    STATEMENT_CREATEFUNCTION    = 0x01,
    STATEMENT_ENDFUNCTION       = 0x02,
    STATEMENT_FUNCRETURN        = 0x03,
    STATEMENT_FUNCCALL          = 0x04,
    STATEMENT_DECLAREFUNCTION   = 0x05,     //External function: signature, type, parameter types. No body.
    STATEMENT_NAMEFUNCTION      = 0x06,     //Symbol name for a function: signature, length, bytes.

    STATEMENT_CREATEVARIABLE    = 0x11,
    STATEMENT_CHANGEVARIABLE    = 0x12,
    STATEMENT_DEREFERENCEVAR    = 0x13,     //*Variable = expression. Signature, length, expression.

    //High level data-structures. Signature, length, member types (u32 each).
    STATEMENT_DECLARESTRUCT     = 0x14,
    STATEMENT_DECLAREUNION      = 0x15,

    //Read-only data. Signature, length, bytes (copied into .rodata as given).
    STATEMENT_DECLARESTRING     = 0x16,

    //Globals. CREATEGLOBAL: signature, type, length, optional '#' constant initialiser.
    //CHANGEGLOBAL: signature (member << 16 for structs), length, expression.
    STATEMENT_CREATEGLOBAL      = 0x17,
    STATEMENT_CHANGEGLOBAL      = 0x18,

    //Conditionals. IF/WHILE/FOR: length, condition (empty = always true for loops).
    STATEMENT_CONDITIONALIF     = 0x21,
    STATEMENT_CONDITIONALWHILE  = 0x22,
    STATEMENT_CONDITIONALFOR    = 0x23,

    //No payload. ELSE must directly follow the DELETEBLOCK of an IF. FORSTEP marks where
    //a FOR body's step statements start (CONTINUE jumps there).
    STATEMENT_CONDITIONALELSE   = 0x24,
    STATEMENT_BREAK             = 0x25,
    STATEMENT_CONTINUE          = 0x26,
    STATEMENT_FORSTEP           = 0x27,

    //Block based.
    STATEMENT_CREATEBLOCK       = 0x31,
    STATEMENT_DELETEBLOCK       = 0x32,
};

//All other high nibble values are used 
//for extensions. (Arch specific)
#define STATEMENT_AESENCRYPT        0x41
#define STATEMENT_AESDECRYPT        0x42
#define STATEMENT_AESSETFUNC        0x43

#define STATEMENT_SYSCALL           0x51

//Host extension: leaves the program for the host (see WIL.md, YIELD).
#define STATEMENT_YIELD             0x61

//Return types. (2 bytes in size)
//All of byte two
//Determines if it is data structure.
//(Rest are for dev implementation).
#define CALI_GETSIGNATURE(x)    ((x) & 0x0000FFFF)
#define CALI_GETSUBSIGNATURE(x) (((x) & 0xFFFF0000) >> 16)
#define CALI_GETSTRUCTURE(x)    (((x) & 0xFFFF0000) >> 16)

#define CALI_DATATYPE_STRUCTURE	0b11111111

#define CALI_DATATYPE_CLASS	    0b00000100
#define CALI_DATATYPE_UNION	    0b00000010
#define CALI_DATATYPE_STRUCT	0b00000001

//Upper nibble of byte one 
//DETERMINES THE BASIC TYPES
#define CALI_DATATYPE_SIGNED	0b10000000
#define CALI_DATATYPE_POINTER	0b01000000
#define CALI_DATATYPE_FLOAT		0b00100000
#define CALI_DATATYPE_ARRAY		0b00010000

//Lower nibble of byte one 
//Determines variable size (Arch specific for 64 bit).
#define CALI_DATATYPE_MAXSIZE   0b01000000

#define CALI_DATATYPE_ALLSIZE   0b00001111

#define CALI_DATATYPE_SIZE64	0b00001000
#define CALI_DATATYPE_SIZE32	0b00000100
#define CALI_DATATYPE_SIZE16	0b00000010
#define CALI_DATATYPE_SIZE8		0b00000001

//Supported Archs.
enum SupportedArchs
{
    ARCH_X64        = 0x00,
    ARCH_X86        = 0x01,

    ARCH_AARCH64    = 0x02,
    ARCH_AARCH32    = 0x03,

    ARCH_THUMB2     = 0x04,
    ARCH_THUMB      = 0x05,
};


//Types of Tokens.
enum TokenTypes
{
    TOKEN_TYPE_CONSTANT = 0x01,
    TOKEN_TYPE_VARIABLE = 0x02,
    TOKEN_TYPE_FUNCTION = 0x03,

    TOKEN_TYPE_OPERATOR = 0x04,
    TOKEN_TYPE_PARAMS   = 0x05,

    TOKEN_TYPE_STRUCT   = 0x06,
    TOKEN_TYPE_UNION    = 0x07,

    //'"' + signature: address of a DECLARESTRING constant.
    TOKEN_TYPE_STRING   = 0x08,

    //'`' + signature (member << 16): a global variable.
    TOKEN_TYPE_GLOBAL   = 0x09,

    //':' + 4 bytes (float) / '.' + 8 bytes (double): IEEE-754 literals. The token's value
    //is the literal's offset in .rodata, where getTokens places it.
    TOKEN_TYPE_FLOAT32  = 0x0A,
    TOKEN_TYPE_FLOAT64  = 0x0B,
};

//Operator classes. (Indices into PrecedenceDescriptor)
enum Operators
{
    OPERATOR_COUNT      = 16,

    ORDER_MULTIPLY      = 0x01,
    ORDER_DIVIDE        = 0x02,
    ORDER_MODULUS       = 0x03,
    ORDER_ADDITION      = 0x04,
    ORDER_SUBSTRACTION  = 0x05,

    ORDER_XOR           = 0x06,
    ORDER_AND           = 0x07,     //Also unary '&' (address of).
    ORDER_OR            = 0x08,
    ORDER_NOT           = 0x09,

    ORDER_SHIFTLEFT     = 0x0a,     //'['
    ORDER_SHIFTRIGHT    = 0x0b,     //']'
};

typedef struct _StatementDescriptor
{
    uint8_t Opcode;

    //Used in Creation of Functions and Variables.
    uint32_t Type;

    //Signature, if any.
    uint32_t Signature;

    uint16_t ArithmeticLength;
    char* Arithmetic;
} StatementDescriptor;

//Tokens in one expression (or one call argument; arguments are tokenised separately).
#define WENDIGO_MAX_TOKENS  128

typedef struct _TokenDescriptor
{
    uint32_t TokenCount;
    
    uint32_t Tokens[WENDIGO_MAX_TOKENS];
    uint8_t Type[WENDIGO_MAX_TOKENS];
    
    //Function tokens: where their argument list starts ((u8 length, bytes) per argument)
    //and how many arguments there are. Arguments are tokenised when the call is emitted.
    char* FunctionArguments[WENDIGO_MAX_TOKENS];
    uint8_t FunctionParamCounts[WENDIGO_MAX_TOKENS];

    //Type of the destination (0 if none): it decides the width of the evaluation.
    uint32_t ReturnType;
} TokenDescriptor;

typedef struct _PrecedenceDescriptor
{
    uint8_t OperatorCounts[OPERATOR_COUNT];
    uint8_t OperatorLocations[OPERATOR_COUNT][WENDIGO_MAX_TOKENS / 2];
} PrecedenceDescriptor;

typedef struct _VariableDescriptor
{
    //Don't need name, since this will be used in an array.
    uint32_t Type;
    uint32_t StackOffset;
} VariableDescriptor;

typedef struct _FunctionDescriptor
{
    //Just to make sure it exists. (Defined here, or declared external)
    uint8_t doesExist;

    //Declared with STATEMENT_DECLAREFUNCTION: resolved by the linker.
    uint8_t isExternal;

    //Symbol name from STATEMENT_NAMEFUNCTION (points into the input buffer), or none.
    int8_t* Name;
    uint16_t NameLength;

    //ELF symbol index once an external symbol has been created for it.
    uint32_t SymbolIndex;
    
    //Return Type.
    uint32_t Type;
    
    //Location.
    uint32_t Location;

    //The amount of parameters it expects
    uint16_t ParamCount;
    uint32_t ParamTypes[32];
} FunctionDescriptor;

typedef struct _BlockDescriptor 
{
    //Where the block's reserved hole (if any) starts in .text.
    uint32_t Location;
    
    //0 = plain block, 'f' = function body, 'i' = if, 'e' = else, 'w' = while, 'o' = for.
    uint8_t Type;

    //Stack slot allocator position when the block opened. Restored when it closes,
    //so slots of variables declared inside the block can be reused afterwards.
    uint32_t StackTop;

    //Unique per block; pending jumps refer to their block by it.
    uint32_t Identity;

    //Loops: where the condition starts, and (for) where the step statements start.
    uint32_t LoopStart;
    uint32_t StepStart;
    uint8_t hasStep;
} BlockDescriptor;

typedef struct _StructDescriptor
{
    //Important Shorthand.
    uint32_t ByteSize;

    //Total Amount of Elements in the Struct.
    uint16_t ParamCount;

    //The Types, and each member's offset (C layout: naturally aligned).
    uint32_t ParamTypes[16];
    uint32_t Offsets[16];

    uint8_t Alignment;
    uint8_t isUnion;
    uint8_t isDeclared;
} StructDescriptor;

//Constants are limited to 32 bits. The IL encodes them in 4 bytes. In a 64-bit operation
//they are sign-extended when the expression is signed and zero-extended when unsigned.
#define WENDIGO_CONSTANT_MAX    0xFFFFFFFFu

typedef union _RegisterTypeUnion
{
    uint8_t Register;
    uint32_t Value;
} RegisterTypeUnion;

_Static_assert(sizeof(((RegisterTypeUnion*)0)->Value) == 4, "Wendigo constants must be 32-bit.");

typedef struct _AssemblerDescriptor
{
    uint8_t Type;
    uint8_t RegisterSize;
    RegisterTypeUnion Union;

    //Loads: sign-extend instead of zero-extend. Arithmetic (on the left-hand side):
    //signed division, remainder and right shift. Immediates: sign-extend to 64 bits.
    uint8_t isSigned;
} AssemblerDescriptor;

typedef struct _WILDescriptor
{
    //IO for Intermediate Language.
    int8_t* WILInputBuffer;
    uint32_t WILInputBufferSize;

    int8_t* WILTEXTOutputBuffer;
    uint32_t* WILTEXTOutputBufferSize;

    int8_t* WILBSSOutputBuffer;
    uint32_t* WILBSSOutputBufferSize;

    int8_t* WILDATAOutputBuffer;
    uint32_t* WILDATAOutputBufferSize;

    int8_t* WILRODATAOutputBuffer;
    uint32_t* WILRODATAOutputBufferSize;

    //Exclusive to AOT Files.
    int8_t* WILCOMMENTOutputBuffer;
    uint32_t* WILCOMMENTOutputBufferSize;

    int8_t* WILAOTOutputBuffer;
    uint32_t* WILAOTOutputBufferSize;

    int8_t* WILAOTFileOutputBuffer;
    uint32_t* WILAOTFileOutputBufferSize;
} WILDescriptor;

typedef struct _AllocatorDescriptor
{
    //Storage for information used by the library to execute desired result.
    int8_t* VariableBuffer;
    uint32_t VariableBufferSize;

    int8_t* FunctionBuffer;
    uint32_t FunctionBufferSize;

    int8_t* StructBuffer;
    uint32_t StructBufferSize;

    int8_t* BlockBuffer;
    uint32_t BlockBufferSize;

} AllocatorDescriptor;