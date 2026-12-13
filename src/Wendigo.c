#include "Freestanding.h"
#include "Translate.h"
#include "Assembler.h"
#include "Arith.h"

#ifndef WENDIGO_FREESTANDING
	#include <stdlib.h>
#endif

static const char _wendigoComment[] = "Compiled using the Wendigo Toolchain v1.1.0";

static void copyBytes(uint8_t* Destination, const uint8_t* Source, uint32_t Size)
{
	for (uint32_t x = 0; x < Size; x++) Destination[x] = Source[x];
}

static uint32_t alignUp(uint32_t Value, uint32_t Alignment)
{
	return (Value + Alignment - 1) & ~(Alignment - 1);
}

static uint8_t isAbsoluteKind(uint8_t Kind)
{
	return Kind == RELOCATION_ADDRESS_ABS32 || Kind == RELOCATION_ADDRESS_ABS64 || Kind == RELOCATION_ADDRESS_LOW16 || Kind == RELOCATION_ADDRESS_HIGH16;
}

//Address a relocation points at, inside the image or from the resolver.
static uint8_t relocationTargetAddress(WendigoDescriptor* Descriptor, RelocationDescriptor* Relocation, uint64_t* Address)
{
	uint64_t Base = Descriptor->BaseAddress;

	switch (Relocation->Target)
	{
		case RELOCATION_TARGET_RODATA:	*Address = Base + Descriptor->RodataOffset + Relocation->Value; return 0;
		case RELOCATION_TARGET_DATA:	*Address = Base + Descriptor->DataOffset + Relocation->Value; return 0;
		case RELOCATION_TARGET_BSS:		*Address = Base + Descriptor->BSSOffset + Relocation->Value; return 0;

		case RELOCATION_TARGET_FUNCTION:
		case RELOCATION_TARGET_HELPER:
		{
			if (!Descriptor->ResolveSymbol || !Descriptor->hasBaseAddress) return WENDIGO_ERROR_UNRESOLVED;

			//Names are not NUL-terminated in the IL.
			char Name[256] = { 0 };
			if (Relocation->Target == RELOCATION_TARGET_HELPER)
			{
				const char* Helper = assemblerHelperName(Relocation->Value);
				if (!Helper) return WENDIGO_ERROR_UNRESOLVED;
				for (uint32_t x = 0; Helper[x] && x < 255; x++) Name[x] = Helper[x];
			}
			else
			{
				FunctionDescriptor* Function = &Functions[Relocation->Value];
				if (!Function->Name) return WENDIGO_ERROR_UNRESOLVED;
				for (uint32_t x = 0; x < Function->NameLength && x < 255; x++) Name[x] = Function->Name[x];
			}

			*Address = Descriptor->ResolveSymbol(Name, Descriptor->ResolveContext);
			return *Address ? 0 : WENDIGO_ERROR_UNRESOLVED;
		}
	}

	return WENDIGO_ERROR_UNRESOLVED;
}

//Signature of the function NAMEFUNCTION called Name, or 0xFFFFFFFF.
static uint32_t findFunctionByName(const char* Name)
{
	for (uint32_t x = 0; x < MaxFunctionSlots; x++)
	{
		FunctionDescriptor* Function = &Functions[x];
		if (!Function->Name) continue;

		uint32_t y = 0;
		while (y < Function->NameLength && Name[y] && Name[y] == (char)Function->Name[y]) y++;
		if (y == Function->NameLength && !Name[y]) return x;
	}

	return 0xFFFFFFFF;
}

/*
	JIT image: .text at 0, then .rodata, .data and .bss, each aligned to SectionAlignment.
	Relocations are applied for the image running at BaseAddress (or 0, for code that only
	uses position-independent references; that needs a 4096-byte aligned load address on
	AArch64, whose ADRP works in pages).
*/
static uint8_t buildImage(WendigoDescriptor* Descriptor, uint32_t TextSize, uint32_t RodataSize, uint32_t DataSize, uint32_t BSSSize)
{
	uint32_t Alignment = Descriptor->SectionAlignment;
	if (Alignment < 16 || (Alignment & (Alignment - 1))) Alignment = 16;

	Descriptor->TextSize = TextSize;
	Descriptor->RodataOffset = alignUp(TextSize, Alignment);
	Descriptor->DataOffset = alignUp(Descriptor->RodataOffset + RodataSize, Alignment);
	Descriptor->BSSOffset = alignUp(Descriptor->DataOffset + DataSize, Alignment);
	Descriptor->ImageSize = Descriptor->BSSOffset + BSSSize;

	if (Descriptor->ImageSize > Descriptor->OutputBufferSize) return WENDIGO_ERROR_OUTPUT_TOO_SMALL;

	uint32_t Count = 0;
	RelocationDescriptor* Relocations = assemblerGetRelocations(&Count);

	for (uint32_t x = 0; x < Count; x++)
	{
		RelocationDescriptor* Relocation = &Relocations[x];
		if (Relocation->isResolved) continue;

		if (isAbsoluteKind(Relocation->Kind) && !Descriptor->hasBaseAddress) return WENDIGO_ERROR_UNRESOLVED;

		uint64_t Target = 0;
		uint8_t Result = relocationTargetAddress(Descriptor, Relocation, &Target);
		if (Result) return Result;

		if (assemblerPatchRelocation(Relocation, Target, Descriptor->BaseAddress + Relocation->Location)) return WENDIGO_ERROR_OUT_OF_RANGE;
		Relocation->isResolved = 1;
	}

	uint8_t* Output = Descriptor->OutputBuffer;
	for (uint32_t x = 0; x < Descriptor->ImageSize; x++) Output[x] = 0;

	copyBytes(Output, (uint8_t*)_wendigoAssemblerTextBuffer, TextSize);
	copyBytes(Output + Descriptor->RodataOffset, (uint8_t*)_wendigoAssemblerRODATABuffer, RodataSize);
	copyBytes(Output + Descriptor->DataOffset, (uint8_t*)_wendigoAssemblerDATABuffer, DataSize);

	Descriptor->OutputBufferSize = Descriptor->ImageSize;
	return WENDIGO_OK;
}

uint8_t wendigoCompile(WendigoDescriptor* Descriptor, FreestandingDescriptor* Memory)
{
	if (!Descriptor || !Descriptor->InputBuffer || !Descriptor->OutputBuffer || !Descriptor->OutputBufferSize) return WENDIGO_ERROR_BAD_DESCRIPTOR;

#ifndef WENDIGO_FREESTANDING
	FreestandingDescriptor Owned = { 0 };
#endif

	if (!Memory)
	{
#ifdef WENDIGO_FREESTANDING
		return WENDIGO_ERROR_BAD_DESCRIPTOR;
#else
		//Sized from the input, like the original command-line driver.
		uint32_t Scale = Descriptor->InputBufferSize + 1024;

		Owned.MaxFunctionCount = 512;
		Owned.MaxVariableCount = 1024;
		Owned.MaxStructCount = 512;
		Owned.MaxBlockCount = 256;

		Owned.FunctionBuffer = (int8_t*)calloc(Owned.MaxFunctionCount, sizeof(FunctionDescriptor));
		Owned.VariableBuffer = (int8_t*)calloc(Owned.MaxVariableCount, sizeof(VariableDescriptor));
		Owned.StructBuffer = (int8_t*)calloc(Owned.MaxStructCount, sizeof(StructDescriptor));
		Owned.BlockBuffer = (int8_t*)calloc(Owned.MaxBlockCount, sizeof(BlockDescriptor));

		Owned.TextBufferSize = Scale * 32;
		Owned.RodataBufferSize = Scale * 8;
		Owned.DataBufferSize = Scale * 8;

		Owned.TextBuffer = (int8_t*)calloc(Owned.TextBufferSize, 1);
		Owned.RodataBuffer = (int8_t*)calloc(Owned.RodataBufferSize, 1);
		Owned.DataBuffer = (int8_t*)calloc(Owned.DataBufferSize, 1);

		if (!Owned.FunctionBuffer || !Owned.VariableBuffer || !Owned.StructBuffer || !Owned.BlockBuffer
			|| !Owned.TextBuffer || !Owned.RodataBuffer || !Owned.DataBuffer) Memory = 0;
		else Memory = &Owned;

		if (!Memory)
		{
			free(Owned.FunctionBuffer); free(Owned.VariableBuffer); free(Owned.StructBuffer); free(Owned.BlockBuffer);
			free(Owned.TextBuffer); free(Owned.RodataBuffer); free(Owned.DataBuffer);
			return WENDIGO_ERROR_BAD_DESCRIPTOR;
		}
#endif
	}

	//The optimiser rewrites the WIL into its own buffer first.
	const uint8_t* Input = Descriptor->InputBuffer;
	uint32_t InputSize = Descriptor->InputBufferSize;
#ifndef WENDIGO_FREESTANDING
	uint8_t* OwnedOptimise = 0;
#endif

	if (Descriptor->Optimise)
	{
		uint8_t* Buffer = Memory->OptimiseBuffer;
		uint32_t Capacity = Memory->OptimiseBufferSize;

#ifndef WENDIGO_FREESTANDING
		if (!Buffer || Capacity < InputSize)
		{
			Capacity = InputSize * 2;
			Buffer = OwnedOptimise = (uint8_t*)malloc(Capacity);
		}
#endif

		uint32_t Optimised = 0;
		if (Buffer && Capacity >= InputSize && !wendigoOptimise(Input, InputSize, Buffer, Capacity, &Optimised, Descriptor->Statistics))
		{
			Input = Buffer;
			InputSize = Optimised;
		}
	}

	//Global settings the compiler reads.
	_wendigoMainGlobalInputArch = Descriptor->Architecture;
	_wendigoMainGlobalEndianFlag = Descriptor->Endian;
	_wendigoMainGlobalJITFlag = (Descriptor->CompilationType == WENDIGO_COMPILE_JIT);

	uint32_t TextSize = Memory->TextBufferSize;
	uint32_t RodataSize = Memory->RodataBufferSize;
	uint32_t DataSize = Memory->DataBufferSize;
	uint32_t BSSSize = 0xFFFFFFFF;
	uint32_t CommentSize = sizeof(_wendigoComment);
	uint32_t OutputSize = Descriptor->OutputBufferSize;

	WILDescriptor WILDetails = { 0 };
	WILDetails.WILInputBuffer = (int8_t*)Input;
	WILDetails.WILInputBufferSize = InputSize;

	WILDetails.WILTEXTOutputBuffer = Memory->TextBuffer;
	WILDetails.WILTEXTOutputBufferSize = &TextSize;

	//.bss only needs a size.
	WILDetails.WILBSSOutputBuffer = 0;
	WILDetails.WILBSSOutputBufferSize = &BSSSize;

	WILDetails.WILDATAOutputBuffer = Memory->DataBuffer;
	WILDetails.WILDATAOutputBufferSize = &DataSize;

	WILDetails.WILRODATAOutputBuffer = Memory->RodataBuffer;
	WILDetails.WILRODATAOutputBufferSize = &RodataSize;

	WILDetails.WILCOMMENTOutputBuffer = (int8_t*)_wendigoComment;
	WILDetails.WILCOMMENTOutputBufferSize = &CommentSize;

	WILDetails.WILAOTOutputBuffer = (int8_t*)Descriptor->OutputBuffer;
	WILDetails.WILAOTOutputBufferSize = &OutputSize;
	WILDetails.WILAOTFileOutputBuffer = (int8_t*)(Descriptor->SourceName ? Descriptor->SourceName : "wendigo");

	AllocatorDescriptor Allocation = { 0 };
	Allocation.FunctionBuffer = Memory->FunctionBuffer;
	Allocation.FunctionBufferSize = Memory->MaxFunctionCount * sizeof(FunctionDescriptor);
	Allocation.VariableBuffer = Memory->VariableBuffer;
	Allocation.VariableBufferSize = Memory->MaxVariableCount * sizeof(VariableDescriptor);
	Allocation.StructBuffer = Memory->StructBuffer;
	Allocation.StructBufferSize = Memory->MaxStructCount * sizeof(StructDescriptor);
	Allocation.BlockBuffer = Memory->BlockBuffer;
	Allocation.BlockBufferSize = Memory->MaxBlockCount * sizeof(BlockDescriptor);

	uint8_t Result = _wendigoGenerateAssembly(&WILDetails, &Allocation);

	if (!Result)
	{
		if (Descriptor->CompilationType == WENDIGO_COMPILE_JIT)
		{
			uint32_t Entry = Descriptor->EntryPoint;
			if (Descriptor->EntryName) Entry = findFunctionByName(Descriptor->EntryName);

			if (Entry >= MaxFunctionSlots || !Functions[Entry].doesExist || Functions[Entry].isExternal) Result = WENDIGO_ERROR_NO_ENTRY_POINT;
			else
			{
				Descriptor->EntryPoint = Functions[Entry].Location;
				Descriptor->ResumePoint = _wendigoYieldResume;
				Result = buildImage(Descriptor, TextSize, RodataSize, DataSize, BSSSize);
			}
		}
		else Descriptor->OutputBufferSize = OutputSize;
	}

#ifndef WENDIGO_FREESTANDING
	free(OwnedOptimise);
	if (Memory == &Owned)
	{
		free(Owned.FunctionBuffer); free(Owned.VariableBuffer); free(Owned.StructBuffer); free(Owned.BlockBuffer);
		free(Owned.TextBuffer); free(Owned.RodataBuffer); free(Owned.DataBuffer);
	}
#endif

	return Result;
}

#ifdef WENDIGO_FREESTANDING
typedef __SIZE_TYPE__ wendigo_sizet_native;

/*
	A freestanding C compiler may still emit calls to these four for structure copies and
	initialisation. Weak, so an embedder's own versions take precedence.
*/
__attribute__((weak)) void* memset(void* Destination, int Value, wendigo_sizet_native Size);
__attribute__((weak)) void* memcpy(void* Destination, const void* Source, wendigo_sizet_native Size);
__attribute__((weak)) void* memmove(void* Destination, const void* Source, wendigo_sizet_native Size);
__attribute__((weak)) int memcmp(const void* First, const void* Second, wendigo_sizet_native Size);

__attribute__((weak)) void* memset(void* Destination, int Value, wendigo_sizet_native Size)
{
	volatile uint8_t* Bytes = (volatile uint8_t*)Destination;
	for (wendigo_sizet_native x = 0; x < Size; x++) Bytes[x] = (uint8_t)Value;
	return Destination;
}

__attribute__((weak)) void* memcpy(void* Destination, const void* Source, wendigo_sizet_native Size)
{
	volatile uint8_t* To = (volatile uint8_t*)Destination;
	const uint8_t* From = (const uint8_t*)Source;
	for (wendigo_sizet_native x = 0; x < Size; x++) To[x] = From[x];
	return Destination;
}

__attribute__((weak)) void* memmove(void* Destination, const void* Source, wendigo_sizet_native Size)
{
	volatile uint8_t* To = (volatile uint8_t*)Destination;
	const uint8_t* From = (const uint8_t*)Source;

	if (To < From) for (wendigo_sizet_native x = 0; x < Size; x++) To[x] = From[x];
	else for (wendigo_sizet_native x = Size; x > 0; x--) To[x - 1] = From[x - 1];
	return Destination;
}

__attribute__((weak)) int memcmp(const void* First, const void* Second, wendigo_sizet_native Size)
{
	const uint8_t* A = (const uint8_t*)First;
	const uint8_t* B = (const uint8_t*)Second;

	for (wendigo_sizet_native x = 0; x < Size; x++)
		if (A[x] != B[x]) return A[x] < B[x] ? -1 : 1;

	return 0;
}
#endif
