#pragma once
#include "Includes.h"
#include "Assembler.h"

enum AOT_BUFFERTYPES
{
	AOT_BUFFERTYPE_TEXT		= 0x01,
	AOT_BUFFERTYPE_BSS		= 0x02,
	AOT_BUFFERTYPE_DATA		= 0x03,
	AOT_BUFFERTYPE_RODATA	= 0x04,
	AOT_BUFFERTYPE_COMMENT	= 0x05,
};

enum AOT_SYMBOLTYPES
{
	AOT_SYMBOLTYPE_GLOBALFUNCTION	= 0x01,
	AOT_SYMBOLTYPE_STATICFUNCTION	= 0x02,

	AOT_SYMBOLTYPE_GLOBALVARIABLE	= 0x03,
	AOT_SYMBOLTYPE_STATICVARIABLE	= 0x04,
};

typedef struct _AOTSymbolDescriptor
{
	uint8_t SymbolType;

	int8_t* Name;
	uint32_t NameSize;

	uint32_t Value;
	uint32_t SymbolSize;

} AOTSymbolDescriptor;

uint8_t _wendigoInitAOTEnvironment(WILDescriptor* WILDetails);

uint8_t _wendigoAddAOTSymbol(AOTSymbolDescriptor* Symbol);
//uint8_t _wendigoChangeSymbol(AOTSymbolDescriptor* Symbol); (Added in future hopefully)[Symbol Redefinition]

uint8_t _wendigoProduceAOTEnvironment(WILDescriptor* WILDetails);