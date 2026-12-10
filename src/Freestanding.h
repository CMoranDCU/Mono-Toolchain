#include "Includes.h"

typedef struct _WendigoDescriptor 
{
	//Setup Flags.
	uint8_t Endian;
	uint8_t Architecture;
	uint8_t CompilationType;

	//Input and Output Buffers.
	size_t InputBufferSize;
	uint8_t* InputBuffer;

	size_t OutputBufferSize;
	uint8_t* OutputBuffer;

	//First Function to Execute via Signature.
	size_t EntryPoint;
} WendigoDescriptor;

#ifdef WENDIGO_FREESTANDING
	
typedef struct _FreestandingDescriptor
{
	uint32_t MaxFunctionCount;
	int8_t* FunctionBuffer;

	uint32_t MaxVariableCount;
	int8_t* VariableBuffer;

	uint32_t MaxStructCount;
	int8_t* StructBuffer;

	uint32_t MaxBlockCount;
	int8_t* BlockBuffer;

} FreestandingDescriptor;

uint8_t initWendigo(FreestandingDescriptor* FDescriptor, WendigoDescriptor* WDescriptor)
{

	return 0;
}

#else

uint8_t initWendigo(WendigoDescriptor* Descriptor)
{

	return 0;
}

#endif

#ifdef WENDIGO_VARSIZE64
	typedef uint64_t wendigo_sizet;
#else
	typedef uint32_t wendigo_sizet;
#endif