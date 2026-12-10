#pragma once 
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>

#include <string.h>
#include <stdarg.h>

//ERROR CODES.
#define WENDIGO_ERRORCODE_INCOMPATIBLE_FILETYPE     0x01
#define WENDIGO_ERRORCODE_INVALID_OPCODE            0x02

#define WENDIGO_ERRORCODE_CREATEFUNCTION_UNENDED    0x11
#define WENDIGO_ERRORCODE_ENDFUNCTION_SIGERROR     0x12

//Attached Debugging for both Freestanding and STDLIB.
#ifdef WENDIGO_FREESTANDING

#define WENDIGO_INCORRECT_FILETYPE		return WENDIGO_ERRORCODE_INCOMPATIBLE_FILETYPE;
#define WENDIGO_INVALID_OPCODE			return WENDIGO_ERRORCODE_INVALID_OPCODE;
#define WENDIGO_CREATEFUNCTION_UNENDED	return WENDIGO_ERRORCODE_CREATEFUNCTION_UNENDED;
#define WENDIGO_ENDFUNCTION_SIG_ERROR   return WENDIGO_ERRORCODE_ENDFUNCTION_SIGERROR;

#else

#define WENDIGO_INCORRECT_FILETYPE		printf("File type incompatible with Wendigo!\n"); \
										return WENDIGO_ERRORCODE_INCOMPATIBLE_FILETYPE;

#define WENDIGO_INVALID_OPCODE			printf("The provided Opcode is not supported!\n"); \
										return WENDIGO_ERRORCODE_INVALID_OPCODE;

#define WENDIGO_CREATEFUNCTION_UNENDED	printf("The previous Function has not been ended correctly!\n"); \
										return WENDIGO_ERRORCODE_CREATEFUNCTION_UNENDED;

#define WENDIGO_ENDFUNCTION_SIGERROR   printf("The Signature of the Current Function does not match the Signature provided!\n"); \
                                        return WENDIGO_ERRORCODE_ENDFUNCTION_SIGERROR;

#endif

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
    STATEMENT_DECLAREFUNCTION   = 0x05,

    STATEMENT_CREATEVARIABLE    = 0x11,
    STATEMENT_CHANGEVARIABLE    = 0x12,
    STATEMENT_DEREFERENCEVAR    = 0x13,

    //High level data-structures
    STATEMENT_DECLARESTRUCT     = 0x14,
    STATEMENT_DECLAREUNION      = 0x15,

    //Conditionals.
    STATEMENT_CONDITIONALIF     = 0x21,
    STATEMENT_CONDITIONALWHILE  = 0x22,
    STATEMENT_CONDITIONALFOR    = 0x23,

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

//Return types. (2 bytes in size)
//All of byte two
//Determines if it is data structure.
//(Rest are for dev implementation).
#define CALI_GETSIGNATURE(x)    x & 0x0000FFFF
#define CALI_GETSUBSIGNATURE(x) x & 0xFFFF0000
#define CALI_GETSTRUCTURE(x)    x & 0xFFFF0000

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
};

//Order of Operators.
enum Operators
{
    OPERATOR_COUNT      = 14,

    ORDER_MULTIPLY      = 0x01,
    ORDER_DIVIDE        = 0x02,
    ORDER_MODULUS       = 0x03,
    ORDER_ADDITION      = 0x04,
    ORDER_SUBSTRACTION  = 0x05,

    ORDER_XOR           = 0x06,
    ORDER_AND           = 0x0d,
    ORDER_OR            = 0x08,
    ORDER_NOT           = 0x09,

    ORDER_GREATERTHAN   = 0x0a,
    ORDER_LESSTHAN      = 0x0b,
    ORDER_EQUALTO       = 0x0c,

    ORDER_REFERENCE     = 0x0d,
    ORDER_DEREFERENCE   = 0x0e,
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

typedef struct _TokenDescriptor
{
    uint32_t TokenCount;
    
    uint32_t Tokens[32];
    uint8_t Type[32];
    
    //Function Specific
    StatementDescriptor Functions[32][32];
    uint8_t FunctionParamCounts[32];

    uint8_t ReturnType;
} TokenDescriptor;

typedef struct _PrecedenceDescriptor
{
    uint8_t OperatorCounts[OPERATOR_COUNT];
    uint32_t OperatorLocations[OPERATOR_COUNT][32];
} PrecedenceDescriptor;

typedef struct _VariableDescriptor
{
    //Don't need name, since this will be used in an array.
    uint32_t Type;
    uint32_t StackOffset;
} VariableDescriptor;

typedef struct _FunctionDescriptor
{
    //Just to make sure it exists.
    uint8_t doesExist;
    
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
    uint32_t Location;
    
    //Type is used for Conditionals.
    uint8_t Type;
} BlockDescriptor;

typedef struct _StructDescriptor
{
    //Important Shorthand.
    uint32_t ByteSize;

    //Total Amount of Elements in the Struct.
    uint16_t ParamCount;

    //The Types.
    uint32_t ParamTypes[16];
} StructDescriptor;

typedef union _RegisterTypeUnion
{
    uint8_t Register;
    size_t Value;
} RegisterTypeUnion;

typedef struct _AssemblerDescriptor
{
    uint8_t Type;
    uint8_t RegisterSize;
    RegisterTypeUnion Union;
} AssemblerDescriptor;