#pragma once
#include "Includes.h"

/*
	Wendigo library interface.

	One call compiles a WIL buffer for one target into either an ELF relocatable object or
	a JIT image (code and data laid out in one block, relocations already applied).

	Hosted builds may pass Memory = 0 and the library allocates its working buffers.
	Freestanding builds (-DWENDIGO_FREESTANDING, see the Makefile's libwendigo.a) never
	allocate and never call the C library: the embedder supplies every buffer in a
	FreestandingDescriptor. The library is not re-entrant (it keeps compilation state in
	statics), but it can be called any number of times in sequence.
*/

enum WendigoCompilationTypes
{
	WENDIGO_COMPILE_OBJECT	= 0x00,		//ELF relocatable object (.o)
	WENDIGO_COMPILE_JIT		= 0x01,		//Raw image to run in memory
};

//Return values of wendigoCompile beyond _wendigoGenerateAssembly's (see Translate.c).
enum WendigoResults
{
	WENDIGO_OK						= 0x00,
	WENDIGO_ERROR_UNRESOLVED		= 0x09,	//JIT: data/external reference without a base address or resolver
	WENDIGO_ERROR_OUTPUT_TOO_SMALL	= 0x0A,
	WENDIGO_ERROR_NO_ENTRY_POINT	= 0x0B,
	WENDIGO_ERROR_BAD_DESCRIPTOR	= 0x0C,
	WENDIGO_ERROR_OUT_OF_RANGE		= 0x0D,	//JIT: a resolved target is out of the instruction's reach
};

typedef struct _WendigoDescriptor
{
	//Setup Flags.
	uint8_t Endian;					//FLAG_LITTLE_ENDIAN / FLAG_BIG_ENDIAN
	uint8_t Architecture;			//enum SupportedArchs
	uint8_t CompilationType;		//enum WendigoCompilationTypes

	//Input and Output Buffers. OutputBufferSize is the capacity on entry and the number
	//of bytes written on return.
	uint32_t InputBufferSize;
	uint8_t* InputBuffer;

	uint32_t OutputBufferSize;
	uint8_t* OutputBuffer;

	//First Function to Execute via Signature. On return (JIT) it is that function's
	//offset in the image. (Thumb: add 1 to the address when calling it)
	uint32_t EntryPoint;

	//JIT: the address the image will run at. Needed for data addresses, external calls and
	//runtime helpers. Without one, the image must only use position-independent code.
	uint8_t hasBaseAddress;
	uint64_t BaseAddress;

	//JIT: returns the address of an external function or runtime helper, or 0 if unknown.
	uint64_t (*ResolveSymbol)(const char* Name, void* Context);
	void* ResolveContext;

	//JIT output: where each part of the image is. .bss is zero-filled in the output.
	uint32_t TextSize;
	uint32_t RodataOffset;
	uint32_t DataOffset;
	uint32_t BSSOffset;
	uint32_t ImageSize;

	//Object files: the name recorded in the FILE symbol. (Optional)
	const char* SourceName;

	//JIT: entry function by symbol name (NAMEFUNCTION), used instead of the EntryPoint
	//signature when set. (Optional)
	const char* EntryName;

	//JIT: alignment of .rodata, .data and .bss in the image (a power of two; 0 means 16).
	//Use the page size to give the code and the data their own pages (W^X).
	uint32_t SectionAlignment;
} WendigoDescriptor;

typedef struct _FreestandingDescriptor
{
	//Tables indexed by signature. Each buffer holds Max*Count elements of the named type
	//(FunctionDescriptor, VariableDescriptor, StructDescriptor, BlockDescriptor).
	uint32_t MaxFunctionCount;
	int8_t* FunctionBuffer;

	uint32_t MaxVariableCount;
	int8_t* VariableBuffer;

	uint32_t MaxStructCount;
	int8_t* StructBuffer;

	uint32_t MaxBlockCount;
	int8_t* BlockBuffer;

	//Code and data are generated here before being written to the output.
	uint32_t TextBufferSize;
	int8_t* TextBuffer;

	uint32_t RodataBufferSize;
	int8_t* RodataBuffer;

	uint32_t DataBufferSize;
	int8_t* DataBuffer;
} FreestandingDescriptor;

uint8_t wendigoCompile(WendigoDescriptor* Descriptor, FreestandingDescriptor* Memory);

#ifdef WENDIGO_VARSIZE64
	typedef uint64_t wendigo_sizet;
#else
	typedef uint32_t wendigo_sizet;
#endif
